#include "World/OGEcologyActivity.h"
#include "World/OGEcologySourceState.h"
#include "World/OGPackagedEcologySource.h"
#include "World/OGRealityGraphService.h"
#include "World/OGWorldConstructionComponent.h"
#include "World/OGWorldTimeService.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"

namespace
{
bool ActivityMagnitude(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,double& Value)
{
    return Object->HasTypedField<EJson::Number>(Key) && Object->TryGetNumberField(Key,Value) &&
        FMath::IsFinite(Value) && Value>=0;
}
bool ActivityDuration(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Value)
{
    FString Text;
    return Object->HasTypedField<EJson::String>(Key) && Object->TryGetStringField(Key,Text) &&
        LexTryParseString(Value,*Text) && Value>=0 && LexToString(Value)==Text;
}
bool ActivityOffset(const TSharedPtr<FJsonObject>& Object,FVector& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    if (!Object->TryGetArrayField(TEXT("offset_cm"),Values) || !Values || Values->Num()!=3) return false;
    for (int32 I=0;I<3;++I)
        if (!(*Values)[I] || (*Values)[I]->Type!=EJson::Number || !(*Values)[I]->TryGetNumber(Out[I])) return false;
    return Out.IsFinite();
}
}

bool FOGEcologyActivity::Read(const TSharedPtr<FJsonObject>& Properties,TSharedPtr<FOGEcologyActivity>& Out,FString& Error)
{
    Out.Reset();
    if (!Properties->HasField(TEXT("native_activity_v1"))) return true;
    const TSharedPtr<FJsonObject>* Activity=nullptr;
    if (!Properties->HasTypedField<EJson::Object>(TEXT("population_v1")) ||
        !Properties->TryGetObjectField(TEXT("native_activity_v1"),Activity) || !Activity || !*Activity)
    { Error=TEXT("Native activity requires its admitted ecological population and source-defined movement."); return false; }
    auto Params=MakeShared<FOGEcologyActivity>(); const auto& O=*Activity;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!O->TryGetStringField(TEXT("medium"),Params->Medium) ||
        (Params->Medium!=TEXT("ground") && Params->Medium!=TEXT("water") && Params->Medium!=TEXT("air")) ||
        !ActivityMagnitude(O,TEXT("range_cm"),Params->Range) || Params->Range<=0 ||
        !ActivityMagnitude(O,TEXT("maximum_sweep_cm"),Params->StepCm) || Params->StepCm<=0 || Params->StepCm>Params->Range ||
        !O->TryGetStringField(TEXT("energy_condition"),Params->EnergyCondition) ||
        (Params->EnergyCondition!=TEXT("always") && Params->EnergyCondition!=TEXT("hungry") && Params->EnergyCondition!=TEXT("fed")) ||
        (Params->EnergyCondition!=TEXT("always") && !ActivityDuration(O,TEXT("threshold_per_member"),Params->Threshold)) ||
        !O->TryGetArrayField(TEXT("waypoints"),Rows) || !Rows || Rows->Num()<2)
    { Error=TEXT("Native ecological activity needs a physical medium, home range, sweep effort, reserve condition and closed course."); return false; }
    if (Params->Medium==TEXT("ground") &&
        (!ActivityMagnitude(O,TEXT("ground_clearance_cm"),Params->GroundClearance) ||
         !ActivityMagnitude(O,TEXT("maximum_step_height_cm"),Params->MaxRise) ||
         !ActivityMagnitude(O,TEXT("minimum_support_normal_z"),Params->MinimumNormal) || Params->MinimumNormal>1))
    { Error=TEXT("Ground activity requires source clearance, step height and acceptable terrain slope."); return false; }
    int64 Duration=0;
    for (const auto& Row:*Rows)
    {
        FPoint Point; int64 Rest=0,Travel=0;
        const TSharedPtr<FJsonObject>* Entry=nullptr;
        if (!Row || !Row->TryGetObject(Entry) || !Entry || !*Entry || !ActivityOffset(*Entry,Point.Offset) ||
            Point.Offset.Size()>Params->Range || (Params->Medium==TEXT("ground") && Point.Offset.Z!=0.) ||
            (Params->Course.IsEmpty()?!Point.Offset.IsZero():Point.Offset.Equals(Params->Course.Last().Offset)) ||
            !ActivityDuration(*Entry,TEXT("rest_local_ticks"),Rest) ||
            !ActivityDuration(*Entry,TEXT("travel_local_ticks"),Travel) || Travel<=0 ||
            Duration>MAX_int64-Rest || Duration+Rest>MAX_int64-Travel)
        { Error=TEXT("Activity must start at home, use distinct bounded points and declare representable local rest and travel intervals."); return false; }
        Point.RestUntil=Duration+Rest; Duration=Point.RestUntil+Travel; Point.TravelUntil=Duration;
        Params->Course.Add(Point);
    }
    if (Params->Course.Last().Offset.IsZero())
    { Error=TEXT("The final activity leg returns to the first point and must have physical extent."); return false; }
    Out=Params;
    return true;
}

