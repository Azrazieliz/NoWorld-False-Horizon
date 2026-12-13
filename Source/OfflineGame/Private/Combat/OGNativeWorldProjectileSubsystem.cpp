#include "Combat/OGNativeWorldProjectileSubsystem.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Combat/OGNativeCombatSpatialQuery.h"
#include "Combat/OGWorldSolidTraversal.h"
#include "Combat/OGTurnBattle.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Components/PrimitiveComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Materials/MaterialInterface.h"
#include "Misc/LexFromString.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGStartingRegionPresentation.h"

namespace
{
bool ProjectileFailure(FString& Error,const TCHAR* Message) { Error=Message; return false; }
bool SameView(const FOGWorldProjectileView& A,const FOGWorldProjectileView& B)
{ return FOGWorldProjectileView::StaticStruct()->CompareScriptStruct(&A,&B,0); }
bool SameSpec(const FOGWorldAbilitySpecification& A,const FOGWorldAbilitySpecification& B)
{ return FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(&A,&B,0); }
bool FiniteTransform(const FTransform& Transform)
{
    return !Transform.ContainsNaN() && Transform.GetRotation().IsNormalized() &&
        !Transform.GetTranslation().ContainsNaN() && !Transform.GetScale3D().ContainsNaN();
}
bool ValidateHit(const FOGNativeProjectileHitWitness& Hit,FString& Error)
{
    if (!Hit.bBlockingHit || Hit.ComponentName.IsNone() || Hit.ComponentPath.IsEmpty() || Hit.ComponentClassPath.IsEmpty() ||
        (Hit.bHasActor && (Hit.ActorPath.IsEmpty() || Hit.ActorClassPath.IsEmpty() || !FiniteTransform(Hit.BodyTransform))) ||
        (!Hit.bHasActor && (!Hit.ActorPath.IsEmpty() || !Hit.ActorClassPath.IsEmpty() || Hit.UnitId.IsValid() || Hit.FieldInstanceId.IsValid() || Hit.bHasCharacterBody)) ||
        Hit.ObservedWorldMilliseconds<0 || Hit.ObservationOrdinal<0 ||
        Hit.Location.ContainsNaN() || Hit.ImpactPoint.ContainsNaN() || Hit.Normal.ContainsNaN() ||
        Hit.ImpactNormal.ContainsNaN() || Hit.TraceStart.ContainsNaN() || Hit.TraceEnd.ContainsNaN() ||
        !FiniteTransform(Hit.ComponentTransform) ||
        !FMath::IsFinite(Hit.Time) || Hit.Time<0 || Hit.Time>1 || !FMath::IsFinite(Hit.Distance) || Hit.Distance<0 ||
        !FMath::IsFinite(Hit.PenetrationDepth) || Hit.PenetrationDepth<0 ||
        (Hit.bHasIncomingVelocity?!Hit.IncomingVelocity.IsFinite():
            (!Hit.IncomingVelocity.IsZero() || !Hit.PhysicalMaterialPath.IsEmpty())) ||
        (!Hit.PhysicalMaterialPath.IsEmpty() && !FSoftObjectPath(Hit.PhysicalMaterialPath).IsValid()) ||
        (!Hit.bLineOfSightEvaluated && Hit.bLineOfSightClear) ||
        (Hit.bHasSolidTraversal && (!Hit.SolidTraversal.Validate() ||
            Hit.SolidTraversal.ComponentPath!=Hit.ComponentPath || Hit.SolidTraversal.ComponentClassPath!=Hit.ComponentClassPath ||
            !Hit.SolidTraversal.ComponentTransform.Equals(Hit.ComponentTransform,0.0) ||
            Hit.SolidTraversal.Entry!=Hit.ImpactPoint || Hit.SolidTraversal.CenterEntry!=Hit.Location ||
            Hit.SolidTraversal.MaterialPath!=Hit.PhysicalMaterialPath || Hit.SolidTraversal.Direction!=Hit.IncomingVelocity.GetSafeNormal())))
        return ProjectileFailure(Error,TEXT("Pending projectile contact is not the retained finite actual native hit."));
    return true;
}
FHitResult RebuildHit(const FOGNativeProjectileHitWitness& Saved,AActor* Actor,UPrimitiveComponent* Component)
{
    FHitResult Hit(Actor,Component,Saved.Location,Saved.Normal);
    Hit.bBlockingHit=Saved.bBlockingHit; Hit.bStartPenetrating=Saved.bStartPenetrating;
    Hit.ImpactPoint=Saved.ImpactPoint; Hit.ImpactNormal=Saved.ImpactNormal;
    Hit.TraceStart=Saved.TraceStart; Hit.TraceEnd=Saved.TraceEnd;
    Hit.Time=Saved.Time; Hit.Distance=Saved.Distance; Hit.PenetrationDepth=Saved.PenetrationDepth;
    Hit.FaceIndex=Saved.FaceIndex; Hit.Item=Saved.Item; Hit.BoneName=Saved.BoneName; Hit.MyBoneName=Saved.MyBoneName;
    return Hit;
}
bool ReadConsumedSurfaceOrder(const FOGTurnBattle& Battle,int64& LastOrder,FString& Error)
{
    LastOrder=-1;
    for (const auto& Event:Battle.GetLog().GetEvents())
    {
        if (Event.Type!=EOGCombatLogEventType::ProjectileContact && Event.Type!=EOGCombatLogEventType::ProjectileRetired &&
            Event.Type!=EOGCombatLogEventType::FieldProjectileIntercepted) continue;
        TSharedPtr<FJsonObject> Data;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data)
            return ProjectileFailure(Error,TEXT("The retained native projectile journal is unreadable."));
        if (Event.Type==EOGCombatLogEventType::FieldProjectileIntercepted && Data->HasField(TEXT("observation_ordinal_exact")))
        {
            FString Saved; int64 Order=-1;
            if (!Data->TryGetStringField(TEXT("observation_ordinal_exact"),Saved) || !LexTryParseString(Order,*Saved) ||
                Saved!=LexToString(Order) || Order<0 || Order==MAX_int64)
                return ProjectileFailure(Error,TEXT("Saved field contact order is invalid."));
            LastOrder=FMath::Max(LastOrder,Order);
        }
        if (Data->HasField(TEXT("body_observation_ordinal_exact")))
        {
            FString Saved; int64 BodyOrder=-1;
            if (!Data->TryGetStringField(TEXT("body_observation_ordinal_exact"),Saved) ||
                !LexTryParseString(BodyOrder,*Saved) || Saved!=LexToString(BodyOrder) || BodyOrder<0 || BodyOrder==MAX_int64)
                return ProjectileFailure(Error,TEXT("Saved projectile body order is invalid."));
            LastOrder=FMath::Max(LastOrder,BodyOrder);
        }
        if (Data->HasField(TEXT("contact_observation_ordinal_exact")))
        {
            FString Saved; int64 Order=-1;
            if (!Data->TryGetStringField(TEXT("contact_observation_ordinal_exact"),Saved) ||
                !LexTryParseString(Order,*Saved) || Saved!=LexToString(Order) || Order<0 || Order==MAX_int64)
                return ProjectileFailure(Error,TEXT("Saved projectile contact order is invalid."));
            LastOrder=FMath::Max(LastOrder,Order);
        }
        if (!Data->HasField(TEXT("surface_observation_ordinal_exact"))) continue;
        FString Text; int64 Ordinal=-1;
        if (!Data->TryGetStringField(TEXT("surface_observation_ordinal_exact"),Text) ||
            !LexTryParseString(Ordinal,*Text) || Text!=LexToString(Ordinal) || Ordinal<0 || Ordinal==MAX_int64)
            return ProjectileFailure(Error,TEXT("The retained native surface order is invalid or exhausted."));
        LastOrder=FMath::Max(LastOrder,Ordinal);
    }
    return true;
}
}

void UOGNativeWorldProjectileSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{ Super::Initialize(Collection); }
void UOGNativeWorldProjectileSubsystem::Deinitialize()
{ ReleaseRuntime(); Super::Deinitialize(); }
TStatId UOGNativeWorldProjectileSubsystem::GetStatId() const
{ RETURN_QUICK_DECLARE_CYCLE_STAT(UOGNativeWorldProjectileSubsystem,STATGROUP_Tickables); }

bool UOGNativeWorldProjectileSubsystem::BindRuntime(UOGGameCoreSubsystem& Owner,const FOGTurnBattle& Battle,FString& Error)
{
    if (!IsInGameThread() || !GetWorld() || Owner.GetWorld()!=GetWorld() || !Owner.IsCoreReady() ||
        !Owner.GetWorldStore() || !Battle.GetState().BattleId.IsValid())
        return ProjectileFailure(Error,TEXT("Independent native deliveries require their actual canonical World."));
    if (Core.Get()!=&Owner || BoundStore!=Owner.GetWorldStore() ||
        (BattleId.IsValid() && BattleId!=Battle.GetState().BattleId))
    {
        int64 LastOrder=-1;
        if (!ReadConsumedSurfaceOrder(Battle,LastOrder,Error)) return false;
        ReleaseRuntime(); Core=&Owner; BoundStore=Owner.GetWorldStore();
        NextObservationOrdinal=LastOrder+1;
        Owner.OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseRuntime);
        Owner.OnNativeBattleStateCommitted.AddUObject(this,&ThisClass::HandleCommittedState);
    }
    BattleId=Battle.GetState().BattleId; return true;
}

