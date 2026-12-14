#include "Combat/OGWorldAbilityDefinition.h"
#include "Combat/OGTurnBattle.h"
#include "PhysicalMaterials/PhysicalMaterial.h"

namespace
{
bool SurfaceFailure(FString& Error,const TCHAR* Message) { Error=Message; return false; }
}
bool FOGWorldProjectileSurfaceResponse::Validate(FString& Error) const
{
    const auto Path=PhysicalMaterial.ToSoftObjectPath();
    if (PhysicalMaterial.IsNull() || !Path.IsValid() || !Path.GetSubPathString().IsEmpty() ||
        !Path.GetAssetPathString().StartsWith(TEXT("/Game/")) || !FMath::IsFinite(SpeedRetention) ||
        SpeedRetention<=0 || SpeedRetention>1)
        return SurfaceFailure(Error,TEXT("Surface reflection requires an exact native material and authored finite speed retention in (0,1]."));
    return true;
}
bool FOGWorldProjectileSurfaceResponse::Reflect(const FVector& Incoming,const FVector& Normal,FVector& Out,FString& Error) const
{
    Out=FVector::ZeroVector;
    if (!Validate(Error) || !Incoming.IsFinite() || Incoming.IsNearlyZero() || !Normal.IsFinite() ||
        !Normal.IsNormalized() || FVector::DotProduct(Incoming,Normal)>=0)
    { if (Error.IsEmpty()) Error=TEXT("Surface reflection needs a real incoming trajectory and facing native collision normal."); return false; }
    Out=(Incoming-2.0*FVector::DotProduct(Incoming,Normal)*Normal)*SpeedRetention;
    if (!Out.IsFinite() || Out.IsNearlyZero() || FVector::DotProduct(Out,Normal)<=0)
        return SurfaceFailure(Error,TEXT("The authored surface response has no representable outgoing physical trajectory."));
    return true;
}
bool FOGWorldBodyPassRule::Accepts(const FString& Material,const FVector& Velocity,const FVector& Normal) const
{
    if (Material.IsEmpty() || PhysicalMaterial.ToSoftObjectPath().ToString()!=Material ||
        !Velocity.IsFinite() || Velocity.IsNearlyZero() || !Normal.IsFinite() || !Normal.IsNormalized()) return false;
    const double Facing=-FVector::DotProduct(Velocity.GetSafeNormal(),Normal);
    return Facing>0 && Facing>=MinimumFacingCosine && !(Velocity*SpeedRetention).IsNearlyZero();
}
int32 FOGWorldProjectileView::RemainingBodyCapacity(const FOGWorldAbilityStep& Step) const
{
    int32 Remaining=Step.BodyPassCapacity;
    for (const auto& Pass:BodyPasses)
    {
        if (!Step.BodyPassRules.IsValidIndex(Pass.RuleIndex)) return -1;
        const auto& Rule=Step.BodyPassRules[Pass.RuleIndex];
        int32 Cost=Rule.CapacityCost;
        if (Pass.bHasSolidTraversal && (Step.ProjectileTrajectory.Shape!=EOGWorldProjectileShape::Sphere ||
            Pass.SolidTraversal.ProjectileRadius!=Step.RadiusCentimeters || !Rule.TraversalCost(Pass.SolidTraversal,Cost) || Cost!=Pass.PaidCapacity ||
            (!Pass.UnitId.IsValid() && !Rule.bAllowEnvironment))) return -1;
        if (Cost<=0 || Cost>Remaining) return -1;
        Remaining-=Cost;
    }
    return Remaining;
}
bool FOGWorldProjectileView::HasSameLaunch(const FOGWorldProjectileView& Other) const
{
    return ProjectileId==Other.ProjectileId && CastId==Other.CastId && SourceUnitId==Other.SourceUnitId &&
        SkillId==Other.SkillId && AcceptedVersion==Other.AcceptedVersion && AcceptedAbilityKey==Other.AcceptedAbilityKey &&
        StepIndex==Other.StepIndex && DeliveryIndex==Other.DeliveryIndex && LaunchedAtMilliseconds==Other.LaunchedAtMilliseconds &&
        ExpiresAtMilliseconds==Other.ExpiresAtMilliseconds && LaunchSequence==Other.LaunchSequence &&
        LaunchOrigin==Other.LaunchOrigin && LaunchDirection==Other.LaunchDirection;
}
bool FOGWorldProjectileView::ValidateSurfaceState(const FOGWorldAbilityStep& Step,int64 NextSequence,FString& Error) const
{
    if (RemainingBodyCapacity(Step)<0) return SurfaceFailure(Error,TEXT("Body passage exceeds its retained material capacity."));
    FOGEntityId Controller=SourceUnitId;
    int64 TransferSequence=LaunchSequence,TransferObservation=-1;
    if (OwnershipTransfers.Num()>SurfaceDeflections)
        return SurfaceFailure(Error,TEXT("Ownership transfers cannot exceed actual reflected contacts."));
    for (const auto& Transfer:OwnershipTransfers)
    {
        if (Transfer.PriorOwner!=Controller || !Transfer.NewOwner.IsValid() || Transfer.NewOwner==Controller ||
            !Transfer.FieldDefinition.IsValid() || !Transfer.FieldInstance.IsValid() || !Transfer.FieldAction.IsValid() ||
            Transfer.Sequence<=TransferSequence || Transfer.Sequence>LastSurfaceDeflectionSequence ||
            Transfer.Observation<=TransferObservation || Transfer.Observation>LastSurfaceObservationOrdinal)
            return SurfaceFailure(Error,TEXT("Transferred projectile custody has invalid causal ancestry."));
        Controller=Transfer.NewOwner; TransferSequence=Transfer.Sequence; TransferObservation=Transfer.Observation;
    }
    TSet<FOGEntityId> Seen;
    int64 Prior=LaunchSequence,Order=-1;
    for (const auto& Pass:BodyPasses)
    {
        const bool SettledBody=Pass.bHasSolidTraversal?Pass.bSettledBody:true;
        if ((!Pass.bHasSolidTraversal && !Pass.UnitId.IsValid()) ||
            (SettledBody && (!Pass.UnitId.IsValid() || Seen.Contains(Pass.UnitId))) ||
            (Pass.UnitId.IsValid() && !SettledBody && !Seen.Contains(Pass.UnitId)) ||
            Pass.Sequence<=Prior || Pass.Sequence>=NextSequence ||
            Pass.Observation<=Order || Pass.Observation==MAX_int64 || Pass.Sequence==LastSurfaceDeflectionSequence ||
            Pass.Observation==LastSurfaceObservationOrdinal ||
            ((Pass.Sequence<LastSurfaceDeflectionSequence)!=(Pass.Observation<LastSurfaceObservationOrdinal)))
            return SurfaceFailure(Error,TEXT("Body passage repeats a recipient or conflicts with the original contact order."));
        if (SettledBody) Seen.Add(Pass.UnitId);
        Prior=Pass.Sequence; Order=Pass.Observation;
    }
    if (SurfaceDeflections==0)
    {
        if (LastSurfaceResponseIndex==INDEX_NONE && LastSurfaceDeflectionSequence==-1 && LastSurfaceObservationOrdinal==-1 &&
            LastSurfaceIncomingVelocity.IsZero() && LastSurfaceNormal.IsZero() && LastSurfaceVelocity.IsZero() && !bGuidanceSuppressed) return true;
        return SurfaceFailure(Error,TEXT("An undeflected delivery cannot assert later native surface state."));
    }
    if (SurfaceDeflections<0 || SurfaceDeflections>Step.MaximumSurfaceDeflections ||
        !Step.ProjectileSurfaceResponses.IsValidIndex(LastSurfaceResponseIndex) || LastSurfaceDeflectionSequence<=LaunchSequence ||
        LastSurfaceDeflectionSequence>=NextSequence || LastSurfaceObservationOrdinal<0 || LastSurfaceObservationOrdinal==MAX_int64 ||
        LastSurfaceIncomingVelocity.SizeSquared()>FMath::Square(static_cast<double>(Step.ProjectileSpeed)*1.01))
        return SurfaceFailure(Error,TEXT("Retained surface state is outside its original delivery source or causal history."));
    const auto& Response=Step.ProjectileSurfaceResponses[LastSurfaceResponseIndex]; FVector Expected;
    if (!Response.Reflect(LastSurfaceIncomingVelocity,LastSurfaceNormal,Expected,Error) || Expected!=LastSurfaceVelocity ||
        (Response.bSuppressFurtherGuidance && !bGuidanceSuppressed) ||
        (bGuidanceSuppressed && !Step.ProjectileSurfaceResponses.ContainsByPredicate([](const auto& Item){return Item.bSuppressFurtherGuidance;})))
        return SurfaceFailure(Error,TEXT("Retained deflection differs from its actual source-authored material response."));
    return true;
}