bool FOGEcologyActivity::Validate(const UOGWorldConstructionDefinition& Definition,const FOGWorldConstructionArchetype& A,
    const TSharedPtr<FJsonObject>& Properties,FString& Error)
{
    TSharedPtr<FOGEcologyActivity> Params;
    if (!Read(Properties,Params,Error)) return false;
    if (!Params) return true;
    if (!Definition.Environment.bEnabled || !A.EcologyDefinitionId.IsValid() || A.Mesh.IsNull() || A.CollisionProfile.IsNone())
    { Error=TEXT("Active ecology requires published geographic coverage and a real source collision body."); return false; }
    if (Params->Medium==TEXT("air")) return true;
    for (const auto& Layer:Definition.Layers)
    {
        if (!Layer.Choices.ContainsByPredicate([&](const auto& Ch){return Ch.Archetype==A.Key;})) continue;
        const auto* ParentLayer=Definition.Layers.FindByPredicate([&](const auto& L){return L.Key==Layer.ParentLayer;});
        if (!ParentLayer) { Error=TEXT("Ground and aquatic activity must identify their actual native support layer."); return false; }
        for (const auto& Choice:ParentLayer->Choices)
        {
            const auto* ParentSource=Definition.Archetypes.FindByPredicate([&](const auto& S){return S.Key==Choice.Archetype;});
            if (!ParentSource || ParentSource->EcologyDefinitionId.IsValid() || ParentSource->CollisionProfile.IsNone() ||
                (ParentSource->Mesh.IsNull() && ParentSource->Surface.Topology==EOGWorldSurfaceTopology::None) ||
                ParentSource->bWaterSurface!=(Params->Medium==TEXT("water")))
            { Error=TEXT("An ecological activity would require a medium its actual parent cannot supply."); return false; }
        }
    }
    return true;
}

void FOGEcologyActivity::Bind(const FOGConstructedWorldNode& Node,const FTransform& SourcePose)
{
    Site=Node.LocationId; Parent=Node.ParentLocationId;
    Anchor=SourcePose; Accepted=Anchor;
    LocalAxes=Node.PhysicalFrame().GetRotation();
}

bool FOGEcologyActivity::Owns(const FOGConstructedWorldNode& Node,const FTransform& SourcePose,const FTransform& Actual) const
{
    // The mobility grant belongs only to a successful native sweep. A
    // user transform, a different mesh or a stale attachment is not a hit.
    return !bSweeping && Node.LocationId==Site && Node.ParentLocationId==Parent && Anchor.Equals(SourcePose) &&
        Accepted.IsValid() && Actual.Equals(Accepted) && Accepted.GetRotation().Equals(Anchor.GetRotation()) &&
        Accepted.GetScale3D().Equals(Anchor.GetScale3D()) &&
        FVector::Dist(Accepted.GetLocation(),Anchor.GetLocation())<=Range;
}