bool UOGNativeWorldProjectileSubsystem::FSource::ValidateResidency(FString& Error) const
{
    if (!Lease || !Lease->ValidateResidency(Error)) return false;
    for (const auto& Additional:AdditionalLeases) if (!Additional || !Additional->ValidateResidency(Error)) return false;
    return true;
}
bool UOGNativeWorldProjectileSubsystem::FSource::ValidateAsset(const FSoftObjectPath& Path,FString& Error) const
{
    if (!ValidateResidency(Error)) return false;
    FString Failure;
    if (Lease->ValidateAsset(Path,Failure)) return true;
    for (const auto& Additional:AdditionalLeases) if (Additional->ValidateAsset(Path,Failure)) return true;
    Error=Failure; return false;
}

bool UOGNativeWorldProjectileSubsystem::AcquireSource(const FOGTurnBattle& Battle,
    const FOGEntityId& SourceUnit,const FOGWorldAbilitySpecification& Specification,int32 Step,TSharedPtr<FSource>& Out,FString& Error)
{
    Out.Reset(); const auto Id=Battle.FindWorldAbilityDefinitionId(Specification);
    if (!Id.IsValid() || !Specification.Steps.IsValidIndex(Step) || !Core.IsValid() || !BoundStore ||
        Core->GetWorldStore()!=BoundStore || BoundStore->IsWriteTransactionActive())
        return ProjectileFailure(Error,TEXT("The independent flight must prepare its exact installed source before a canonical write."));
    if (const auto Existing=Sources.FindRef(Id); Existing && SameSpec(Existing->Specification,Specification) &&
        (!Existing->EarnedSourceOwner.IsValid() || Existing->EarnedSourceOwner==SourceUnit) && Existing->ValidateResidency(Error)) Out=Existing;
    if (!Out)
    {
        auto* Library=UOGDefinitionLibrary::Get();
        if (!Library) return ProjectileFailure(Error,TEXT("The independent projectile source library is unavailable."));
        auto* Published=Library->Resolve(TEXT("world_ability"),Id);
        Out=MakeShared<FSource>(); Out->DefinitionId=Id; Out->Specification=Specification;
        if (Published)
        {
            const auto* Definition=Cast<UOGWorldAbilityDefinition>(Published);
            if (!Definition || !SameSpec(Definition->Specification,Specification))
                return ProjectileFailure(Error,TEXT("The original independent projectile source definition is not installed unchanged."));
            Out->Lease=Library->AcquireConsumer(TEXT("world_ability"),Id,Published,Core->GetOptionalPackageHost(),Error);
        }
        else
        {
            const auto* Unit=Battle.GetState().Units.FindByPredicate([&](const auto& Value){return Value.UnitEntityId==SourceUnit;});
            if (!Unit) return ProjectileFailure(Error,TEXT("The retained invented projectile has no original canonical owner."));
            TOptional<FOGSynthesizedSkillProjection> Original;
            const auto Read=[&](const FOGCombatUnitState& Snapshot)
            {
                FOGCharacterEffectiveKitProjection Kit;
                if (!FOGCharacterEffectiveKit::ReadRetained(*BoundStore,Snapshot,Core->GetCanonicalWorldTick(),
                    Core->GetOptionalPackageHost(),Kit,Error)) return false;
                for (const auto& Derived:Kit.Synthesized)
                {
                    if (Derived.IsPassive() || Derived.GetSkillId()!=Specification.SkillId) continue;
                    if (!Derived.bHasWorldAbility || !SameSpec(Derived.WorldAbility,Specification))
                        return ProjectileFailure(Error,TEXT("An invented projectile's retained receipt disagrees with its accepted physical envelope."));
                    if (Original.IsSet() && (Original->Grammar.System!=Derived.Grammar.System || Original->Grammar.Id!=Derived.Grammar.Id))
                        return ProjectileFailure(Error,TEXT("An invented projectile cannot choose between different retained grammar authorities."));
                    Original=Derived;
                }
                return true;
            };
            if (!Read(*Unit)) return false;
            TArray<FOGNativeKitAdmissionSnapshot> History; Battle.GetNativeKitAdmissionSnapshots(SourceUnit,History);
            for (const auto& Admission:History)
            {
                auto Historical=*Unit; Historical.SkillSet=Admission.Skills; Historical.EffectiveKitAuthorityJson=Admission.AuthorityJson;
                if (!Read(Historical)) return false;
            }
            if (!Original.IsSet()) return ProjectileFailure(Error,TEXT("The accepted invented projectile has no retained immutable recipe proof."));
            const auto& Grammar=Original->Grammar;
            auto* Definition=Library->Resolve(Grammar.System,Grammar.Id);
            if (!Definition) return ProjectileFailure(Error,TEXT("The original projectile synthesis grammar is not installed."));
            Out->Lease=Library->AcquireConsumer(Grammar.System,Grammar.Id,Definition,Core->GetOptionalPackageHost(),Error);
            if (!Out->Lease) return false;
            Out->EarnedSourceOwner=SourceUnit;
            TArray<FOGDefinitionReference> References=Original->Sources; References.Append(Original->Resources);
            TSet<FString> Retained{Grammar.System.ToString()+TEXT("|")+Grammar.Id.ToString()};
            for (const auto& Ref:References)
            {
                const FString Key=Ref.System.ToString()+TEXT("|")+Ref.Id.ToString(); if (Retained.Contains(Key)) continue;
                auto* SourceDefinition=Library->Resolve(Ref.System,Ref.Id);
                if (!SourceDefinition) return ProjectileFailure(Error,TEXT("An immutable projectile invention input is not installed."));
                auto Lease=Library->AcquireConsumer(Ref.System,Ref.Id,SourceDefinition,Core->GetOptionalPackageHost(),Error);
                if (!Lease) return false;
                Out->AdditionalLeases.Add(MoveTemp(Lease)); Retained.Add(Key);
            }
        }
        if (!Out->ValidateResidency(Error)) return false;
        Sources.Add(Id,Out);
    }
    for (const auto& Rule:Specification.Steps[Step].BodyPassRules)
    {
        const auto Path=Rule.PhysicalMaterial.ToSoftObjectPath();
        if (!Out->ValidateAsset(Path,Error)) return false;
        const auto* Material=Rule.PhysicalMaterial.LoadSynchronous();
        if (!Material || Material->GetPathName()!=Path.ToString() || !Out->ValidateAsset(Path,Error))
            return ProjectileFailure(Error,TEXT("Body passage requires its retained physical material."));
    }
    for (const auto& Response:Specification.Steps[Step].ProjectileSurfaceResponses)
    {
        const auto Path=Response.PhysicalMaterial.ToSoftObjectPath();
        if (!Out->ValidateAsset(Path,Error)) return false;
        const auto* Material=Response.PhysicalMaterial.LoadSynchronous();
        if (!Material || Material->GetPathName()!=Path.ToString() || !Out->ValidateAsset(Path,Error))
            return ProjectileFailure(Error,TEXT("The independent flight waits for its exact source-authored physical material."));
    }
    if (const auto* Mesh=Out->Meshes.Find(Step); Mesh && Mesh->IsValid()) return true;
    const auto& Native=Specification.Steps[Step]; const auto Path=Native.ProjectileMesh.ToSoftObjectPath();
    if (Native.Delivery!=EOGWorldAbilityDelivery::Projectile ||
        Native.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent ||
        !Out->ValidateAsset(Path,Error)) return false;
    auto* Mesh=Native.ProjectileMesh.LoadSynchronous();
    if (!Mesh || !Out->ValidateAsset(Path,Error))
        return ProjectileFailure(Error,TEXT("The independent flight waits for its original source mesh."));
    for (const auto& Slot:Mesh->GetStaticMaterials())
        if (Slot.MaterialInterface && !Out->ValidateAsset(FSoftObjectPath(Slot.MaterialInterface),Error)) return false;
    Out->Meshes.Add(Step,TStrongObjectPtr<UStaticMesh>(Mesh)); return true;
}

bool UOGNativeWorldProjectileSubsystem::SpawnProjection(FFlight& Flight,const FOGResolvedCombatAction& Accepted,
    const FOGIndependentProjectileCheckpoint* Saved,AActor* OriginalSource,FString& Error)
{
    if (!GetWorld() || !Flight.Source || !Flight.Source->ValidateResidency(Error) ||
        !Flight.Source->Specification.Steps.IsValidIndex(Flight.View.StepIndex)) return false;
    const auto* Mesh=Flight.Source->Meshes.Find(Flight.View.StepIndex);
    if (!Mesh || !Mesh->IsValid()) return ProjectileFailure(Error,TEXT("Independent native flight has no leased original mesh."));
    // Only the fixed native receiver is created. It is inert until the exact
    // canonical launch/recovery is published; no authored actor BeginPlay runs.
    const FTransform Transform=Saved?Saved->Transform:FTransform(Flight.View.LaunchDirection.Rotation(),Flight.View.LaunchOrigin);
    FActorSpawnParameters Parameters; Parameters.Owner=Flight.View.OwnershipTransfers.IsEmpty()?OriginalSource:nullptr;
    Parameters.OverrideLevel=GetWorld()->PersistentLevel;
    Parameters.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    Parameters.bDeferConstruction=true;
    auto* Actor=GetWorld()->SpawnActor<AOGNativeWorldProjectile>(AOGNativeWorldProjectile::StaticClass(),Transform,Parameters);
    if (!IsValid(Actor)) return ProjectileFailure(Error,TEXT("The actual native independent projectile could not be staged."));
    Flight.Actor=Actor;
    if (!Actor->InitializeIndependent(*this,Flight.View,Flight.Source->Specification.Steps[Flight.View.StepIndex],
        Accepted,Mesh->Get(),OriginalSource,Error) || (Saved && !Actor->RestoreIndependent(*Saved,Error)))
    { DestroyProjection(Flight); return false; }
    Actor->FinishSpawning(Transform); Actor->SetIndependentProjection(false,true);
    return true;
}

