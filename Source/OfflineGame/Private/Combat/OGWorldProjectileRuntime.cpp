#include "Combat/OGTurnBattle.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Random/OGDeterministicRng.h"
#include "Math/OGCheckedCombatClock.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Misc/Base64.h"

FOGEntityId FOGTurnBattle::WorldProjectileId(const FOGEntityId& Cast,int32 Step,int32 Delivery)
{
    if (!Cast.IsValid() || Step<0 || Delivery<0) return {};
    const FString Key=TEXT("world.projectile|")+Cast.ToString()+TEXT("|")+LexToString(Step)+
        (Delivery==0?FString():TEXT("|delivery|")+LexToString(Delivery));
    FGuid Id; FGuid::ParseExact(FMD5::HashAnsiString(*Key),
        EGuidFormats::Digits,Id); return FOGEntityId(Id);
}
const FOGTurnBattle::FWorldCast* FOGTurnBattle::FindWorldDeliveryCast(const FOGEntityId& Id) const
{
    if (const auto* Active=WorldCasts.Find(Id)) return Active;
    const auto* Retained=WorldDeliveryRoots.Find(Id); return Retained?&Retained->Cast:nullptr;
}
FOGTurnBattle::FWorldCast* FOGTurnBattle::FindMutableWorldDeliveryCast(const FOGEntityId& Id)
{
    if (auto* Active=WorldCasts.Find(Id)) return Active;
    auto* Retained=WorldDeliveryRoots.Find(Id); return Retained?&Retained->Cast:nullptr;
}
bool FOGTurnBattle::WorldCastDispatchComplete(const FWorldCast& Cast) const
{
    for (int32 Index=0;Index<Cast.Specification.Steps.Num();++Index)
        if (!Cast.CompletedSteps.Contains(Index) &&
            (!Cast.DispatchedProjectileSteps.Contains(Index) ||
             Cast.ProjectileLaunchCounts.FindRef(Index)!=Cast.Specification.Steps[Index].GetProjectileDeliveryCount())) return false;
    return true;
}
int32 FOGTurnBattle::GetWorldProjectileLaunchCount(const FOGEntityId& Id,int32 Step) const
{
    const auto* Cast=FindWorldDeliveryCast(Id);
    return Cast?Cast->ProjectileLaunchCounts.FindRef(Step):0;
}
bool FOGTurnBattle::ReadWorldProjectile(const FOGEntityId& Id,FOGWorldProjectileView& Out) const
{
    const auto* Found=WorldProjectiles.Find(Id); Out=Found?*Found:FOGWorldProjectileView(); return Found!=nullptr;
}
void FOGTurnBattle::GetWorldProjectiles(TArray<FOGWorldProjectileView>& Out) const
{
    Out.Reset(); for (const auto& Pair:WorldProjectiles) Out.Add(Pair.Value);
    Out.Sort([](const auto& A,const auto& B){return A.LaunchSequence==B.LaunchSequence?
        A.ProjectileId.ToString()<B.ProjectileId.ToString():A.LaunchSequence<B.LaunchSequence;});
}
bool FOGTurnBattle::ReadWorldProjectileRecovery(const FOGEntityId& Id,FOGResolvedCombatAction& Root,
    FOGWorldAbilitySpecification& Specification,FString& Error) const
{
    const auto* Projectile=WorldProjectiles.Find(Id);
    const auto* Cast=Projectile?FindWorldDeliveryCast(Projectile->CastId):nullptr;
    if (!Projectile || !Cast || !Cast->Specification.Steps.IsValidIndex(Projectile->StepIndex))
    { Error=TEXT("Independent projectile has no retained original accepted delivery."); return false; }
    Root=Cast->Root; Specification=Cast->Specification; return true;
}
bool FOGTurnBattle::IsWorldProjectileDamagingStep(const FOGEntityId& Id) const
{
    const auto* Projectile=WorldProjectiles.Find(Id); const auto* Cast=Projectile?FindWorldDeliveryCast(Projectile->CastId):nullptr;
    const auto* Source=Projectile?FindUnit(Projectile->SourceUnitId):nullptr;
    const auto* Ability=Cast && Source?FindAcceptedWorldCastAbility(*Cast,*Source):nullptr;
    if (!Cast || !Projectile || !Ability || !Cast->Specification.Steps.IsValidIndex(Projectile->StepIndex)) return false;
    const auto& Step=Cast->Specification.Steps[Projectile->StepIndex];
    if (Step.bIgnoreDodgeInvulnerability) return false;
    if (!Step.IsProjectileDeliveryIndex(Projectile->DeliveryIndex)) return false;
    for (const auto& Slice:Step.GetProjectilePackets(Projectile->DeliveryIndex))
        if (Ability->Packets.IsValidIndex(Slice.PacketIndex) && Ability->Packets[Slice.PacketIndex].Effect==EOGNativeAbilityEffect::Damage) return true;
    return false;
}
FOGContentId FOGTurnBattle::FindWorldAbilityDefinitionId(const FOGWorldAbilitySpecification& Specification) const
{
    FOGContentId Id;
    for (const auto& Pair:WorldAbilities)
        if (FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(&Pair.Value,&Specification,0))
        { if (Id.IsValid()) return {}; Id=Pair.Key; }
    return Id;
}
const FOGNativeAbilityDefinition* FOGTurnBattle::FindNativeProjectileAbility(const FOGCombatUnitState& Source,
    const FOGContentId& Skill) const
{
    if (!NativeProjectileProof.IsSet() || NativeReactionProof.IsSet()) return nullptr;
    const auto& Proof=NativeProjectileProof.GetValue(); const auto* Cast=FindWorldDeliveryCast(Proof.CastId);
    const auto* Original=FindUnit(Proof.SourceUnitId);
    if (!Cast || !Original || (Proof.SourceUnitId!=Source.UnitEntityId && Proof.GetControllingOwner()!=Source.UnitEntityId) ||
        Proof.SkillId!=Skill || Cast->Root.SourceUnitId!=Proof.SourceUnitId ||
        Cast->Root.SkillId!=Skill || Cast->AcceptedVersion!=Proof.AcceptedVersion || Cast->AcceptedAbilityKey!=Proof.AcceptedAbilityKey ||
        !Cast->DispatchedProjectileSteps.Contains(Proof.StepIndex) || !Cast->Specification.Steps.IsValidIndex(Proof.StepIndex) ||
        Proof.ProjectileId!=WorldProjectileId(Proof.CastId,Proof.StepIndex,Proof.DeliveryIndex) ||
        Proof.DeliveryIndex<0 || Proof.DeliveryIndex>=Cast->ProjectileLaunchCounts.FindRef(Proof.StepIndex)) return nullptr;
    return FindAcceptedWorldCastAbility(*Cast,*Original);
}
bool FOGTurnBattle::HasNativeProjectileProof(const FOGCombatUnitState& Source,const FOGContentId& Skill) const
{ return FindNativeProjectileAbility(Source,Skill)!=nullptr; }