bool FOGEcologyActivity::Support(const UOGWorldConstructionComponent& Authority,FVector& Position,bool bAdjust) const
{
    if (!Position.IsFinite()) return false;
    if (Medium==TEXT("air")) return Authority.CoversWorldPosition(Position);
    FHitResult Hit; double Depth=0;
    const bool Wet=Medium==TEXT("water");
    if (!Authority.ProbeEcologyHabitat(Parent,Position,Wet,Hit,Depth)) return false;
    if (Wet) return Position.Z<=Hit.ImpactPoint.Z && Position.Z>=Hit.ImpactPoint.Z-Depth;
    const double Z=Hit.ImpactPoint.Z+GroundClearance;
    if (Hit.ImpactNormal.Z<MinimumNormal || FMath::Abs(Position.Z-Z)>MaxRise) return false;
    if (bAdjust) Position.Z=Z;
    return Authority.CoversWorldPosition(Position);
}

bool FOGEcologyActivity::Admit(const FOGEcologySourceState& State,const UOGWorldConstructionComponent& Authority,
    const FTransform& Frame,const FVector& WorldPosition)
{
    FVector Here=WorldPosition;
    if (!State.IsQuantified() || State.Count<=0 || State.Location!=Site || State.PopulationParent!=Parent ||
        !Frame.IsValid() || !Frame.GetScale3D().Equals(FVector::OneVector) ||
        !Frame.TransformPosition(Accepted.GetLocation()).Equals(Here) || !Support(Authority,Here,false)) return false;
    if (Epoch!=State.OccupationEpoch) Observed=-1;
    Epoch=State.OccupationEpoch; Revision=State.PopulationRevision;
    const bool Below=State.Energy/State.Count<Threshold;
    bActive=EnergyCondition==TEXT("always") || (EnergyCondition==TEXT("hungry")?Below:!Below);
    return true;
}

FVector FOGEcologyActivity::Target(int64 LocalTick) const
{
    // A closed course uses the actual local clock, including after reload
    // or a time-ratio change. Never derive biological time from frame rate.
    const int64 Period=Course.Last().TravelUntil;
    int64 Phase=LocalTick%Period;
    if (Phase<0) Phase+=Period;
    int32 First=0,Last=Course.Num()-1;
    while (First<Last)
    {
        const int32 Middle=First+(Last-First)/2;
        if (Phase<Course[Middle].TravelUntil) Last=Middle; else First=Middle+1;
    }
    const auto& Point=Course[First];
    if (Phase<=Point.RestUntil) return Point.Offset;
    const double Fraction=double(Phase-Point.RestUntil)/double(Point.TravelUntil-Point.RestUntil);
    return FMath::Lerp(Point.Offset,Course[(First+1)%Course.Num()].Offset,Fraction);
}