bool UOGNativeWorldProjectileSubsystem::Launch(UOGWorldAbilityExecutionComponent& Source,const FOGEntityId& Cast,
    int32 Step,const FVector& Origin,const FVector& Direction,FString& Error)
{
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Owner=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Owner?Owner->GetOwnedNativeEncounter():nullptr;
    FOGResolvedCombatAction Root; FOGWorldAbilitySpecification Specification; TSet<int32> Settled; int64 Started=0;
    if (!Battle || !Battle->ReadWorldCastRecovery(Cast,Root,Specification,Settled,Started) || !Specification.Steps.IsValidIndex(Step))
        return ProjectileFailure(Error,TEXT("Ordered physical launch requires its actual accepted source step."));
    const auto Encounter=Battle->GetState().BattleId;
    const int32 Count=Specification.Steps[Step].GetProjectileDeliveryCount();
    for (int32 Delivery=Battle->GetWorldProjectileLaunchCount(Cast,Step);Delivery<Count;++Delivery)
    {
        if (!LaunchDelivery(Source,Cast,Step,Delivery,Origin,Direction,Error)) return false;
        // Each delivery is separately committed and recoverable. A receipt
        // callback may retire the source or switch runtime before the next.
        Battle=Owner->GetOwnedNativeEncounter();
        if (!Battle || Battle->GetState().BattleId!=Encounter ||
            !Battle->ReadWorldCastRecovery(Cast,Root,Specification,Settled,Started))
            return ProjectileFailure(Error,TEXT("The source action ended before all authored deliveries could be launched."));
    }
    return true;
}

bool UOGNativeWorldProjectileSubsystem::LaunchDelivery(UOGWorldAbilityExecutionComponent& Source,const FOGEntityId& Cast,
    int32 Step,int32 Delivery,const FVector& Origin,const FVector& Direction,FString& Error)
{
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Owner=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Owner?Owner->GetOwnedLuminousTurnBattle():nullptr;
    if (!Owner || !Battle || !BindRuntime(*Owner,*Battle,Error) || bPreparingRecovery ||
        Owner->IsNativeEncounterAwaitingWorldRebind() || Owner->IsNativeCombatHandoffPending() ||
        Origin.ContainsNaN() || Direction.ContainsNaN() || !Direction.IsNormalized())
    { if (Error.IsEmpty()) Error=TEXT("Independent projectile launch waits for its exact active World source."); return false; }
    const auto Id=FOGTurnBattle::WorldProjectileId(Cast,Step,Delivery);
    FOGWorldProjectileView Existing;
    if (Battle->ReadWorldProjectile(Id,Existing))
    {
        const auto Flight=Flights.FindRef(Id);
        return Flight && Flight->Actor.IsValid() && Existing.CastId==Cast && Existing.StepIndex==Step && Existing.DeliveryIndex==Delivery;
    }
    if (Flights.Contains(Id)) return ProjectileFailure(Error,TEXT("The same independent source step already has pending native staging."));
    FOGResolvedCombatAction Root; FOGWorldAbilitySpecification Specification; TSet<int32> Settled; int64 Started=0;
    if (!Battle->ReadWorldCastRecovery(Cast,Root,Specification,Settled,Started) || Settled.Contains(Step) ||
        !Specification.Steps.IsValidIndex(Step) ||
        Specification.Steps[Step].ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent ||
        Delivery!=Battle->GetWorldProjectileLaunchCount(Cast,Step) ||
        !Specification.Steps[Step].IsProjectileDeliveryIndex(Delivery) ||
        !Source.OwnsAcceptedImpact(BattleId,Root,Step))
        return ProjectileFailure(Error,TEXT("Only the actual accepted unspent source step may stage this flight."));
    auto Flight=MakeShared<FFlight>(); Flight->Issuer=&Source; Flight->bStagedLaunch=true;
    Flight->View.ProjectileId=Id; Flight->View.CastId=Cast; Flight->View.SourceUnitId=Root.SourceUnitId;
    Flight->View.SkillId=Root.SkillId; Flight->View.StepIndex=Step; Flight->View.DeliveryIndex=Delivery;
    Flight->StagedBaseOrigin=Origin; Flight->StagedBaseDirection=Direction;
    if (!Specification.Steps[Step].ResolveProjectileLaunch(Delivery,Origin,Direction,
        Flight->View.LaunchOrigin,Flight->View.LaunchDirection,Error)) return false;
    if (!AcquireSource(*Battle,Root.SourceUnitId,Specification,Step,Flight->Source,Error)) return false;
    Flights.Add(Id,Flight);
    if (!SpawnProjection(*Flight,Root,nullptr,Source.GetOwner(),Error)) { Flights.Remove(Id); return false; }
    const bool Accepted=Owner->LaunchNativeWorldProjectile(*this,*Flight->Actor.Get(),Error);
    if (!Accepted)
    {
        // Another committed observation can have ended the source, but this
        // unaccepted actor never publishes a collision or synthetic miss.
        if (Flights.FindRef(Id)==Flight)
        { Flights.Remove(Id); DestroyProjection(*Flight); }
        return false;
    }
    Flight->bStagedLaunch=false;
    const auto* Current=Owner->GetOwnedLuminousTurnBattle();
    if (Current && Current->GetState().BattleId==BattleId && Current->ReadWorldProjectile(Id,Existing)) Flight->View=Existing;
    // OnNativeBattleStateCommitted may already have published it. If handoff
    // is pending, the inert issued actor remains available to its checkpoint.
    if (Current && !Owner->IsNativeCombatHandoffPending()) ReconcilePublished(*Current);
    return true;
}

bool UOGNativeWorldProjectileSubsystem::ReadLaunchWitness(const AOGNativeWorldProjectile& Actor,const FOGTurnBattle& Battle,
    FOGResolvedCombatAction& Root,int32& Step,int32& Delivery,FVector& Origin,FVector& Direction,FString& Error) const
{
    const auto Flight=Flights.FindRef(Actor.IndependentProjectileId);
    FOGWorldAbilitySpecification Specification; TSet<int32> Completed; int64 Started=0;
    if (!Flight || Flight->Actor.Get()!=&Actor || !Flight->bStagedLaunch || Flight->bPublished ||
        !Flight->Issuer.IsValid() || Actor.IndependentRuntime.Get()!=this || Actor.GetWorld()!=GetWorld() ||
        Battle.GetState().BattleId!=BattleId || !Core.IsValid() || Core->GetWorldStore()!=BoundStore ||
        !Flight->Source || !Flight->Source->ValidateResidency(Error) ||
        !Battle.ReadWorldCastRecovery(Flight->View.CastId,Root,Specification,Completed,Started) ||
        !SameSpec(Flight->Source->Specification,Specification) || Completed.Contains(Flight->View.StepIndex) ||
        !Flight->Issuer->OwnsAcceptedImpact(BattleId,Root,Flight->View.StepIndex))
    { if (Error.IsEmpty()) Error=TEXT("The projectile launch is not owned by its exact staged native source."); return false; }
    FVector ActualOrigin;
    if (!Flight->Issuer->ResolveProjectileLaunchOrigin(Specification.Steps[Flight->View.StepIndex],ActualOrigin,Error)) return false;
    FVector ExpectedOrigin,ExpectedDirection;
    if (!Specification.Steps[Flight->View.StepIndex].ResolveProjectileLaunch(Flight->View.DeliveryIndex,
        ActualOrigin,Flight->StagedBaseDirection,ExpectedOrigin,ExpectedDirection,Error)) return false;
    if (!ActualOrigin.Equals(Flight->StagedBaseOrigin) || !ExpectedOrigin.Equals(Flight->View.LaunchOrigin) ||
        !ExpectedDirection.Equals(Flight->View.LaunchDirection) || !Actor.GetActorLocation().Equals(Flight->View.LaunchOrigin) ||
        !Flight->View.LaunchDirection.IsNormalized())
        return ProjectileFailure(Error,TEXT("The actual projectile source moved before its staged launch was accepted."));
    Step=Flight->View.StepIndex; Delivery=Flight->View.DeliveryIndex; Origin=Flight->View.LaunchOrigin; Direction=Flight->View.LaunchDirection; return true;
}