bool FOGTurnBattle::QueryWorldProjectileSource(const FOGWorldProjectileView& Projectile,bool& Allowed,FString& Error) const
{
    Allowed=false; const auto* Cast=FindWorldDeliveryCast(Projectile.CastId); const auto* Source=FindUnit(Projectile.SourceUnitId);
    const auto* Definition=Cast && Source?FindAcceptedWorldCastAbility(*Cast,*Source):nullptr;
    if (!Cast || !Source || !Definition || !Cast->Specification.Steps.IsValidIndex(Projectile.StepIndex))
    { Error=TEXT("Independent projectile lost its exact admitted source history."); return false; }
    switch (Cast->Specification.Steps[Projectile.StepIndex].ProjectileLifecycle.SourceRequirement)
    {
    case EOGWorldProjectileSourceRequirement::AcceptedLaunch: Allowed=true; return true;
    case EOGWorldProjectileSourceRequirement::LivingSource: Allowed=Source->IsAlive(); return true;
    case EOGWorldProjectileSourceRequirement::CurrentGrantAndCapabilities:
        if (!Source->IsAlive() || Source->Presence==EOGCombatPresence::Removed ||
            FindNativeAbility(*Source,Projectile.SkillId)!=Definition || !IsNativeAbilityAuthorized(*Source,Projectile.SkillId)) return true;
        if (SkillAuthority)
        { bool Owned=false; if (!SkillAuthority(*Source,Projectile.SkillId,Owned,Error)) return false; if (!Owned) return true; }
        return QueryNativeCapabilities(*Source,Definition->RequiredSourceCapabilities,Allowed,Error);
    default: Error=TEXT("Independent projectile source maintenance was not authored."); return false;
    }
}
bool FOGTurnBattle::RecordWorldProjectile(EOGCombatLogEventType Type,const FOGWorldProjectileView& Projectile,
    FName Reason,FString& Error,int64 ContactObservation,const TArray<FOGEntityId>* ContactTargets)
{
    if (!Log.CanAppend()) { Error=TEXT("Projectile lifecycle exhausted the combat journal."); return false; }
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("projectile_id"),Projectile.ProjectileId.ToString());
    Data->SetStringField(TEXT("cast_id"),Projectile.CastId.ToString());
    Data->SetNumberField(TEXT("step_index"),Projectile.StepIndex);
    Data->SetNumberField(TEXT("delivery_index"),Projectile.DeliveryIndex);
    Data->SetStringField(TEXT("accepted_native_ability_key"),Projectile.AcceptedAbilityKey);
    if (const auto* Cast=FindWorldDeliveryCast(Projectile.CastId))
        Data->SetStringField(TEXT("cast_started_at_ms_exact"),LexToString(Cast->StartedAt));
    Data->SetStringField(TEXT("launched_at_ms_exact"),LexToString(Projectile.LaunchedAtMilliseconds));
    Data->SetStringField(TEXT("expires_at_ms_exact"),LexToString(Projectile.ExpiresAtMilliseconds));
    Data->SetStringField(TEXT("launch_sequence_exact"),LexToString(Projectile.LaunchSequence));
    Data->SetStringField(TEXT("world_ms_exact"),LexToString(State.WorldElapsedMilliseconds));
    Data->SetStringField(TEXT("reason"),Reason.ToString());
    Data->SetStringField(TEXT("controlling_owner_id"),Projectile.GetControllingOwner().ToString());
    if (ContactObservation>=0) Data->SetStringField(TEXT("contact_observation_ordinal_exact"),LexToString(ContactObservation));
    if (ContactTargets)
    {
        TArray<TSharedPtr<FJsonValue>> Targets;
        for (const auto& Target:*ContactTargets) Targets.Add(MakeShared<FJsonValueString>(Target.ToString()));
        Data->SetArrayField(TEXT("accepted_contact_targets"),Targets);
    }
    if (!Projectile.OwnershipTransfers.IsEmpty())
    {
        TArray<TSharedPtr<FJsonValue>> Transfers;
        for (const auto& Transfer:Projectile.OwnershipTransfers)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("prior_owner"),Transfer.PriorOwner.ToString());
            Row->SetStringField(TEXT("new_owner"),Transfer.NewOwner.ToString());
            Row->SetStringField(TEXT("field_definition"),Transfer.FieldDefinition.ToString());
            Row->SetStringField(TEXT("field_instance"),Transfer.FieldInstance.ToString());
            Row->SetStringField(TEXT("field_action"),Transfer.FieldAction.ToString());
            Row->SetStringField(TEXT("sequence"),LexToString(Transfer.Sequence));
            Row->SetStringField(TEXT("observation"),LexToString(Transfer.Observation));
            Transfers.Add(MakeShared<FJsonValueObject>(Row));
        }
        Data->SetArrayField(TEXT("ownership_transfers"),Transfers);
    }
    const auto Vector=[](const FVector& V)
    { return TArray<TSharedPtr<FJsonValue>>{MakeShared<FJsonValueNumber>(V.X),MakeShared<FJsonValueNumber>(V.Y),MakeShared<FJsonValueNumber>(V.Z)}; };
    Data->SetArrayField(TEXT("launch_origin"),Vector(Projectile.LaunchOrigin));
    Data->SetArrayField(TEXT("launch_direction"),Vector(Projectile.LaunchDirection));
    if (!Projectile.BodyPasses.IsEmpty())
    {
        TArray<TSharedPtr<FJsonValue>> Passes;
        for (const auto& Pass:Projectile.BodyPasses)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("unit_id"),Pass.UnitId.ToString());
            Row->SetNumberField(TEXT("rule"),Pass.RuleIndex);
            Row->SetStringField(TEXT("ordinal"),LexToString(Pass.Observation));
            Row->SetStringField(TEXT("sequence"),LexToString(Pass.Sequence));
            if (Pass.bHasSolidTraversal)
            {
                auto Exact=Pass.SolidTraversal; TArray<uint8> Bytes;
                FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
                FOGWorldSolidTraversal::StaticStruct()->SerializeItem(Archive,&Exact,nullptr);
                if (Archive.IsError() || Memory.IsError() || Bytes.IsEmpty())
                { Error=TEXT("Cannot retain exact solid traversal geometry."); return false; }
                Row->SetStringField(TEXT("solid_geometry_base64"),FBase64::Encode(Bytes));
                Row->SetNumberField(TEXT("paid_capacity"),Pass.PaidCapacity);
                Row->SetBoolField(TEXT("settled_body"),Pass.bSettledBody);
            }
            Passes.Add(MakeShared<FJsonValueObject>(Row));
        }
        Data->SetArrayField(TEXT("body_passes"),Passes);
        Data->SetStringField(TEXT("body_observation_ordinal_exact"),LexToString(Projectile.BodyPasses.Last().Observation));
    }
    Data->SetNumberField(TEXT("surface_deflections"),Projectile.SurfaceDeflections);
    if (Projectile.SurfaceDeflections>0)
    {
        const auto ExactVector=[](const FVector& V)
        { return TArray<TSharedPtr<FJsonValue>>{
            MakeShared<FJsonValueString>(FString::Printf(TEXT("%.17g"),static_cast<double>(V.X))),
            MakeShared<FJsonValueString>(FString::Printf(TEXT("%.17g"),static_cast<double>(V.Y))),
            MakeShared<FJsonValueString>(FString::Printf(TEXT("%.17g"),static_cast<double>(V.Z)))}; };
        Data->SetNumberField(TEXT("surface_response_index"),Projectile.LastSurfaceResponseIndex);
        Data->SetStringField(TEXT("surface_sequence_exact"),LexToString(Projectile.LastSurfaceDeflectionSequence));
        Data->SetStringField(TEXT("surface_observation_ordinal_exact"),LexToString(Projectile.LastSurfaceObservationOrdinal));
        Data->SetArrayField(TEXT("surface_incoming_exact"),ExactVector(Projectile.LastSurfaceIncomingVelocity));
        Data->SetArrayField(TEXT("surface_normal_exact"),ExactVector(Projectile.LastSurfaceNormal));
        Data->SetArrayField(TEXT("surface_velocity_exact"),ExactVector(Projectile.LastSurfaceVelocity));
        Data->SetBoolField(TEXT("guidance_suppressed"),Projectile.bGuidanceSuppressed);
    }
    FOGCombatLogEvent Event; Event.Type=Type; Event.SourceUnitId=Projectile.SourceUnitId; Event.SkillId=Projectile.SkillId;
    Event.AcceptedSkillVersionId=Projectile.AcceptedVersion;
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot retain the exact native projectile lifecycle."); return false; }
    Log.Append(MoveTemp(Event)); return true;
}