bool FOGTurnBattle::TryDeflectWorldProjectile(const FOGEntityId& Id,const FString& Material,bool HasBody,
    const FVector& Incoming,const FVector& Normal,int64 ObservationOrdinal,bool& Deflected,FString& Error)
{
    Deflected=false;
    if (!CanBeginRootCombatMutation(Error)) return false;
    FOGTurnBattle Candidate=*this;
    Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Mutation(Candidate.bCombatMutationCandidate,true);
    bool Changed=false;
    if (!Candidate.DeflectInCandidate(Id,Material,HasBody,Incoming,Normal,ObservationOrdinal,Changed,Error)) return false;
    if (!Changed) return true;
    if (!CommitCombatCandidate(MoveTemp(Candidate),Error)) return false;
    Deflected=true; return true;
}
bool FOGTurnBattle::DeflectInCandidate(const FOGEntityId& Id,const FString& Material,bool HasBody,
    const FVector& Incoming,const FVector& Normal,int64 ObservationOrdinal,bool& Deflected,FString& Error,const FOGNativeFieldInstance* TransferField)
{
    Deflected=false;
    auto& Candidate=*this;
    const auto* Flight=WorldProjectiles.Find(Id);
    const auto* Cast=Flight?FindWorldDeliveryCast(Flight->CastId):nullptr;
    if (!Flight || !Cast || !Cast->Specification.Steps.IsValidIndex(Flight->StepIndex) ||
        State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        State.WorldElapsedMilliseconds>=Flight->ExpiresAtMilliseconds || ObservationOrdinal<0)
        return SurfaceFailure(Error,TEXT("Material response has no exact live independent delivery frontier."));
    const auto& Step=Cast->Specification.Steps[Flight->StepIndex];
    if (Step.ProjectileSurfaceResponses.IsEmpty() || Flight->SurfaceDeflections>=Step.MaximumSurfaceDeflections) return true;
    const int32 Index=Step.ProjectileSurfaceResponses.IndexOfByPredicate([&](const auto& Response)
    { return Response.PhysicalMaterial.ToSoftObjectPath().ToString()==Material && (!Response.bEnvironmentOnly || !HasBody); });
    if (Index==INDEX_NONE) return true;
    bool Allowed=false; if (!QueryWorldProjectileSource(*Flight,Allowed,Error)) return false;
    if (!Allowed) return true;
    if (ObservationOrdinal<=Flight->LastSurfaceObservationOrdinal || ObservationOrdinal==MAX_int64)
        return SurfaceFailure(Error,TEXT("A native collision cannot be reused as a second surface response."));
    const auto& Response=Step.ProjectileSurfaceResponses[Index];
    if (!Response.Validate(Error)) return false;
    FVector Outgoing; FString GeometryError;
    // A tangential hit or unusably small outgoing velocity still has the
    // original ordinary contact path and cannot retain a stalled flight.
    if (!Response.Reflect(Incoming,Normal,Outgoing,GeometryError)) return true;
    if (!Candidate.Log.CanAppend() || Candidate.Log.GetNextSequence()==MAX_int64)
        return SurfaceFailure(Error,TEXT("Surface response exhausted the original delivery journal."));
    auto& Updated=Candidate.WorldProjectiles.FindChecked(Id);
    ++Updated.SurfaceDeflections; Updated.LastSurfaceResponseIndex=Index;
    Updated.LastSurfaceObservationOrdinal=ObservationOrdinal;
    Updated.LastSurfaceDeflectionSequence=Candidate.Log.GetNextSequence();
    Updated.LastSurfaceIncomingVelocity=Incoming; Updated.LastSurfaceNormal=Normal; Updated.LastSurfaceVelocity=Outgoing;
    Updated.bGuidanceSuppressed|=Response.bSuppressFurtherGuidance;
    if (TransferField && Response.bAllowOwnershipTransfer && TransferField->OwnerUnitId!=Updated.GetControllingOwner())
    {
        const auto* Original=FindUnit(Updated.SourceUnitId);
        const auto* Definition=Original?FindAcceptedWorldCastAbility(*Cast,*Original):nullptr;
        // Effects retain independent source/version ownership and cannot be silently reassigned.
        if (Definition && Definition->Effects.IsEmpty() && Definition->BeforeEffectProgram.IsEmpty() &&
            Definition->AfterEffectProgram.IsEmpty() && Definition->TurnActionValueDelta==0 &&
            (Step.ProjectileTrajectory.Guidance==EOGWorldProjectileGuidance::Ballistic || Updated.bGuidanceSuppressed))
        {
            const auto PriorOwner=Updated.GetControllingOwner();
            auto& Transfer=Updated.OwnershipTransfers.AddDefaulted_GetRef();
            Transfer.PriorOwner=PriorOwner;
            Transfer.NewOwner=TransferField->OwnerUnitId; Transfer.FieldDefinition=TransferField->DefinitionId;
            Transfer.FieldInstance=TransferField->InstanceId; Transfer.FieldAction=TransferField->SourceActionId;
            Transfer.Observation=ObservationOrdinal; Transfer.Sequence=Updated.LastSurfaceDeflectionSequence;
        }
    }
    if (!Updated.ValidateSurfaceState(Step,Candidate.Log.GetNextSequence()+1,Error) ||
        !Candidate.RecordWorldProjectile(EOGCombatLogEventType::ProjectileContact,Updated,TEXT("physical_surface_deflection"),Error)) return false;
    Deflected=true; return true;
}