bool UOGNativeWorldProjectileSubsystem::ValidateCheckpoint(const FOGTurnBattle& Battle,
    const FOGIndependentProjectileCheckpoint& Saved,FString& Error)
{
    FOGWorldProjectileView View; FOGResolvedCombatAction Root; FOGWorldAbilitySpecification Specification;
    if (!Battle.ReadWorldProjectile(Saved.Projectile.ProjectileId,View) || !SameView(View,Saved.Projectile) ||
        !Battle.ReadWorldProjectileRecovery(View.ProjectileId,Root,Specification,Error) ||
        !Specification.Steps.IsValidIndex(View.StepIndex) || !FiniteTransform(Saved.Transform) || Saved.Velocity.ContainsNaN())
    { if (Error.IsEmpty()) Error=TEXT("Saved flight does not own its exact accepted projectile and finite actual geometry."); return false; }
    const auto& Step=Specification.Steps[View.StepIndex];
    if (!View.ValidateSurfaceState(Step,Battle.GetLog().GetNextSequence(),Error)) return false;
    const auto& Trajectory=Step.ProjectileTrajectory;
    const FOGEntityId Target=Trajectory.Guidance==EOGWorldProjectileGuidance::TrackAcceptedTarget &&
        Root.TargetUnitIds.IsValidIndex(Trajectory.AcceptedTargetIndex)?Root.TargetUnitIds[Trajectory.AcceptedTargetIndex]:FOGEntityId();
    if (Step.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent ||
        !Saved.bHasCollisionWitness || Saved.CollisionProfile!=Step.ProjectileCollisionProfile ||
        Saved.CollisionRadius!=Step.RadiusCentimeters || !Saved.Transform.GetScale3D().Equals(FVector::OneVector) ||
        Saved.CollisionShape!=Trajectory.Shape || Saved.CollisionBoxHalfExtents!=Trajectory.BoxHalfExtents ||
        Saved.CollisionCapsuleHalfHeight!=Trajectory.CapsuleHalfHeight || Saved.GuidanceTargetId!=Target ||
        (Trajectory.Guidance==EOGWorldProjectileGuidance::TrackAcceptedTarget && !Target.IsValid()) ||
        (Saved.bGuidanceHolding && Trajectory.OnTargetUnavailable!=EOGWorldProjectileTargetLoss::HoldPosition) ||
        (View.bGuidanceSuppressed && Saved.bGuidanceHolding) ||
        Saved.CollisionObjectType>=ECC_OverlapAll_Deprecated ||
        Saved.CollisionResponses.Num()!=static_cast<int32>(ECC_OverlapAll_Deprecated) ||
        (Saved.CollisionEnabled!=static_cast<uint8>(ECollisionEnabled::QueryOnly) &&
         Saved.CollisionEnabled!=static_cast<uint8>(ECollisionEnabled::QueryAndPhysics)) ||
        Saved.Velocity.SizeSquared()>FMath::Square(Step.ProjectileSpeed*1.01f) ||
        (!Saved.PendingRetirement.IsNone() && Saved.PendingRetirement!=TEXT("physical_range_exhausted")))
        return ProjectileFailure(Error,TEXT("Saved flight motion or physical retirement is outside the original authored source."));
    for (const auto Response:Saved.CollisionResponses)
        if (Response!=ECR_Ignore && Response!=ECR_Overlap && Response!=ECR_Block)
            return ProjectileFailure(Error,TEXT("The saved flight has no exact authored native collision response."));
    const bool Pending=Saved.bHasPendingHit || !Saved.PendingRetirement.IsNone();
    if ((Pending && (Saved.ObservedWorldMilliseconds!=Battle.GetState().WorldElapsedMilliseconds || Saved.ObservationOrdinal<0)) ||
        (!Pending && (Saved.ObservedWorldMilliseconds!=-1 || Saved.ObservationOrdinal!=-1)))
        return ProjectileFailure(Error,TEXT("Pending projectile observation lost its original canonical frontier or event order."));
    const double Distance=FVector::DistSquared(View.LaunchOrigin,Saved.Transform.GetLocation());
    const double BoundaryDistance=Saved.bHasPendingHit?FVector::DistSquared(View.LaunchOrigin,Saved.PendingHit.ImpactPoint):Distance;
    if (!FMath::IsFinite(Distance) || !FMath::IsFinite(BoundaryDistance) ||
        (Saved.PendingRetirement.IsNone() && BoundaryDistance>FMath::Square(Step.RangeCentimeters)))
        return ProjectileFailure(Error,TEXT("Saved independent flight is outside its original launch range without an actual retirement witness."));
    TSet<int64> TransitOrders;
    for (const int64 Ordinal:Saved.ActiveSolidTransits)
    {
        const auto* Pass=View.BodyPasses.FindByPredicate([&](const auto& Item){return Item.Observation==Ordinal;});
        if (TransitOrders.Contains(Ordinal) || !Pass || !Pass->bHasSolidTraversal ||
            !Pass->SolidTraversal.ContainsCenter(Saved.Transform.GetLocation()) ||
            Pass->SolidTraversal.ProjectileRadius!=Step.RadiusCentimeters ||
            Trajectory.Shape!=EOGWorldProjectileShape::Sphere)
            return ProjectileFailure(Error,TEXT("Saved solid transit does not own its exact accepted passage and physical interval."));
        TransitOrders.Add(Ordinal);
    }
    if (Saved.bHasPendingHit)
    {
        if (!ValidateHit(Saved.PendingHit,Error) ||
            Saved.PendingHit.ObservedWorldMilliseconds!=Saved.ObservedWorldMilliseconds ||
            Saved.PendingHit.ObservationOrdinal!=Saved.ObservationOrdinal ||
            (Saved.PendingHit.UnitId.IsValid() && !Battle.GetState().Units.ContainsByPredicate([&](const auto& Unit)
                { return Unit.UnitEntityId==Saved.PendingHit.UnitId; })))
        { if (Error.IsEmpty()) Error=TEXT("The saved pending impact has no complete original native witness."); return false; }
    }
    if (!Saved.PendingRetirement.IsNone())
    {
        const bool Outside=Distance>FMath::Square(Step.RangeCentimeters) ||
            (Saved.bHasPendingHit && FVector::DistSquared(View.LaunchOrigin,Saved.PendingHit.ImpactPoint)>FMath::Square(Step.RangeCentimeters));
        if (!Outside) return ProjectileFailure(Error,TEXT("A projectile range retirement must retain its actual out-of-range geometry."));
    }
    return true;
}

bool UOGNativeWorldProjectileSubsystem::CaptureFlight(const FFlight& Flight,const FOGWorldProjectileView& View,
    FOGIndependentProjectileCheckpoint& Out,FString& Error) const
{
    if (!Flight.Source || !Flight.Source->ValidateResidency(Error)) return false;
    Out=FOGIndependentProjectileCheckpoint();
    if (const auto* Actor=Flight.Actor.Get(); Actor && !Actor->IsActorBeingDestroyed())
    { if (!Actor->CaptureIndependent(Out,Error)) return false; }
    else if (Flight.SavedGeometry.IsSet()) Out=Flight.SavedGeometry.GetValue();
    else return ProjectileFailure(Error,TEXT("An existing independent flight has no retained actual physical geometry; it cannot restart at launch."));
    Out.Projectile=View; Out.bHasPendingHit=Flight.bHasPendingHit; Out.PendingHit=Flight.HitWitness;
    Out.PendingRetirement=Flight.PendingRetirement;
    Out.ObservedWorldMilliseconds=Flight.ObservedWorldMilliseconds; Out.ObservationOrdinal=Flight.ObservationOrdinal;
    if (View.BodyPasses.Num()!=Flight.View.BodyPasses.Num())
    {
        const auto& Hit=Flight.HitWitness;
        if (Flight.bStagedLaunch || !Flight.bHasPendingHit || !Flight.PendingRetirement.IsNone() ||
            View.BodyPasses.Num()!=Flight.View.BodyPasses.Num()+1 || !Hit.bBlockingHit || Hit.bStartPenetrating ||
            !Hit.bHasIncomingVelocity || !Hit.bHasSolidTraversal || !Hit.bFieldIdentityResolved || Hit.FieldInstanceId.IsValid() ||
            !Flight.Source->Specification.Steps.IsValidIndex(View.StepIndex))
            return ProjectileFailure(Error,TEXT("Body passage requires an issued, unconsumed native hit."));
        const auto& Step=Flight.Source->Specification.Steps[View.StepIndex];
        const auto& Pass=View.BodyPasses.Last();
        auto Prior=View; Prior.BodyPasses.Pop();
        int32 Paid=0;
        if (!SameView(Prior,Flight.View) || Pass.UnitId!=Hit.UnitId || Pass.Observation!=Flight.ObservationOrdinal ||
            !Pass.bHasSolidTraversal ||
            !FOGWorldSolidTraversal::StaticStruct()->CompareScriptStruct(&Pass.SolidTraversal,&Hit.SolidTraversal,0) ||
            !Pass.SolidTraversal.ContainsCenter(Out.Transform.GetLocation()) ||
            !OGWorldSolidTraversal::Resolve(GetWorld(),Pass.SolidTraversal) ||
            OGWorldSolidTraversal::Resolve(GetWorld(),Pass.SolidTraversal)->GetPathName()!=Hit.ComponentPath ||
            !Step.BodyPassRules.IsValidIndex(Pass.RuleIndex) || View.RemainingBodyCapacity(Step)<0 ||
            !Step.BodyPassRules[Pass.RuleIndex].Accepts(Hit.PhysicalMaterialPath,Hit.IncomingVelocity,Hit.ImpactNormal) ||
            !Step.BodyPassRules[Pass.RuleIndex].TraversalCost(Pass.SolidTraversal,Paid) || Paid!=Pass.PaidCapacity)
            return ProjectileFailure(Error,TEXT("Body passage differs from its original material, recipient or history."));
        Out.Velocity=Hit.IncomingVelocity*Step.BodyPassRules[Pass.RuleIndex].SpeedRetention;
        Out.ActiveSolidTransits.Add(Pass.Observation);
        Out.bHasPendingHit=false; Out.PendingHit=FOGNativeProjectileHitWitness();
        Out.ObservedWorldMilliseconds=-1; Out.ObservationOrdinal=-1;
    }
    else if (View.SurfaceDeflections!=Flight.View.SurfaceDeflections)
    {
        if (Flight.bStagedLaunch || !View.HasSameLaunch(Flight.View) || !Flight.bHasPendingHit ||
            !Flight.PendingRetirement.IsNone() || Flight.View.SurfaceDeflections==MAX_int32 ||
            View.SurfaceDeflections!=Flight.View.SurfaceDeflections+1 ||
            View.LastSurfaceObservationOrdinal!=Flight.ObservationOrdinal || Flight.HitWitness.bStartPenetrating ||
            !Flight.HitWitness.bHasIncomingVelocity ||
            View.LastSurfaceIncomingVelocity!=Flight.HitWitness.IncomingVelocity ||
            View.LastSurfaceNormal!=Flight.HitWitness.ImpactNormal ||
            !Flight.Source->Specification.Steps.IsValidIndex(View.StepIndex))
            return ProjectileFailure(Error,TEXT("Surface-response checkpoint has no matching issued real contact."));
        const auto& Step=Flight.Source->Specification.Steps[View.StepIndex];
        if (!Step.ProjectileSurfaceResponses.IsValidIndex(View.LastSurfaceResponseIndex))
            return ProjectileFailure(Error,TEXT("Surface-response checkpoint lost its accepted material definition."));
        const auto& Response=Step.ProjectileSurfaceResponses[View.LastSurfaceResponseIndex]; FVector Reflected;
        if (Response.PhysicalMaterial.ToSoftObjectPath().ToString()!=Flight.HitWitness.PhysicalMaterialPath ||
            (Response.bEnvironmentOnly && (Flight.HitWitness.UnitId.IsValid() || Flight.HitWitness.bHasCharacterBody)) ||
            !Response.Reflect(Flight.HitWitness.IncomingVelocity,Flight.HitWitness.ImpactNormal,Reflected,Error) ||
            Reflected!=View.LastSurfaceVelocity ||
            View.bGuidanceSuppressed!=(Flight.View.bGuidanceSuppressed || Response.bSuppressFurtherGuidance))
            return ProjectileFailure(Error,TEXT("Surface-response checkpoint contradicts its native material and source rule."));
        auto Prior=View;
        if (Prior.OwnershipTransfers.Num()==Flight.View.OwnershipTransfers.Num()+1)
        {
            const auto Transfer=Prior.OwnershipTransfers.Pop();
            if (!Response.bAllowOwnershipTransfer || Transfer.FieldInstance!=Flight.HitWitness.FieldInstanceId ||
                Transfer.PriorOwner!=Flight.View.GetControllingOwner() || Transfer.Observation!=Flight.ObservationOrdinal ||
                Transfer.Sequence!=View.LastSurfaceDeflectionSequence)
                return ProjectileFailure(Error,TEXT("Transferred control lacks the exact issued field collision."));
        }
        auto OldHistory=Prior; OldHistory.OwnershipTransfers=Flight.View.OwnershipTransfers;
        if (!SameView(Prior,OldHistory))
            return ProjectileFailure(Error,TEXT("Surface response rewrites earlier ownership history."));
        // Stage only values in the canonical candidate checkpoint. The actual
        // actor stays frozen at its real collision until commit publication.
        if (!Out.ActiveSolidTransits.IsEmpty())
            return ProjectileFailure(Error,TEXT("A redirected in-material path requires a new exact traversal witness; the original straight interval cannot be reused."));
        Out.Velocity=Reflected;
        if (View.bGuidanceSuppressed) Out.bGuidanceHolding=false;
        Out.bHasPendingHit=false; Out.PendingHit=FOGNativeProjectileHitWitness();
        Out.PendingRetirement=NAME_None; Out.ObservedWorldMilliseconds=-1; Out.ObservationOrdinal=-1;
    }
    else if (!Flight.bStagedLaunch && !SameView(View,Flight.View))
        return ProjectileFailure(Error,TEXT("A retained flight cannot change its issued source or consumed surface history."));
    return true;
}
bool UOGNativeWorldProjectileSubsystem::CaptureCheckpoint(const FOGTurnBattle& Candidate,
    TArray<FOGIndependentProjectileCheckpoint>& Out,FString& Error) const
{
    Out.Reset(); TArray<FOGWorldProjectileView> Accepted; Candidate.GetWorldProjectiles(Accepted);
    if (Accepted.IsEmpty()) return true;
    if (Candidate.GetState().BattleId!=BattleId || !Core.IsValid() || Core->GetWorldStore()!=BoundStore)
        return ProjectileFailure(Error,TEXT("Independent projectile checkpoint requires its original native World custody."));
    for (const auto& View:Accepted)
    {
        const auto Flight=Flights.FindRef(View.ProjectileId); FOGIndependentProjectileCheckpoint Saved;
        if (!Flight || !CaptureFlight(*Flight,View,Saved,Error) || !ValidateCheckpoint(Candidate,Saved,Error))
        { if (Error.IsEmpty()) Error=TEXT("Accepted independent projectile has no exact staged or live native checkpoint."); return false; }
        Out.Add(MoveTemp(Saved));
    }
    return true;
}