bool FOGEcologyActivity::Step(AOGPackagedEcologySource& Source,UOGGameCoreSubsystem& Core)
{
    auto* Store=Core.GetWorldStore(); const int64 Tick=Core.GetCanonicalWorldTick();
    if (!bActive || bSweeping || Tick==Observed || !Store || Store->IsWriteTransactionActive()) return true;
    auto* Body=Source.SourceMesh.Get(); const auto* Authority=Source.GetConstructionAuthority();
    if (!Authority || !IsValid(Body) || Body->IsSimulatingPhysics() || !Body->K2_IsQueryCollisionEnabled() ||
        !Body->GetAttachParent() || !Authority->OwnsRealizedEcologySource(&Source,Site) || Authority->bRefresh) return false;
    FOGEntityId Reality,Domain; FOGLocalTimeProjection Time; FString Error;
    if (Tick<0 || !FOGRealityGraphService(*Store).ResolveLocationRealityTime(Site,Tick,Reality,Domain,Error) ||
        !FOGWorldTimeService(*Store).ProjectCanonicalTick(Domain,Tick,Time,Error)) return false;
    Observed=Tick;
    const auto Root=Body->GetAttachParent()->GetComponentTransform();
    const auto From=Body->GetComponentLocation();
    const auto Goal=Root.TransformPosition(Anchor.GetLocation()+LocalAxes.RotateVector(Target(Time.LocalTick)));
    if (!Goal.IsFinite() || !From.IsFinite()) return false;
    auto To=From+(Goal-From).GetClampedToMaxSize(StepCm);
    if (Medium==TEXT("ground")) To.Z=From.Z;
    if (To.Equals(From) || !Support(*Authority,To,true) ||
        FVector::Dist(Root.InverseTransformPosition(To),Anchor.GetLocation())>Range) return true;
    // Include vertical adjustment in the source sweep budget.
    To=From+(To-From).GetClampedToMaxSize(StepCm);
    if (!Support(*Authority,To,false)) return true;
    // A local projection selects a destination only. It never grants
    // displacement through another body. Retain the actual blocked pose.
    FHitResult Hit;
    {
        TGuardValue<bool> Guard(bSweeping,true);
        Body->MoveComponent(To-From,Body->GetComponentQuat(),true,&Hit);
    }
    if (!IsValid(&Source) || Source.IsActorBeingDestroyed() || !IsValid(Body) || !Body->GetAttachParent() ||
        !Body->GetAttachParent()->GetComponentTransform().Equals(Root) || Source.GetConstructionAuthority()!=Authority)
        return false;
    const auto Actual=Body->GetComponentLocation();
    const auto Segment=To-From;
    const double LengthSquared=Segment.SizeSquared();
    const double Progress=LengthSquared>0?FMath::Clamp(FVector::DotProduct(Actual-From,Segment)/LengthSquared,0.,1.):0.;
    if (!Actual.IsFinite() || !(From+Segment*Progress).Equals(Actual,KINDA_SMALL_NUMBER)) return false;
    Accepted=Body->GetRelativeTransform();
    FVector Present=Actual;
    return Authority->OwnsRealizedEcologySource(&Source,Site) && Support(*Authority,Present,false);
}

bool FOGEcologyActivity::Current(const FOGEcologySourceState& State) const
{
    return State.IsQuantified() && State.Count>0 && State.Location==Site &&
        Epoch==State.OccupationEpoch && Revision==State.PopulationRevision && !bSweeping;
}

bool FOGEcologyActivity::Witness(const FOGEcologySourceState& State,const FHitResult& Hit,
    const TSharedPtr<FJsonObject>& Receipt,FString& Error) const
{
    const auto* Body=Hit.GetComponent();
    if (!Current(State) ||
        !IsValid(Body) || !Body->GetAttachParent() || !Body->GetRelativeTransform().Equals(Accepted) ||
        !Hit.bBlockingHit || !Hit.ImpactPoint.IsFinite())
    { Error=TEXT("The mobile ecological contact changed before its harvest settled."); return false; }
    const auto LocalHit=Body->GetAttachParent()->GetComponentTransform().InverseTransformPosition(Hit.ImpactPoint);
    const auto Point=LocalAxes.UnrotateVector(LocalHit-Anchor.GetLocation());
    const auto Pose=LocalAxes.UnrotateVector(Accepted.GetLocation()-Anchor.GetLocation());
    if (!Point.IsFinite() || !Pose.IsFinite()) { Error=TEXT("The native ecological contact has no finite relative point."); return false; }
    auto Proof=MakeShared<FJsonObject>();
    Proof->SetStringField(TEXT("occupation_epoch_exact"),LexToString(Epoch));
    Proof->SetStringField(TEXT("population_revision_exact"),LexToString(Revision));
    Proof->SetStringField(TEXT("medium"),Medium);
    const auto Coordinates=[](const FVector& V)
    {
        TArray<TSharedPtr<FJsonValue>> Components;
        for (int32 I=0;I<3;++I) Components.Add(MakeShared<FJsonValueNumber>(V[I]));
        return Components;
    };
    Proof->SetArrayField(TEXT("contact_from_home_cm"),Coordinates(Point));
    Proof->SetArrayField(TEXT("source_from_home_cm"),Coordinates(Pose));
    Receipt->SetObjectField(TEXT("native_activity_contact_v1"),Proof);
    return true;
}