bool FOGTurnBattle::LaunchWorldProjectile(const FOGEntityId& Id,int32 StepIndex,const FVector& Origin,
    const FVector& Direction,FString& Error,int32 DeliveryIndex)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    const auto* Cast=WorldCasts.Find(Id); const auto* Source=Cast?FindUnit(Cast->Root.SourceUnitId):nullptr;
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World || !Cast ||
        !Source || !Source->CanAct() || !Cast->Specification.Steps.IsValidIndex(StepIndex) ||
        Cast->CompletedSteps.Contains(StepIndex) ||
        DeliveryIndex!=Cast->ProjectileLaunchCounts.FindRef(StepIndex) ||
        !Cast->Specification.Steps[StepIndex].IsProjectileDeliveryIndex(DeliveryIndex) ||
        Origin.ContainsNaN() || Direction.ContainsNaN() || !Direction.IsNormalized())
    { Error=TEXT("Independent projectile launch needs its unspent accepted source step and actual finite native trajectory."); return false; }
    const auto& Step=Cast->Specification.Steps[StepIndex]; int64 Expires=0;
    const int64 Elapsed=State.WorldElapsedMilliseconds-Cast->StartedAt;
    if (Step.Delivery!=EOGWorldAbilityDelivery::Projectile || Step.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent ||
        Elapsed<Step.OpensAtMilliseconds || Elapsed>Step.ClosesAtMilliseconds || Elapsed>Cast->Specification.DurationMilliseconds ||
        !OGCheckedCombatClock::TryAdd(State.WorldElapsedMilliseconds,Step.ProjectileLifecycle.LifetimeMilliseconds,Expires) ||
        !HasCurrentWorldCastAbility(*Cast,*Source,Error) || !ValidateNativePacketCapabilities(*Source,Cast->Root.SkillId,Error))
    { if (Error.IsEmpty()) Error=TEXT("Independent projectile launch is outside its authored acceptance interval."); return false; }
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Mutation(Candidate.bCombatMutationCandidate,true);
    auto& Accepted=Candidate.WorldCasts.FindChecked(Id);
    FOGWorldProjectileView Projectile; Projectile.ProjectileId=WorldProjectileId(Id,StepIndex,DeliveryIndex);
    Projectile.CastId=Id; Projectile.SourceUnitId=Accepted.Root.SourceUnitId; Projectile.SkillId=Accepted.Root.SkillId;
    Projectile.AcceptedVersion=Accepted.AcceptedVersion; Projectile.AcceptedAbilityKey=Accepted.AcceptedAbilityKey;
    Projectile.StepIndex=StepIndex; Projectile.DeliveryIndex=DeliveryIndex; Projectile.LaunchedAtMilliseconds=State.WorldElapsedMilliseconds;
    Projectile.ExpiresAtMilliseconds=Expires; Projectile.LaunchSequence=Candidate.Log.GetNextSequence();
    Projectile.LaunchOrigin=Origin; Projectile.LaunchDirection=Direction;
    Accepted.DispatchedProjectileSteps.Add(StepIndex); Accepted.ProjectileLaunchCounts.Add(StepIndex,DeliveryIndex+1);
    Candidate.WorldProjectiles.Add(Projectile.ProjectileId,Projectile);
    if (!Candidate.RecordWorldProjectile(EOGCombatLogEventType::ProjectileLaunched,Projectile,TEXT("physical_launch"),Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}

bool FOGTurnBattle::FilterWorldProjectileContacts(const FOGEntityId& Id,const TArray<FOGEntityId>& Raw,
    TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset(); const auto* Projectile=WorldProjectiles.Find(Id);
    const auto* Cast=Projectile?FindWorldDeliveryCast(Projectile->CastId):nullptr;
    const auto* Source=Projectile?FindUnit(Projectile->SourceUnitId):nullptr;
    const auto* Definition=Cast && Source?FindAcceptedWorldCastAbility(*Cast,*Source):nullptr;
    const auto* Controller=Projectile?FindUnit(Projectile->GetControllingOwner()):nullptr;
    if (!Projectile || !Cast || !Source || !Definition || !Controller)
    { Error=TEXT("Physical projectile contact lost its original accepted packet authority or controller."); return false; }
    bool Allowed=false; if (!QueryWorldProjectileSource(*Projectile,Allowed,Error)) return false;
    if (!Allowed) return true;
    const bool Single=Definition->Targets==EOGNativeAbilityTargets::Self || Definition->Targets==EOGNativeAbilityTargets::SingleAlly ||
        Definition->Targets==EOGNativeAbilityTargets::SingleEnemy;
    auto Contact=Cast->Root; Contact.SourceUnitId=Controller->UnitEntityId;
    if (!Projectile->OwnershipTransfers.IsEmpty()) Contact.TargetUnitIds.Reset();
    for (const auto& Target:Raw)
        if (const auto* Unit=FindUnit(Target); Unit && !Projectile->HasPassed(Target) && IsNativeAbilityTarget(Contact,*Controller,*Unit,*Definition) &&
            (!Single || Contact.TargetUnitIds.IsEmpty() || Contact.TargetUnitIds[0]==Target)) Out.AddUnique(Target);
    Out.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    if (Single && Out.Num()>1) Out.SetNum(1);
    return true;
}

bool FOGTurnBattle::ApplyWorldProjectileContact(const FOGEntityId& Id,const TArray<FOGEntityId>& Contacts,FString& Error)
{ return SettleWorldBodyContact(Id,Contacts,nullptr,Error); }

bool FOGTurnBattle::SettleWorldBodyContact(const FOGEntityId& Id,const TArray<FOGEntityId>& Contacts,
    const FOGNativeProjectileHitWitness* Hit,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    const auto* Live=WorldProjectiles.Find(Id);
    if (!Live || State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        State.WorldElapsedMilliseconds>=Live->ExpiresAtMilliseconds)
    { Error=TEXT("Physical projectile contact has no live accepted delivery window."); return false; }
    auto Projectile=*Live;
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Mutation(Candidate.bCombatMutationCandidate,true);
    {
    TGuardValue<bool> Settlement(Candidate.bSettlingIndependentDelivery,true);
    auto* Cast=Candidate.FindMutableWorldDeliveryCast(Projectile.CastId);
    auto* Source=Candidate.FindMutableUnit(Projectile.SourceUnitId);
    auto* Controller=Candidate.FindMutableUnit(Projectile.GetControllingOwner());
    const auto* Definition=Cast && Source?Candidate.FindAcceptedWorldCastAbility(*Cast,*Source):nullptr;
    if (!Cast || !Source || !Controller || !Definition || Cast->CompletedSteps.Contains(Projectile.StepIndex))
    { Error=TEXT("Independent delivery was already consumed or lost its source."); return false; }
    TArray<FOGEntityId> Eligible;
    if (!Candidate.FilterWorldProjectileContacts(Id,Contacts,Eligible,Error)) return false;
    if (Eligible.Num()!=Contacts.Num()) { Error=TEXT("Projectile target set does not match its actual accepted recipients."); return false; }
    bool Affordable=true;
    if (!Cast->bCostsPaid && !Eligible.IsEmpty())
    {
        for (const auto& Cost:Definition->ResourceCosts)
        {
            const auto* Resource=Source->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Cost.ResourceId;});
            if (!Resource || !Candidate.ValidateNativeResource(*Source,*Resource,Error)) return false;
            Affordable&=Resource->Value>=Cost.Amount;
        }
        if (!Definition->SourceNonlethalHpCost.IsZero())
        {
            FOGLargeNumber Remaining;
            if (!FOGLargeNumber::TrySubtract(Source->CurrentHp,Definition->SourceNonlethalHpCost,Remaining))
            { Error=TEXT("The original projectile contact cost cannot be represented exactly."); return false; }
            Affordable&=Remaining.GetSign()>0;
        }
    }
    if (!Eligible.IsEmpty() && Affordable)
    {
        FOGResolvedCombatAction Action=Cast->Root; Action.TargetUnitIds=Eligible;
        FOGDeterministicRng Rng(Cast->Seed^(static_cast<uint64>(Projectile.StepIndex+1)*0x9e3779b97f4a7c15ull)^
            (static_cast<uint64>(Projectile.DeliveryIndex)*0xd1b54a32d192ed03ull)^
            (static_cast<uint64>(Projectile.BodyPasses.Num())*0x94d049bb133111ebull));
        TGuardValue<TOptional<FOGWorldProjectileView>> Proof(Candidate.NativeProjectileProof,TOptional<FOGWorldProjectileView>(Projectile));
        if (!Cast->bCostsPaid)
        {
            if (!Candidate.SpendNativeAbilityCosts(Action,*Source,Error) || !Candidate.ExecuteNativeEffects(Action,true,Rng,Error,1)) return false;
            Cast->bCostsPaid=true;
        }
        if (!Projectile.OwnershipTransfers.IsEmpty())
        {
            if (!Definition->Effects.IsEmpty() || !Definition->BeforeEffectProgram.IsEmpty() || !Definition->AfterEffectProgram.IsEmpty() || Definition->TurnActionValueDelta!=0)
            { Error=TEXT("Transferred delivery lost its admitted packet-only authority."); return false; }
            for (const auto& Target:Eligible) Cast->TransferredContactTargets.AddUnique(Target);
            Action.SourceUnitId=Controller->UnitEntityId;
            if (!Candidate.ExecuteNativePacketSlices(Action,*Controller,Cast->Specification.Steps[Projectile.StepIndex].GetProjectilePackets(Projectile.DeliveryIndex),Rng,Error)) return false;
        }
        else
        {
        auto BeforeTargets=Action; BeforeTargets.TargetUnitIds.Reset();
        for (const auto& Target:Eligible)
        {
            Cast->ContactTargets.AddUnique(Target);
            if (!Cast->BeforeEffectTargets.Contains(Target)) { Cast->BeforeEffectTargets.Add(Target); BeforeTargets.TargetUnitIds.Add(Target); }
        }
        if ((!BeforeTargets.TargetUnitIds.IsEmpty() && !Candidate.ExecuteNativeEffects(BeforeTargets,true,Rng,Error,2)) ||
            !Candidate.ExecuteNativePacketSlices(Action,*Source,Cast->Specification.Steps[Projectile.StepIndex].GetProjectilePackets(Projectile.DeliveryIndex),Rng,Error)) return false;
        }
        Cast->bHadContact=true;
    }
    bool Passed=false, SourceAllowed=false;
    if (!Candidate.QueryWorldProjectileSource(Projectile,SourceAllowed,Error)) return false;
    const bool SettledBody=Affordable && Eligible.Num()==1 && Hit && Hit->UnitId==Eligible[0] && Hit->bHasCharacterBody;
    const bool EarlierBody=Hit && Hit->UnitId.IsValid() && Hit->bHasCharacterBody && Projectile.HasPassed(Hit->UnitId);
    const bool Environment=Hit && !Hit->UnitId.IsValid() && !Hit->bHasCharacterBody;
    if (SourceAllowed && Hit && (SettledBody || EarlierBody || Environment) &&
        Hit->bBlockingHit && !Hit->bStartPenetrating && Hit->bHasIncomingVelocity &&
        Hit->bFieldIdentityResolved && !Hit->FieldInstanceId.IsValid() && Hit->bHasSolidTraversal &&
        Hit->SolidTraversal.ComponentPath==Hit->ComponentPath &&
        Hit->SolidTraversal.ComponentClassPath==Hit->ComponentClassPath &&
        Hit->SolidTraversal.ComponentTransform.Equals(Hit->ComponentTransform,0.0) &&
        Hit->SolidTraversal.MaterialPath==Hit->PhysicalMaterialPath &&
        Hit->SolidTraversal.Entry==Hit->ImpactPoint && Hit->SolidTraversal.CenterEntry==Hit->Location &&
        Hit->SolidTraversal.Direction==Hit->IncomingVelocity.GetSafeNormal())
    {
        const auto& Step=Cast->Specification.Steps[Projectile.StepIndex];
        int32 Capacity=0;
        const int32 RuleIndex=Step.BodyPassRules.IndexOfByPredicate([&](const auto& Rule)
        { return (!Environment || Rule.bAllowEnvironment) && Rule.Accepts(Hit->PhysicalMaterialPath,Hit->IncomingVelocity,Hit->ImpactNormal) &&
            Rule.TraversalCost(Hit->SolidTraversal,Capacity); });
        if (RuleIndex!=INDEX_NONE && Capacity<=Projectile.RemainingBodyCapacity(Step) &&
            Step.ProjectileTrajectory.Shape==EOGWorldProjectileShape::Sphere &&
            Hit->SolidTraversal.ProjectileRadius==Step.RadiusCentimeters)
        {
            auto& Pass=Projectile.BodyPasses.AddDefaulted_GetRef();
            Pass.UnitId=Hit->UnitId; Pass.RuleIndex=RuleIndex; Pass.Observation=Hit->ObservationOrdinal;
            Pass.Sequence=Candidate.Log.GetNextSequence(); Pass.bHasSolidTraversal=true;
            Pass.SolidTraversal=Hit->SolidTraversal; Pass.PaidCapacity=Capacity; Pass.bSettledBody=SettledBody;
            if (Pass.Sequence==MAX_int64 || !Projectile.ValidateSurfaceState(Step,Pass.Sequence+1,Error)) return false;
            Candidate.WorldProjectiles.FindChecked(Id)=Projectile;
            Passed=true;
        }
    }
    const FName Outcome=Passed?FName(TEXT("accepted_body_pass")):!Affordable?FName(TEXT("unpaid_impact")):Eligible.IsEmpty()?FName(TEXT("physical_obstruction")):FName(TEXT("accepted_impact"));
    const TArray<FOGEntityId> Settled=Affordable?Eligible:TArray<FOGEntityId>();
    if (!Candidate.RecordWorldProjectile(EOGCombatLogEventType::ProjectileContact,Projectile,Outcome,Error,Hit?Hit->ObservationOrdinal:-1,&Settled)) return false;
    Candidate.FlushTriggerRuntimeQueueToBattleQueue();
    // The retained source action owns one passive activation budget across
    // its launch, later contacts and terminal effects, even after another action.
    auto Activations=Cast->Activations;
    if (!Candidate.ResolveNativeReactions(Error,&Activations)) return false;
    if (auto* Retained=Candidate.FindMutableWorldDeliveryCast(Projectile.CastId)) Retained->Activations=MoveTemp(Activations);
    if ((!Passed && !Candidate.RetireWorldProjectileMutating(Id,Outcome,Error)) ||
        !Candidate.ResolvePendingReplacementsMutating(Error)) return false;
    }
    if (!Candidate.ResolvePendingReplacementsMutating(Error) || !Candidate.ReconcileWorldProjectilesMutating(Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}

bool FOGTurnBattle::RetainWorldDeliveryRoot(const FWorldCast& Cast,bool CompletedNormally,FString& Error)
{
    if (Cast.DispatchedProjectileSteps.IsEmpty()) return true;
    FWorldDeliveryRoot Retained; Retained.Cast=Cast; Retained.bCompletedNormally=CompletedNormally;
    Retained.bAfterEffectsSettled=!CompletedNormally || Cast.Specification.IndependentDeliverySettlement==EOGWorldDeliverySettlement::SourceActionEnd;
    WorldDeliveryRoots.Add(Cast.Root.ActionId,MoveTemp(Retained));
    TArray<FOGEntityId> Retire;
    for (const auto& Pair:WorldProjectiles) if (Pair.Value.CastId==Cast.Root.ActionId)
    {
        const auto& Policy=Cast.Specification.Steps[Pair.Value.StepIndex].ProjectileLifecycle;
        if ((CompletedNormally?Policy.OnCastCompleted:Policy.OnCastCancelled)==EOGWorldProjectileContinuation::Retire) Retire.Add(Pair.Key);
    }
    Retire.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Retire)
    {
        const auto Projectile=WorldProjectiles.FindChecked(Id); WorldProjectiles.Remove(Id);
        bool Remaining=false;
        for (const auto& Other:WorldProjectiles)
            Remaining|=Other.Value.CastId==Projectile.CastId && Other.Value.StepIndex==Projectile.StepIndex;
        if (!Remaining) WorldDeliveryRoots.FindChecked(Cast.Root.ActionId).Cast.CompletedSteps.Add(Projectile.StepIndex);
        if (!RecordWorldProjectile(EOGCombatLogEventType::ProjectileRetired,Projectile,
            CompletedNormally?FName(TEXT("source_action_completed")):FName(TEXT("source_action_cancelled")),Error)) return false;
    }
    // Cancellation may occur after a partially dispatched step's earlier
    // deliveries already settled. Unlaunched ordinals remain unspent; they
    // are never fabricated as misses or recreated after the source ends.
    auto& Ended=WorldDeliveryRoots.FindChecked(Cast.Root.ActionId).Cast;
    for (const int32 Step:Ended.DispatchedProjectileSteps)
    {
        bool Remaining=false;
        for (const auto& Other:WorldProjectiles)
            Remaining|=Other.Value.CastId==Cast.Root.ActionId && Other.Value.StepIndex==Step;
        if (!Remaining) Ended.CompletedSteps.Add(Step);
    }
    return true;
}
bool FOGTurnBattle::SettleWorldDeliveryRoot(const FOGEntityId& Id,FString& Error)
{
    auto* Root=WorldDeliveryRoots.Find(Id); if (!Root) return true;
    for (const auto& Pair:WorldProjectiles) if (Pair.Value.CastId==Id) return true;
    // Encounter retirement closes the accepted executor. A retained source
    // delivery cannot reopen a concluded battle with delayed terminal effects.
    if (State.Status!=EOGTurnBattleStatus::Running) { WorldDeliveryRoots.Remove(Id); return true; }
    {
    TGuardValue<bool> Settlement(bSettlingIndependentDelivery,true);
    if (!Root->bAfterEffectsSettled)
    {
        Root->bAfterEffectsSettled=true;
        auto* Source=FindMutableUnit(Root->Cast.Root.SourceUnitId);
        if (!Source) { Error=TEXT("Completed delivery lost its original canonical resource owner."); return false; }
        if (Root->bCompletedNormally && Root->Cast.bCostsPaid)
        {
            TArray<int32> Steps=Root->Cast.DispatchedProjectileSteps.Array(); Steps.Sort();
            if (Steps.IsEmpty()) { Error=TEXT("Deferred source effects require an actual accepted projectile launch."); return false; }
            FOGWorldProjectileView Proof; Proof.CastId=Id; Proof.StepIndex=Steps[0]; Proof.ProjectileId=WorldProjectileId(Id,Proof.StepIndex);
            Proof.SourceUnitId=Source->UnitEntityId; Proof.SkillId=Root->Cast.Root.SkillId;
            Proof.AcceptedVersion=Root->Cast.AcceptedVersion; Proof.AcceptedAbilityKey=Root->Cast.AcceptedAbilityKey;
            auto Action=Root->Cast.Root; Action.TargetUnitIds=Root->Cast.ContactTargets;
            FOGDeterministicRng Rng(Root->Cast.Seed^0xd1b54a32d192ed03ull);
            {
                TGuardValue<TOptional<FOGWorldProjectileView>> Delivery(NativeProjectileProof,TOptional<FOGWorldProjectileView>(Proof));
                if (!ExecuteNativeEffects(Action,false,Rng,Error) || !GrantNativeAbilityResources(Action,*Source,Error)) return false;
            }
            FlushTriggerRuntimeQueueToBattleQueue();
            auto Activations=Root->Cast.Activations;
            if (!ResolveNativeReactions(Error,&Activations) || !ResolvePendingReplacementsMutating(Error)) return false;
        }
    }
    WorldDeliveryRoots.Remove(Id);
    }
    return ResolvePendingReplacementsMutating(Error);
}
bool FOGTurnBattle::RetireWorldProjectileMutating(const FOGEntityId& Id,FName Reason,FString& Error)
{
    const auto* Live=WorldProjectiles.Find(Id); if (!Live) return true;
    if (Reason.IsNone()) { Error=TEXT("Projectile retirement requires its actual lifecycle cause."); return false; }
    const auto Projectile=*Live; auto* Cast=FindMutableWorldDeliveryCast(Projectile.CastId);
    if (!Cast) { Error=TEXT("Projectile retirement lost its exact accepted source action."); return false; }
    WorldProjectiles.Remove(Id);
    bool Remaining=false;
    for (const auto& Other:WorldProjectiles)
        Remaining|=Other.Value.CastId==Projectile.CastId && Other.Value.StepIndex==Projectile.StepIndex;
    if (!Remaining && (!WorldCasts.Contains(Projectile.CastId) ||
        Cast->ProjectileLaunchCounts.FindRef(Projectile.StepIndex)==Cast->Specification.Steps[Projectile.StepIndex].GetProjectileDeliveryCount()))
        Cast->CompletedSteps.Add(Projectile.StepIndex);
    return RecordWorldProjectile(EOGCombatLogEventType::ProjectileRetired,Projectile,Reason,Error) &&
        SettleWorldDeliveryRoot(Projectile.CastId,Error);
}
bool FOGTurnBattle::RetireWorldProjectile(const FOGEntityId& Id,FName Reason,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Mutation(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.RetireWorldProjectileMutating(Id,Reason,Error) || !Candidate.ReconcileWorldProjectilesMutating(Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
int64 FOGTurnBattle::GetNextWorldProjectileTime() const
{
    int64 Next=-1;
    for (const auto& Pair:WorldProjectiles)
        if (Next<0 || Pair.Value.ExpiresAtMilliseconds<Next) Next=Pair.Value.ExpiresAtMilliseconds;
    return Next;
}
bool FOGTurnBattle::ReconcileWorldProjectilesMutating(FString& Error)
{
    TArray<FOGEntityId> Ids; WorldProjectiles.GetKeys(Ids); Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Ids)
    {
        const auto* Live=WorldProjectiles.Find(Id); if (!Live) continue;
        const auto Projectile=*Live; const auto* Cast=FindWorldDeliveryCast(Projectile.CastId);
        if (!Cast || !Cast->Specification.Steps.IsValidIndex(Projectile.StepIndex))
        { Error=TEXT("An independent flight lost its source-authored lifecycle."); return false; }
        const auto& Policy=Cast->Specification.Steps[Projectile.StepIndex].ProjectileLifecycle;
        FName Reason;
        if (State.Status!=EOGTurnBattleStatus::Running) Reason=TEXT("encounter_ended");
        else if (State.ExecutionMode!=EOGCombatExecutionMode::World && Policy.OnModeExit==EOGWorldProjectileModeExit::Retire)
            Reason=TEXT("world_phase_exited");
        else if (State.WorldElapsedMilliseconds>=Projectile.ExpiresAtMilliseconds) Reason=TEXT("authored_lifetime_expired");
        else
        {
            bool Allowed=false; if (!QueryWorldProjectileSource(Projectile,Allowed,Error)) return false;
            if (!Allowed) Reason=TEXT("authored_source_requirement_lost");
        }
        if (!Reason.IsNone() && !RetireWorldProjectileMutating(Id,Reason,Error)) return false;
    }
    return true;
}
bool FOGTurnBattle::ReconcileWorldProjectiles(FString& Error)
{
    if (WorldProjectiles.IsEmpty()) return true;
    if (bCombatMutationCandidate) return ReconcileWorldProjectilesMutating(Error);
    if (!CanBeginRootCombatMutation(Error)) return false;
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> Mutation(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.ReconcileWorldProjectilesMutating(Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