bool UOGNativeWorldProjectileSubsystem::PrepareRecovery(UOGGameCoreSubsystem& Owner,const FOGTurnBattle& Battle,
    const TArray<FOGIndependentProjectileCheckpoint>& Saved,FString& Error)
{
    if (!BindRuntime(Owner,Battle,Error) || !BoundStore || BoundStore->IsWriteTransactionActive()) return false;
    if (!Owner.IsNativeEncounterAwaitingWorldRebind())
        return ProjectileFailure(Error,TEXT("Independent projectile recovery cannot rewind a normally running native flight."));
    TArray<FOGWorldProjectileView> Accepted; Battle.GetWorldProjectiles(Accepted);
    if (Accepted.Num()!=Saved.Num()) return ProjectileFailure(Error,TEXT("Independent recovery must provide every accepted flight exactly once."));
    int64 LastConsumedSurfaceOrder=-1;
    if (!ReadConsumedSurfaceOrder(Battle,LastConsumedSurfaceOrder,Error)) return false;
    TSet<FOGEntityId> Seen; TSet<int64> Orders; TSet<int64> ActiveSurfaceOrders;
    for (const auto& Entry:Saved)
    {
        if (Seen.Contains(Entry.Projectile.ProjectileId) || !ValidateCheckpoint(Battle,Entry,Error) ||
            (Entry.ObservationOrdinal>=0 && Orders.Contains(Entry.ObservationOrdinal)))
        { if (Error.IsEmpty()) Error=TEXT("Independent recovery contains duplicated flight/contact evidence."); return false; }
        Seen.Add(Entry.Projectile.ProjectileId);
        for (const auto& Pass:Entry.Projectile.BodyPasses)
        {
            if (ActiveSurfaceOrders.Contains(Pass.Observation))
                return ProjectileFailure(Error,TEXT("Recovered body passage reuses a consumed observation."));
            ActiveSurfaceOrders.Add(Pass.Observation);
            LastConsumedSurfaceOrder=FMath::Max(LastConsumedSurfaceOrder,Pass.Observation);
        }
        const int64 LastSurfaceOrder=Entry.Projectile.LastSurfaceObservationOrdinal;
        if (LastSurfaceOrder>=0)
        {
            if (ActiveSurfaceOrders.Contains(LastSurfaceOrder))
                return ProjectileFailure(Error,TEXT("Recovered flights share an already settled native surface observation."));
            ActiveSurfaceOrders.Add(LastSurfaceOrder);
            LastConsumedSurfaceOrder=FMath::Max(LastConsumedSurfaceOrder,LastSurfaceOrder);
        }
        if (Entry.ObservationOrdinal>=0)
        {
            if (Entry.ObservationOrdinal==MAX_int64) return ProjectileFailure(Error,TEXT("The retained native contact order is exhausted."));
            Orders.Add(Entry.ObservationOrdinal);
        }
    }
    int64 RecoveredNextOrder=LastConsumedSurfaceOrder+1;
    for (const int64 Ordinal:Orders)
    {
        if (Ordinal<=LastConsumedSurfaceOrder)
            return ProjectileFailure(Error,TEXT("Recovered pending contact precedes an already settled native surface observation."));
        RecoveredNextOrder=FMath::Max(RecoveredNextOrder,Ordinal+1);
    }
    NextObservationOrdinal=FMath::Max(NextObservationOrdinal,RecoveredNextOrder);
    bPreparingRecovery=true;
    for (const auto& Entry:Saved)
    {
        if (const auto Existing=Flights.FindRef(Entry.Projectile.ProjectileId); Existing)
        {
            if (!SameView(Existing->View,Entry.Projectile))
                return ProjectileFailure(Error,TEXT("Recovered projectile conflicts with a different already issued flight."));
            if (Existing->Actor.IsValid())
            {
                if (!Existing->Actor->RestoreIndependent(Entry,Error)) return false;
                Existing->SavedGeometry=Entry; Existing->bPreparedRecovery=true; Existing->bPublished=false; Existing->bStagedLaunch=false;
                Existing->bHasPendingHit=Entry.bHasPendingHit; Existing->HitWitness=Entry.PendingHit;
                Existing->PendingRetirement=Entry.PendingRetirement; Existing->ObservedWorldMilliseconds=Entry.ObservedWorldMilliseconds;
                Existing->ObservationOrdinal=Entry.ObservationOrdinal;
                Existing->bPendingWitnessCheckpointed=Entry.bHasPendingHit || !Entry.PendingRetirement.IsNone();
                if (Existing->bHasPendingHit && !ResolveSavedHit(*Existing,Error)) return false;
                continue;
            }
        }
        FOGResolvedCombatAction Root; FOGWorldAbilitySpecification Specification;
        if (!Battle.ReadWorldProjectileRecovery(Entry.Projectile.ProjectileId,Root,Specification,Error)) return false;
        auto Flight=MakeShared<FFlight>(); Flight->View=Entry.Projectile; Flight->bPreparedRecovery=true;
        Flight->SavedGeometry=Entry; Flight->bHasPendingHit=Entry.bHasPendingHit; Flight->HitWitness=Entry.PendingHit;
        Flight->PendingRetirement=Entry.PendingRetirement; Flight->ObservedWorldMilliseconds=Entry.ObservedWorldMilliseconds;
        Flight->ObservationOrdinal=Entry.ObservationOrdinal;
        Flight->bPendingWitnessCheckpointed=Entry.bHasPendingHit || !Entry.PendingRetirement.IsNone();
        if (!AcquireSource(Battle,Entry.Projectile.SourceUnitId,Specification,Entry.Projectile.StepIndex,Flight->Source,Error)) return false;
        Flights.Add(Entry.Projectile.ProjectileId,Flight);
        auto* OriginalSource=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Entry.Projectile.SourceUnitId);
        if (!SpawnProjection(*Flight,Root,&Entry,OriginalSource,Error)) return false;
        if (Flight->bHasPendingHit && !ResolveSavedHit(*Flight,Error)) return false;
    }
    return true;
}
bool UOGNativeWorldProjectileSubsystem::CommitRecovery(FString& Error)
{
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || Battle->GetState().BattleId!=BattleId || Core->IsNativeCombatHandoffPending() ||
        Core->IsNativeEncounterAwaitingWorldRebind())
        return ProjectileFailure(Error,TEXT("Independent flight recovery waits for the committed original encounter handoff."));
    bPreparingRecovery=false; ReconcilePublished(*Battle); return true;
}

bool UOGNativeWorldProjectileSubsystem::ResolveSavedHit(FFlight& Flight,FString& Error)
{
    if (!Flight.bHasPendingHit) return true;
    if (!ValidateHit(Flight.HitWitness,Error)) return false;
    AActor* Actor=nullptr;
    if (Flight.HitWitness.bHasActor && Flight.HitWitness.UnitId.IsValid())
        Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Flight.HitWitness.UnitId);
    else if (Flight.HitWitness.bHasActor && Flight.HitWitness.FieldInstanceId.IsValid())
    {
        for (TActorIterator<AActor> It(GetWorld());It;++It)
            if (auto* Presentation=It->FindComponentByClass<UOGNativeBattlefieldPresentationComponent>();
                Presentation && Presentation->AcceptedField.InstanceId==Flight.HitWitness.FieldInstanceId)
            {
                if (Actor) return ProjectileFailure(Error,TEXT("The pending hit's retained field has ambiguous native bodies."));
                Actor=*It;
            }
    }
    else if (Flight.HitWitness.bHasActor) Actor=FindObject<AActor>(nullptr,*Flight.HitWitness.ActorPath);
    UPrimitiveComponent* Component=nullptr;
    if (Actor && Actor->GetWorld()==GetWorld() && !Actor->IsActorBeingDestroyed() &&
        Actor->GetClass()->GetPathName()==Flight.HitWitness.ActorClassPath)
    {
        TArray<UPrimitiveComponent*> Parts; Actor->GetComponents<UPrimitiveComponent>(Parts);
        for (auto* Part:Parts) if (Part && Part->IsRegistered() && Part->GetFName()==Flight.HitWitness.ComponentName &&
            Part->GetClass()->GetPathName()==Flight.HitWitness.ComponentClassPath)
        {
            if (Component) return ProjectileFailure(Error,TEXT("The saved real hit component is ambiguous on its original body."));
            Component=Part;
        }
    }
    else if (!Flight.HitWitness.bHasActor)
    {
        auto* Original=FindObject<UPrimitiveComponent>(nullptr,*Flight.HitWitness.ComponentPath);
        if (Original && Original->GetWorld()==GetWorld() && Original->IsRegistered() &&
            Original->GetFName()==Flight.HitWitness.ComponentName &&
            Original->GetClass()->GetPathName()==Flight.HitWitness.ComponentClassPath) Component=Original;
    }
    // A saved real collision can outlive streaming of its original body.
    // Its retained identity/geometry is evidence; no new actor/contact is
    // created, and a different representation is never substituted for it.
    if (!Component) Actor=nullptr;
    Flight.PendingHit=RebuildHit(Flight.HitWitness,Actor,Component); return true;
}

bool UOGNativeWorldProjectileSubsystem::CompletePhysicalWitness(FFlight& Flight,FString& Error)
{
    if (!Flight.bHasPendingHit || !Flight.Actor.IsValid()) return false;
    if (!Flight.HitWitness.bFieldIdentityResolved)
    {
        auto* Actor=Flight.PendingHit.GetActor(); auto* Component=Flight.PendingHit.GetComponent();
        if (!Component || (Flight.HitWitness.bHasActor &&
            (!Actor || !Actor->GetActorTransform().Equals(Flight.HitWitness.BodyTransform))) ||
            !Component->GetComponentTransform().Equals(Flight.HitWitness.ComponentTransform))
            return ProjectileFailure(Error,TEXT("Unsettled field interception waits for its exact original physical hit component and geometry."));
        auto* Fields=GetWorld()->GetSubsystem<UOGNativeBattlefieldSubsystem>(); FOGEntityId Field;
        const bool Resolved=Fields && Fields->TryResolveProjectileInterception(*Flight.Actor.Get(),Flight.PendingHit,Field,Error);
        if (Field.IsValid() && Flight.HitWitness.FieldInstanceId!=Field)
        { Flight.HitWitness.FieldInstanceId=Field; Flight.bPendingWitnessCheckpointed=false; }
        if (!Resolved) return false;
        Flight.HitWitness.FieldInstanceId=Field; Flight.HitWitness.bFieldIdentityResolved=true;
        Flight.bPendingWitnessCheckpointed=false;
    }
    return true;
}
bool UOGNativeWorldProjectileSubsystem::CompletePendingPhysicalWitness(const AOGNativeWorldProjectile& Actor,
    const FOGTurnBattle& Battle,FString& Error)
{
    const auto Flight=Flights.FindRef(Actor.IndependentProjectileId); FOGWorldProjectileView View;
    if (!Flight || Flight->Actor.Get()!=&Actor || !Flight->bHasPendingHit || !Flight->bPublished ||
        Actor.IndependentRuntime.Get()!=this || Battle.GetState().BattleId!=BattleId ||
        !Battle.ReadWorldProjectile(Flight->View.ProjectileId,View) || !SameView(View,Flight->View) ||
        Battle.GetState().WorldElapsedMilliseconds!=Flight->ObservedWorldMilliseconds)
        return ProjectileFailure(Error,TEXT("Field witness completion requires the exact pending issued projectile contact."));
    return CompletePhysicalWitness(*Flight,Error);
}

void UOGNativeWorldProjectileSubsystem::HandlePhysicalHit(AOGNativeWorldProjectile& Actor,const FHitResult& Hit)
{
    const auto Flight=Flights.FindRef(Actor.IndependentProjectileId);
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    FOGWorldProjectileView Accepted;
    if (!Flight || Flight->Actor.Get()!=&Actor || !Flight->bPublished || Flight->bHasPendingHit || Flight->bHandlingContact ||
        !Flight->PendingRetirement.IsNone() || !Battle || Battle->GetState().BattleId!=BattleId ||
        !Battle->ReadWorldProjectile(Flight->View.ProjectileId,Accepted) || !SameView(Accepted,Flight->View) ||
        !Hit.bBlockingHit || !IsValid(Hit.GetComponent()) || Hit.GetComponent()->GetWorld()!=GetWorld() ||
        (Hit.GetActor() && (!IsValid(Hit.GetActor()) || Hit.GetComponent()->GetOwner()!=Hit.GetActor() ||
            Hit.GetActor()->GetWorld()!=GetWorld()))) return;
    TGuardValue<bool> Handling(Flight->bHandlingContact,true);
    const int64 ObservedAt=Battle->GetState().WorldElapsedMilliseconds;
    FOGIndependentProjectileCheckpoint Physical; FString Error;
    if (!Actor.CaptureIndependent(Physical,Error))
    { Status=Error; Actor.SetIndependentProjection(Flight->bPublished,true); return; }
    if (NextObservationOrdinal==MAX_int64)
    { Status=TEXT("Native projectile observation order is exhausted."); Actor.SetIndependentProjection(Flight->bPublished,true); return; }
    Flight->bHasPendingHit=true; Flight->PendingHit=Hit;
    Flight->ObservedWorldMilliseconds=ObservedAt;
    Flight->ObservationOrdinal=NextObservationOrdinal++;
    auto& Witness=Flight->HitWitness;
    Witness=FOGNativeProjectileHitWitness();
    Witness.bHasIncomingVelocity=true; Witness.IncomingVelocity=Physical.Velocity;
    if (const auto* Material=Hit.PhysMaterial.Get()) Witness.PhysicalMaterialPath=Material->GetPathName();
    Witness.bHasActor=IsValid(Hit.GetActor());
    Witness.bHasCharacterBody=Witness.bHasActor && (Hit.GetActor()->IsA<APawn>() ||
        Hit.GetActor()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>() ||
        Hit.GetActor()->FindComponentByClass<UOGWorldAbilityExecutionComponent>());
    if (Witness.bHasActor)
    { Witness.ActorPath=Hit.GetActor()->GetPathName(); Witness.ActorClassPath=Hit.GetActor()->GetClass()->GetPathName(); }
    Witness.ComponentName=Hit.GetComponent()->GetFName();
    Witness.ComponentPath=Hit.GetComponent()->GetPathName(); Witness.ComponentClassPath=Hit.GetComponent()->GetClass()->GetPathName();
    if (const auto* Binding=Hit.GetActor()?Hit.GetActor()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
        Binding && Binding->IsCurrentPhysicalBodyFor(BattleId,Binding->GetBoundUnitId())) Witness.UnitId=Binding->GetBoundUnitId();
    Witness.ObservedWorldMilliseconds=Flight->ObservedWorldMilliseconds; Witness.ObservationOrdinal=Flight->ObservationOrdinal;
    Witness.bBlockingHit=Hit.bBlockingHit; Witness.bStartPenetrating=Hit.bStartPenetrating;
    Witness.Location=Hit.Location; Witness.ImpactPoint=Hit.ImpactPoint; Witness.Normal=Hit.Normal; Witness.ImpactNormal=Hit.ImpactNormal;
    Witness.TraceStart=Hit.TraceStart; Witness.TraceEnd=Hit.TraceEnd; Witness.Time=Hit.Time; Witness.Distance=Hit.Distance;
    Witness.PenetrationDepth=Hit.PenetrationDepth; Witness.FaceIndex=Hit.FaceIndex; Witness.Item=Hit.Item;
    Witness.BoneName=Hit.BoneName; Witness.MyBoneName=Hit.MyBoneName;
    if (Witness.bHasActor) Witness.BodyTransform=Hit.GetActor()->GetActorTransform();
    Witness.ComponentTransform=Hit.GetComponent()->GetComponentTransform();
    if (const auto* Target=Cast<AOGWorldPrototypeCharacter>(Hit.GetActor())) Witness.bTargetDodgeInvulnerable=Target->IsDodgeInvulnerable();
    Actor.SetIndependentProjection(Flight->bPublished,true);
    if (!Core.IsValid() || Core->GetOwnedNativeEncounter()!=Battle || Flights.FindRef(Accepted.ProjectileId)!=Flight ||
        Flight->Actor.Get()!=&Actor || Actor.IsActorBeingDestroyed() ||
        Battle->GetState().WorldElapsedMilliseconds!=ObservedAt) return;
    if (!ValidateHit(Witness,Error)) { Status=Error; return; }
    const auto& Step=Flight->Source->Specification.Steps[Flight->View.StepIndex];
    if (!Step.BodyPassRules.IsEmpty() && Step.ProjectileTrajectory.Shape==EOGWorldProjectileShape::Sphere &&
        Step.ProjectileTrajectory.Guidance==EOGWorldProjectileGuidance::Ballistic && Step.ProjectileGravityScale==0)
    {
        FOGWorldSolidTraversal Geometry;
        if (OGWorldSolidTraversal::Witness(Hit,Witness.IncomingVelocity,Step.RadiusCentimeters,Geometry) &&
            Geometry.ContainsCenter(Actor.GetActorLocation()) &&
            OGWorldSolidTraversal::Resolve(GetWorld(),Geometry)==Hit.GetComponent())
        {
            Witness.bHasSolidTraversal=true; Witness.SolidTraversal=MoveTemp(Geometry);
        }
    }
    if (Step.bRequireLineOfSight && Witness.UnitId.IsValid() && Witness.bHasActor)
    {
        auto* OriginalSource=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Flight->View.SourceUnitId);
        bool Clear=false;
        const bool Transferred=!Flight->View.OwnershipTransfers.IsEmpty();
        if (FOGNativeCombatSpatialQuery::LineOfSight(*GetWorld(),Actor,*Hit.GetActor(),Transferred?Witness.TraceStart:Flight->View.LaunchOrigin,
            Witness.ImpactPoint,Step.VisibilityChannel,false,Clear,Error,Transferred?nullptr:OriginalSource))
        { Witness.bLineOfSightEvaluated=true; Witness.bLineOfSightClear=Clear; }
        else Status=Error;
        // Only this real OnHit callback can witness the surrounding scene.
        // Failed visibility remains an explicit saved dependency, never a
        // later trace through potentially changed blockers.
    }
    // A moved real field may need its independent canonical observation
    // before interception can be authenticated. Core owns that ordering.
    if (!CompletePhysicalWitness(*Flight,Error)) Status=Error;
    if (FVector::DistSquared(Flight->View.LaunchOrigin,Witness.ImpactPoint)>FMath::Square(Step.RangeCentimeters))
        Flight->PendingRetirement=TEXT("physical_range_exhausted");
    const bool Committed=Flight->PendingRetirement.IsNone()?
        Core->ResolveNativeWorldProjectileContact(*this,Actor,Error):
        Core->RetireNativeWorldProjectile(*this,Actor,Flight->PendingRetirement,Error);
    if (!Committed) Status=Error;
}
void UOGNativeWorldProjectileSubsystem::HandleRangeExhausted(AOGNativeWorldProjectile& Actor)
{
    const auto Flight=Flights.FindRef(Actor.IndependentProjectileId);
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Flight || Flight->Actor.Get()!=&Actor || !CanSimulate(*Flight) || !Battle) return;
    Actor.SetIndependentProjection(Flight->bPublished,true);
    if (NextObservationOrdinal==MAX_int64) { Status=TEXT("Native projectile observation order is exhausted."); return; }
    Flight->PendingRetirement=TEXT("physical_range_exhausted");
    Flight->ObservedWorldMilliseconds=Battle->GetState().WorldElapsedMilliseconds;
    Flight->ObservationOrdinal=NextObservationOrdinal++;
    TGuardValue<bool> Handling(Flight->bHandlingContact,true); FString Error;
    if (!Core->RetireNativeWorldProjectile(*this,Actor,Flight->PendingRetirement,Error)) Status=Error;
}

bool UOGNativeWorldProjectileSubsystem::ReadContactWitness(const AOGNativeWorldProjectile& Actor,const FOGTurnBattle& Battle,
    FOGWorldProjectileView& View,FOGResolvedCombatAction& Root,FOGWorldAbilityStep& Step,
    FOGNativeProjectileHitWitness& Witness,FHitResult& Hit,FString& Error) const
{
    const auto Flight=Flights.FindRef(Actor.IndependentProjectileId); FOGWorldAbilitySpecification Specification;
    FOGIndependentProjectileCheckpoint Physical;
    if (!Flight || Flight->Actor.Get()!=&Actor || !Flight->bPublished || !Flight->bHasPendingHit ||
        !Flight->PendingRetirement.IsNone() || Actor.IndependentRuntime.Get()!=this || Battle.GetState().BattleId!=BattleId ||
        !Battle.ReadWorldProjectile(Flight->View.ProjectileId,View) || !SameView(View,Flight->View) ||
        !Battle.ReadWorldProjectileRecovery(View.ProjectileId,Root,Specification,Error) ||
        !Flight->Source || !SameSpec(Flight->Source->Specification,Specification) ||
        !Flight->Source->ValidateResidency(Error) ||
        Battle.GetState().WorldElapsedMilliseconds!=Flight->ObservedWorldMilliseconds ||
        !ValidateHit(Flight->HitWitness,Error) || !IsFirstPending(*Flight,Battle,Error) ||
        !CaptureFlight(*Flight,View,Physical,Error) || !ValidateCheckpoint(Battle,Physical,Error))
    { if (Error.IsEmpty()) Error=TEXT("Independent projectile contact lacks its exact issued native hit at the retained canonical frontier."); return false; }
    Step=Specification.Steps[View.StepIndex];
    Witness=Flight->HitWitness; Hit=Flight->PendingHit; return true;
}
bool UOGNativeWorldProjectileSubsystem::ReadRetirementWitness(const AOGNativeWorldProjectile& Actor,const FOGTurnBattle& Battle,
    FName Reason,FOGWorldProjectileView& View,FOGResolvedCombatAction& Root,FString& Error) const
{
    const auto Flight=Flights.FindRef(Actor.IndependentProjectileId); FOGWorldAbilitySpecification Specification;
    FOGIndependentProjectileCheckpoint Saved;
    if (!Flight || Flight->Actor.Get()!=&Actor || !Flight->bPublished || Reason!=TEXT("physical_range_exhausted") ||
        Flight->PendingRetirement!=Reason || Actor.IndependentRuntime.Get()!=this || Battle.GetState().BattleId!=BattleId ||
        !Battle.ReadWorldProjectile(Flight->View.ProjectileId,View) || !SameView(View,Flight->View) ||
        !Battle.ReadWorldProjectileRecovery(View.ProjectileId,Root,Specification,Error) ||
        !CaptureFlight(*Flight,View,Saved,Error) || !ValidateCheckpoint(Battle,Saved,Error) || !IsFirstPending(*Flight,Battle,Error))
    { if (Error.IsEmpty()) Error=TEXT("Independent projectile retirement lacks its actual retained out-of-range observation."); return false; }
    return true;
}

bool UOGNativeWorldProjectileSubsystem::IsFirstPending(const FFlight& Flight,const FOGTurnBattle& Battle,FString& Error) const
{
    for (const auto& Pair:Flights)
    {
        const auto Other=Pair.Value; FOGWorldProjectileView Accepted;
        if (!Other || Other.Get()==&Flight || (!Other->bHasPendingHit && Other->PendingRetirement.IsNone()) ||
            !Battle.ReadWorldProjectile(Pair.Key,Accepted)) continue;
        if (Other->ObservationOrdinal<Flight.ObservationOrdinal ||
            (Other->ObservationOrdinal==Flight.ObservationOrdinal && Pair.Key.ToString()<Flight.View.ProjectileId.ToString()))
            return ProjectileFailure(Error,TEXT("An earlier actual native projectile observation must settle before this physical event."));
    }
    return true;
}

bool UOGNativeWorldProjectileSubsystem::HasPendingPhysicalSettlement() const
{
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || Battle->GetState().BattleId!=BattleId || bPreparingRecovery || Core->IsNativeEncounterAwaitingWorldRebind()) return false;
    for (const auto& Pair:Flights)
    {
        FOGWorldProjectileView Accepted;
        if (Pair.Value && (Pair.Value->bHasPendingHit || !Pair.Value->PendingRetirement.IsNone()) &&
            Battle->ReadWorldProjectile(Pair.Key,Accepted)) return true;
    }
    return false;
}
bool UOGNativeWorldProjectileSubsystem::CanSimulate(const FFlight& Flight) const
{
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr; FOGWorldProjectileView View;
    FString Error;
    return Flight.bPublished && !bPreparingRecovery && !Flight.bHandlingContact && !Flight.bHasPendingHit && Flight.PendingRetirement.IsNone() &&
        Core.IsValid() && Core->IsCoreReady() && !Core->IsNativeEncounterAwaitingWorldRebind() &&
        !Core->IsNativeCombatHandoffPending() && !HasPendingPhysicalSettlement() &&
        !Core->bSubmittingNativeAction && !Core->bReleasingCanonicalRuntime &&
        Core->WorldCombatFractionalMilliseconds<1.0 && Core->GetWorldStore()==BoundStore &&
        BoundStore && !BoundStore->IsWriteTransactionActive() && Battle && Battle->GetState().BattleId==BattleId &&
        Battle->GetState().Status==EOGTurnBattleStatus::Running && Battle->GetState().ExecutionMode==EOGCombatExecutionMode::World &&
        Battle->ReadWorldProjectile(Flight.View.ProjectileId,View) && SameView(View,Flight.View) &&
        Battle->GetState().WorldElapsedMilliseconds<View.ExpiresAtMilliseconds &&
        Flight.Source && Flight.Source->ValidateResidency(Error);
}
void UOGNativeWorldProjectileSubsystem::HandleProjectionEnd(AOGNativeWorldProjectile& Actor)
{
    const auto Flight=Flights.FindRef(Actor.IndependentProjectileId);
    if (!Flight || Flight->Actor.Get()!=&Actor) return;
    FOGIndependentProjectileCheckpoint Saved; FString Error;
    if (Actor.CaptureIndependent(Saved,Error))
    {
        Saved.Projectile=Flight->View; Saved.bHasPendingHit=Flight->bHasPendingHit; Saved.PendingHit=Flight->HitWitness;
        Saved.PendingRetirement=Flight->PendingRetirement; Saved.ObservedWorldMilliseconds=Flight->ObservedWorldMilliseconds;
        Saved.ObservationOrdinal=Flight->ObservationOrdinal; Flight->SavedGeometry=MoveTemp(Saved);
    }
    else Status=Error;
    Flight->Actor.Reset(); // Canonical ownership survives transient native actor loss.
}
void UOGNativeWorldProjectileSubsystem::HandleCommittedState(const FOGTurnBattleState& State,const FOGEntityId&)
{
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (Battle && State.BattleId==BattleId && Battle->GetState().BattleId==BattleId) ReconcilePublished(*Battle);
}
void UOGNativeWorldProjectileSubsystem::ReconcilePublished(const FOGTurnBattle& Battle)
{
    if (!Core.IsValid() || Core->IsNativeCombatHandoffPending() || Battle.GetState().BattleId!=BattleId) return;
    TArray<FOGEntityId> Remove,Issued; Flights.GetKeys(Issued);
    auto* Owner=Core.Get(); auto* Store=BoundStore; const auto Encounter=BattleId;
    for (const auto& Id:Issued)
    {
        const auto Flight=Flights.FindRef(Id); if (!Flight) continue;
        FOGWorldProjectileView View;
        if (!Battle.ReadWorldProjectile(Id,View))
        {
            // A different canonical observation can occur while an actual
            // new launch is being staged. Keep that still-unaccepted actor.
            if (!Flight->bStagedLaunch) Remove.Add(Id);
            continue;
        }
        if (View.SurfaceDeflections!=Flight->View.SurfaceDeflections || View.BodyPasses.Num()!=Flight->View.BodyPasses.Num())
        {
            FOGIndependentProjectileCheckpoint Committed; FString Error;
            if (!CaptureFlight(*Flight,View,Committed,Error) || !ValidateCheckpoint(Battle,Committed,Error))
            { Status=Error; continue; }
            if (auto* Actor=Flight->Actor.Get(); Actor && !Actor->IsActorBeingDestroyed())
            {
                if (!Actor->bIndependentPaused)
                { Status=TEXT("Surface continuation must publish to the same frozen native projectile."); continue; }
                // The live actor is already at the captured impact transform.
                // Keep movement detached until the incoming hit callback has
                // unwound, then reattach through its ordinary projection tick.
                Actor->IndependentVelocity=Committed.Velocity;
                Actor->bGuidanceHolding=Committed.bGuidanceHolding;
                Actor->bGuidanceSuppressed=View.bGuidanceSuppressed;
                Actor->ActiveSolidTransits=Committed.ActiveSolidTransits;
                if (View.OwnershipTransfers.Num()>Flight->View.OwnershipTransfers.Num())
                {
                    if (auto* LaunchActor=Actor->GetOwner()) Actor->Collision->IgnoreActorWhenMoving(LaunchActor,false);
                    // The native actor owner is a launch collision exclusion, not canonical attribution.
                    Actor->SetOwner(nullptr);
                }
            }
            Flight->SavedGeometry=Committed; Flight->bHasPendingHit=false;
            Flight->HitWitness=FOGNativeProjectileHitWitness(); Flight->PendingHit=FHitResult();
            Flight->PendingRetirement=NAME_None; Flight->ObservedWorldMilliseconds=-1; Flight->ObservationOrdinal=-1;
            Flight->bPendingWitnessCheckpointed=false;
        }
        Flight->View=View; Flight->bStagedLaunch=false; Flight->bPreparedRecovery=false; Flight->bPublished=true;
        if (auto* Actor=Flight->Actor.Get(); Actor && !Actor->IsActorBeingDestroyed())
            Actor->SetIndependentProjection(true,!CanSimulate(*Flight));
        if (Core.Get()!=Owner || BoundStore!=Store || BattleId!=Encounter ||
            !Core.IsValid() || Core->GetOwnedNativeEncounter()!=&Battle) return;
    }
    for (const auto& Id:Remove)
    {
        const auto Flight=Flights.FindRef(Id); Flights.Remove(Id);
        if (Flight) DestroyProjection(*Flight);
    }
    TSet<FOGContentId> Used;
    for (const auto& Pair:Flights) if (Pair.Value && Pair.Value->Source) Used.Add(Pair.Value->Source->DefinitionId);
    for (auto It=Sources.CreateIterator();It;++It) if (!Used.Contains(It.Key())) It.RemoveCurrent();
}
void UOGNativeWorldProjectileSubsystem::Tick(float)
{
    if (!Core.IsValid() || !Core->IsCoreReady() || Core->bSubmittingNativeAction || Core->bReleasingCanonicalRuntime ||
        Core->IsNativeCombatHandoffPending() || Core->IsNativeEncounterAwaitingWorldRebind() || bPreparingRecovery) return;
    const auto* Battle=Core->GetOwnedLuminousTurnBattle(); if (!Battle || Battle->GetState().BattleId!=BattleId) return;
    ReconcilePublished(*Battle);
    TArray<TSharedPtr<FFlight>> Pending;
    for (const auto& Pair:Flights)
    {
        const auto Flight=Pair.Value; FOGWorldProjectileView View;
        if (!Flight || !Battle->ReadWorldProjectile(Pair.Key,View)) continue;
        FString Error;
        if (!Flight->Actor.IsValid())
        {
            if (!Flight->SavedGeometry.IsSet()) { Status=TEXT("An accepted independent flight awaits its actual saved native geometry."); continue; }
            auto Saved=Flight->SavedGeometry.GetValue(); Saved.Projectile=View;
            FOGResolvedCombatAction Root; FOGWorldAbilitySpecification Specification;
            if (!ValidateCheckpoint(*Battle,Saved,Error) ||
                !Battle->ReadWorldProjectileRecovery(View.ProjectileId,Root,Specification,Error) ||
                !SpawnProjection(*Flight,Root,&Saved,
                UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,View.SourceUnitId),Error))
            { Status=Error; continue; }
            if (Flight->bHasPendingHit && !ResolveSavedHit(*Flight,Error)) { Status=Error; continue; }
            Flight->Actor->SetIndependentProjection(Flight->bPublished,!CanSimulate(*Flight));
        }
        if ((Flight->bHasPendingHit || !Flight->PendingRetirement.IsNone()) && !Flight->bHandlingContact) Pending.Add(Flight);
    }
    Pending.Sort([](const auto& A,const auto& B)
    {
        return A->ObservationOrdinal==B->ObservationOrdinal?
            A->View.ProjectileId.ToString()<B->View.ProjectileId.ToString():A->ObservationOrdinal<B->ObservationOrdinal;
    });
    for (const auto& Flight:Pending)
    {
        if (!Core.IsValid() || Core->IsNativeCombatHandoffPending() || !Flight->Actor.IsValid()) break;
        FString Error;
        if (Flight->bHasPendingHit && !CompletePhysicalWitness(*Flight,Error)) Status=Error;
        TGuardValue<bool> Handling(Flight->bHandlingContact,true);
        const bool Committed=Flight->PendingRetirement.IsNone()?
            Core->ResolveNativeWorldProjectileContact(*this,*Flight->Actor.Get(),Error):
            Core->RetireNativeWorldProjectile(*this,*Flight->Actor.Get(),Flight->PendingRetirement,Error);
        if (!Committed) { Status=Error; break; }
    }
}
void UOGNativeWorldProjectileSubsystem::ReleaseRuntime()
{
    if (Core.IsValid())
    { Core->OnNativeBattleStateCommitted.RemoveAll(this); Core->OnCanonicalRuntimeReleasing.RemoveAll(this); }
    auto Releasing=MoveTemp(Flights); Flights.Reset();
    for (auto& Pair:Releasing) if (Pair.Value) DestroyProjection(*Pair.Value);
    Releasing.Reset(); Sources.Reset(); Core.Reset(); BoundStore=nullptr; BattleId={};
    bPreparingRecovery=false; NextObservationOrdinal=0; Status.Reset();
}
void UOGNativeWorldProjectileSubsystem::DestroyProjection(FFlight& Flight)
{
    auto* Actor=Flight.Actor.Get(); Flight.Actor.Reset();
    if (!Actor) return;
    Actor->SetIndependentProjection(false,true); Actor->IndependentRuntime.Reset();
    if (Actor->Visual) Actor->Visual->SetStaticMesh(nullptr);
    Actor->IndependentMesh.Reset();
    Actor->Destroy();
}
