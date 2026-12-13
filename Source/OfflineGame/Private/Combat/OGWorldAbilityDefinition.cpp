#include "Combat/OGWorldAbilityDefinition.h"
#include "Engine/StaticMesh.h"

bool FOGWorldAbilityStep::ValidateProjectileDeliveries(FString& Error) const
{
    if (ProjectileDeliveries.IsEmpty()) return true;
    if (Delivery!=EOGWorldAbilityDelivery::Projectile || ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent)
    { Error=TEXT("Ordered physical deliveries require the source's retained independent projectile lifecycle."); return false; }
    struct FInterval { int32 Packet,First,End; };
    TArray<FInterval> Expected,Actual;
    const auto Append=[&](const TArray<FOGNativeAbilityPacketSlice>& Slices,TArray<FInterval>& Out)
    {
        for (const auto& Slice:Slices)
        {
            if (Slice.PacketIndex<0 || Slice.FirstRepeat<0 || Slice.RepeatCount<1 || Slice.FirstRepeat>MAX_int32-Slice.RepeatCount)
                return false;
            Out.Add({Slice.PacketIndex,Slice.FirstRepeat,Slice.FirstRepeat+Slice.RepeatCount});
        }
        return true;
    };
    if (!Append(Packets,Expected)) { Error=TEXT("Projectile source step has an invalid packet interval."); return false; }
    for (const auto& Item:ProjectileDeliveries)
    {
        if (!Item.LaunchTransform.IsValid() || !Item.LaunchTransform.GetScale3D().Equals(FVector::OneVector) ||
            !Append(Item.Packets,Actual))
        { Error=TEXT("Each physical delivery requires a finite rigid launch transform and exact original packet intervals."); return false; }
    }
    const auto Normalize=[](TArray<FInterval>& Values)
    {
        Values.Sort([](const auto& A,const auto& B){return A.Packet==B.Packet?A.First<B.First:A.Packet<B.Packet;});
        TArray<FInterval> Joined;
        for (const auto& Value:Values)
        {
            if (!Joined.IsEmpty() && Joined.Last().Packet==Value.Packet)
            {
                if (Joined.Last().End>Value.First) return false;
                if (Joined.Last().End==Value.First) { Joined.Last().End=Value.End; continue; }
            }
            Joined.Add(Value);
        }
        Values=MoveTemp(Joined); return true;
    };
    if (!Normalize(Expected) || !Normalize(Actual) || Expected.Num()!=Actual.Num())
    { Error=TEXT("Physical deliveries must partition their source step without duplicated or omitted packet repeats."); return false; }
    for (int32 Index=0;Index<Expected.Num();++Index)
        if (Expected[Index].Packet!=Actual[Index].Packet || Expected[Index].First!=Actual[Index].First || Expected[Index].End!=Actual[Index].End)
        { Error=TEXT("Physical delivery packets differ from the original accepted step's exact repeat coverage."); return false; }
    return true;
}
bool FOGWorldAbilityStep::ResolveProjectileLaunch(int32 Index,const FVector& Origin,const FVector& Direction,
    FVector& OutOrigin,FVector& OutDirection,FString& Error) const
{
    OutOrigin=FVector::ZeroVector; OutDirection=FVector::ZeroVector;
    if (!IsProjectileDeliveryIndex(Index) || !Origin.IsFinite() || !Direction.IsFinite() || !Direction.IsNormalized())
    { Error=TEXT("Physical delivery launch needs its exact authored ordinal and finite actual aim frame."); return false; }
    if (ProjectileDeliveries.IsEmpty()) { OutOrigin=Origin; OutDirection=Direction; return true; }
    const auto& Relative=ProjectileDeliveries[Index].LaunchTransform;
    if (!Relative.IsValid() || !Relative.GetScale3D().Equals(FVector::OneVector))
    { Error=TEXT("Physical delivery source no longer has a finite rigid launch transform."); return false; }
    const FQuat Basis=Direction.ToOrientationQuat();
    OutOrigin=Origin+Basis.RotateVector(Relative.GetTranslation());
    OutDirection=Basis.RotateVector(Relative.GetRotation().RotateVector(FVector::ForwardVector));
    if (!OutOrigin.IsFinite() || !OutDirection.IsFinite() || !OutDirection.IsNormalized())
    { Error=TEXT("The authored physical delivery launch cannot be represented in native space."); return false; }
    return true;
}

bool FOGWorldAbilitySpecification::ReadCooldownClockUnits(int64& WorldUnits,int64& ActionUnits,FString& Error) const
{
    WorldUnits=0; ActionUnits=0;
    if (!HasCooldownClockConversion() || CooldownClockBoundary!=EOGCooldownClockBoundary::NextNativeBoundary)
    { Error=TEXT("Cooldown conversion needs an explicit source ratio and native-boundary contract."); return false; }
    int64 A=CooldownWorldMillisecondsNumerator,B=CooldownOwnerActionsDenominator;
    while (B!=0) { const int64 R=A%B; A=B; B=R; }
    ActionUnits=CooldownWorldMillisecondsNumerator/A;
    WorldUnits=CooldownOwnerActionsDenominator/A;
    if (CooldownMilliseconds<=0 || CooldownMilliseconds>MAX_int64/WorldUnits)
    { Error=TEXT("The authored cooldown's exact rational clock cannot be represented."); return false; }
    return true;
}

bool FOGWorldProjectileTrajectory::Validate(float Radius,FString& Error) const
{
    if (static_cast<uint8>(Shape)>static_cast<uint8>(EOGWorldProjectileShape::Capsule) ||
        BoxHalfExtents.ContainsNaN() || !FMath::IsFinite(CapsuleHalfHeight) ||
        (Shape==EOGWorldProjectileShape::Box && (BoxHalfExtents.X<=0 || BoxHalfExtents.Y<=0 || BoxHalfExtents.Z<=0)) ||
        (Shape!=EOGWorldProjectileShape::Box && !BoxHalfExtents.IsZero()) ||
        (Shape==EOGWorldProjectileShape::Capsule && (Radius<=0 || CapsuleHalfHeight<Radius)) ||
        (Shape!=EOGWorldProjectileShape::Capsule && CapsuleHalfHeight!=0))
    { Error=TEXT("Projectile collision requires exact finite dimensions for its authored native shape."); return false; }
    if (Guidance==EOGWorldProjectileGuidance::Ballistic)
    {
        if (AcceptedTargetIndex==0 && TurnDegreesPerSecond==0 && !bPredictTargetVelocity && MaximumPredictionSeconds==0 &&
            OnTargetUnavailable==EOGWorldProjectileTargetLoss::Unspecified) return true;
        Error=TEXT("Ballistic delivery cannot silently carry unused target-steering terms."); return false;
    }
    if (Guidance!=EOGWorldProjectileGuidance::TrackAcceptedTarget || AcceptedTargetIndex<0 ||
        !FMath::IsFinite(TurnDegreesPerSecond) || TurnDegreesPerSecond<=0 ||
        !FMath::IsFinite(MaximumPredictionSeconds) ||
        (bPredictTargetVelocity?MaximumPredictionSeconds<=0:MaximumPredictionSeconds!=0) ||
        (OnTargetUnavailable!=EOGWorldProjectileTargetLoss::ContinueVelocity && OnTargetUnavailable!=EOGWorldProjectileTargetLoss::HoldPosition))
    { Error=TEXT("Guided delivery requires an accepted target, authored turn rate, prediction horizon and target-loss behavior."); return false; }
    return true;
}

bool FOGWorldAbilitySpecification::ReadGuidanceTargets(const TArray<FOGEntityId>& AcceptedTargets,
    TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset();
    for (const auto& Step:Steps)
    {
        const auto& Trajectory=Step.ProjectileTrajectory;
        if (Trajectory.Guidance!=EOGWorldProjectileGuidance::TrackAcceptedTarget) continue;
        if (!AcceptedTargets.IsValidIndex(Trajectory.AcceptedTargetIndex) ||
            !AcceptedTargets[Trajectory.AcceptedTargetIndex].IsValid())
        { Error=TEXT("The guided World delivery requires its original accepted target."); return false; }
        Out.Add(AcceptedTargets[Trajectory.AcceptedTargetIndex]);
    }
    return true;
}

bool FOGWorldProjectileLifecycle::Validate(FString& Error) const
{
    if (Lifetime==EOGWorldProjectileLifetime::CastBound)
    {
        if (LifetimeMilliseconds==0 && OnCastCompleted==EOGWorldProjectileContinuation::Unspecified &&
            OnCastCancelled==EOGWorldProjectileContinuation::Unspecified &&
            SourceRequirement==EOGWorldProjectileSourceRequirement::Unspecified &&
            OnModeExit==EOGWorldProjectileModeExit::Unspecified && !bRetireAtEncounterEnd) return true;
        Error=TEXT("Cast-bound projectile data cannot silently retain independent lifecycle terms."); return false;
    }
    if (Lifetime!=EOGWorldProjectileLifetime::Independent || LifetimeMilliseconds<=0 ||
        OnCastCompleted==EOGWorldProjectileContinuation::Unspecified ||
        OnCastCancelled==EOGWorldProjectileContinuation::Unspecified ||
        static_cast<uint8>(OnCastCompleted)>static_cast<uint8>(EOGWorldProjectileContinuation::Continue) ||
        static_cast<uint8>(OnCastCancelled)>static_cast<uint8>(EOGWorldProjectileContinuation::Continue) ||
        SourceRequirement==EOGWorldProjectileSourceRequirement::Unspecified ||
        static_cast<uint8>(SourceRequirement)>static_cast<uint8>(EOGWorldProjectileSourceRequirement::CurrentGrantAndCapabilities) ||
        OnModeExit==EOGWorldProjectileModeExit::Unspecified ||
        static_cast<uint8>(OnModeExit)>static_cast<uint8>(EOGWorldProjectileModeExit::PauseUntilWorld) || !bRetireAtEncounterEnd)
    { Error=TEXT("Independent projectile lifetime, source maintenance, cast completion/cancellation, mode exit and encounter retirement must be explicit."); return false; }
    return true;
}

bool FOGWorldAbilitySpecification::Matches(const FOGCombatUnitState& Unit) const
{ return (IdentityId.IsEmpty() || IdentityId==Unit.IdentityId) && (VersionId.IsEmpty() || VersionId==Unit.SkillSet.CurrentForm); }
bool FOGWorldAbilitySpecification::AcceptsDefinitionId(const FOGContentId& Id) const
{
    // Legacy unscoped staging keeps its skill ID. Explicit owner variants
    // may use their own authored package keys without inventing a new skill.
    return Id.IsValid() && (Id==SkillId || IdentityId.IsValid() || VersionId.IsValid());
}
bool FOGWorldAbilitySpecification::OverlapsSourceScope(const FOGWorldAbilitySpecification& Other) const
{
    return SkillId==Other.SkillId &&
        (IdentityId.IsEmpty() || Other.IdentityId.IsEmpty() || IdentityId==Other.IdentityId) &&
        (VersionId.IsEmpty() || Other.VersionId.IsEmpty() || VersionId==Other.VersionId);
}
bool FOGWorldAbilitySpecification::Validate(FString& Error) const
{
    Error.Reset();
    if (!SkillId.IsValid() || (!IdentityId.IsEmpty() && !IdentityId.IsValid()) || (!VersionId.IsEmpty() && !VersionId.IsValid()) ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || CostTiming==EOGWorldAbilityCostTiming::Unspecified ||
        static_cast<uint8>(CostTiming)>static_cast<uint8>(EOGWorldAbilityCostTiming::FirstContact) ||
        DurationMilliseconds<1 || CooldownMilliseconds<0 || Steps.IsEmpty() || Steps.Num()>4096)
    { Error=TEXT("World execution requires exact sourced timing, cost commitment and impact steps."); return false; }
    if (CooldownWorldMillisecondsNumerator!=0 || CooldownOwnerActionsDenominator!=0 ||
        CooldownClockBoundary!=EOGCooldownClockBoundary::Unspecified)
    {
        int64 WorldUnits=0,ActionUnits=0;
        if (!ReadCooldownClockUnits(WorldUnits,ActionUnits,Error)) return false;
    }
    if (bPartyAssist && (!bHasPartyEntryTransform || !PartyEntryTransform.IsValid()))
    { Error=TEXT("A World QTE requires its actual authored relative body placement."); return false; }
    TSet<FOGContentId> RequiredVersions;
    for (const auto& Version:RequiredPresentPartyVersions)
    {
        if (!bPartyAssist || !Version.IsValid() || RequiredVersions.Contains(Version))
        { Error=TEXT("Party QTE prerequisites require distinct exact authored Versions."); return false; }
        RequiredVersions.Add(Version);
    }
    for (const auto& Window:TraversalAndCancel.CancelWindows)
        if (!FMath::IsFinite(Window.OpensAtSeconds) || !FMath::IsFinite(Window.ClosesAtSeconds) ||
            Window.OpensAtSeconds<0 || Window.ClosesAtSeconds<Window.OpensAtSeconds ||
            Window.ClosesAtSeconds>DurationMilliseconds/1000.0)
        { Error=TEXT("World cancel windows must fall inside the authored action duration."); return false; }
    bool Independent=false;
    for (const auto& Step:Steps)
    {
        if (!Step.ValidateProjectileDeliveries(Error)) return false;
        if (!Step.ProjectileLifecycle.Validate(Error)) return false;
        if (!Step.ProjectileTrajectory.Validate(Step.RadiusCentimeters,Error)) return false;
        if (Step.MaximumSurfaceDeflections<0 ||
            (Step.ProjectileSurfaceResponses.IsEmpty()?Step.MaximumSurfaceDeflections!=0:
                (Step.MaximumSurfaceDeflections<1 || Step.Delivery!=EOGWorldAbilityDelivery::Projectile ||
                 Step.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent)))
        { Error=TEXT("Material response requires a retained independent delivery and its authored finite deflection count."); return false; }
        if (Step.BodyPassRules.IsEmpty()?Step.BodyPassCapacity!=0:
            (Step.BodyPassCapacity<=0 || Step.Delivery!=EOGWorldAbilityDelivery::Projectile ||
             Step.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent))
        { Error=TEXT("Body passage requires an independent delivery with explicit material capacity."); return false; }
        TSet<FSoftObjectPath> PassMaterials;
        for (const auto& Rule:Step.BodyPassRules)
        {
            const auto Path=Rule.PhysicalMaterial.ToSoftObjectPath();
            if (!Path.IsValid() || !Path.GetSubPathString().IsEmpty() || !Path.GetAssetPathString().StartsWith(TEXT("/Game/")) ||
                PassMaterials.Contains(Path) || Rule.CapacityCost<=0 || Rule.CapacityCost>Step.BodyPassCapacity ||
                !FMath::IsFinite(Rule.MinimumFacingCosine) || Rule.MinimumFacingCosine<0 || Rule.MinimumFacingCosine>1 ||
                !FMath::IsFinite(Rule.SpeedRetention) || Rule.SpeedRetention<=0 || Rule.SpeedRetention>1 ||
                !FMath::IsFinite(Rule.MaximumThicknessCentimeters) || Rule.MaximumThicknessCentimeters<0 ||
                !FMath::IsFinite(Rule.CapacityCostPerCentimeter) || Rule.CapacityCostPerCentimeter<0 ||
                Step.ProjectileSurfaceResponses.ContainsByPredicate([&](const auto& R)
                { return (Rule.bAllowEnvironment || !R.bEnvironmentOnly) && R.PhysicalMaterial.ToSoftObjectPath()==Path; }))
            { Error=TEXT("Body passage needs an unambiguous material, capacity, facing and speed rule."); return false; }
            PassMaterials.Add(Path);
        }
        TSet<FSoftObjectPath> SurfaceMaterials;
        for (const auto& Response:Step.ProjectileSurfaceResponses)
        {
            if (!Response.Validate(Error)) return false;
            const auto Path=Response.PhysicalMaterial.ToSoftObjectPath();
            if (SurfaceMaterials.Contains(Path))
            { Error=TEXT("One projectile material cannot select ambiguous surface responses."); return false; }
            SurfaceMaterials.Add(Path);
        }
        if (Step.Delivery!=EOGWorldAbilityDelivery::Projectile &&
            (Step.ProjectileTrajectory.Shape!=EOGWorldProjectileShape::Sphere ||
             Step.ProjectileTrajectory.Guidance!=EOGWorldProjectileGuidance::Ballistic))
        { Error=TEXT("Native projectile geometry and steering require a projectile delivery."); return false; }
        if (Step.ProjectileLifecycle.Lifetime==EOGWorldProjectileLifetime::Independent)
        {
            if (Step.Delivery!=EOGWorldAbilityDelivery::Projectile)
            { Error=TEXT("Independent projectile lifecycle belongs to an actual projectile delivery step."); return false; }
            Independent=true;
        }
        if (Step.OpensAtMilliseconds<0 || Step.ClosesAtMilliseconds<Step.OpensAtMilliseconds ||
            Step.ClosesAtMilliseconds>DurationMilliseconds ||
            static_cast<uint8>(Step.Delivery)>static_cast<uint8>(EOGWorldAbilityDelivery::Projectile) ||
            !FMath::IsFinite(Step.RangeCentimeters) || Step.RangeCentimeters<0 ||
            !FMath::IsFinite(Step.RadiusCentimeters) || Step.RadiusCentimeters<0 ||
            (Step.Delivery!=EOGWorldAbilityDelivery::Direct && Step.RadiusCentimeters<=0 &&
                (Step.Delivery!=EOGWorldAbilityDelivery::Projectile || Step.ProjectileTrajectory.Shape!=EOGWorldProjectileShape::Box)) ||
            ((Step.Delivery==EOGWorldAbilityDelivery::Sphere || Step.Delivery==EOGWorldAbilityDelivery::Projectile) && Step.RangeCentimeters<=0) ||
            (Step.Delivery==EOGWorldAbilityDelivery::MeleeSweep && (Step.StartSocket.IsNone() || Step.EndSocket.IsNone())) ||
            (Step.Delivery==EOGWorldAbilityDelivery::Projectile && (!FMath::IsFinite(Step.ProjectileSpeed) || Step.ProjectileSpeed<=0 ||
                !FMath::IsFinite(Step.ProjectileGravityScale) || Step.ProjectileMesh.IsNull() || !Step.ProjectileMesh.ToSoftObjectPath().GetAssetPathString().StartsWith(TEXT("/Game/")) || Step.ProjectileCollisionProfile.IsNone() || Step.ClosesAtMilliseconds==Step.OpensAtMilliseconds || !Step.ProjectileMeshTransform.IsValid())))
        { Error=TEXT("World impact delivery, interval, geometry or original projectile presentation is invalid."); return false; }
        for (const auto& Slice:Step.Packets)
            if (Slice.PacketIndex<0 || Slice.FirstRepeat<0 || Slice.RepeatCount<1 ||
                Slice.FirstRepeat>MAX_int32-Slice.RepeatCount)
            { Error=TEXT("World packet slices require bounded positive repeat intervals."); return false; }
    }
    if ((Independent && (IndependentDeliverySettlement==EOGWorldDeliverySettlement::Unspecified ||
            static_cast<uint8>(IndependentDeliverySettlement)>static_cast<uint8>(EOGWorldDeliverySettlement::AfterLastDelivery))) ||
        (!Independent && IndependentDeliverySettlement!=EOGWorldDeliverySettlement::Unspecified))
    { Error=TEXT("An independent delivery needs the source-authored boundary for its original after-effects and resource grants."); return false; }
    return true;
}
bool FOGWorldAbilitySpecification::ValidatePackets(const FOGNativeAbilityDefinition& Ability,FString& Error) const
{
    if (!Validate(Error) || !Ability.Validate(Error) || SkillId!=Ability.SkillId)
    { if (Error.IsEmpty()) Error=TEXT("World timing does not match the actual shared ability."); return false; }
    if (HasCooldownClockConversion())
    {
        int64 WorldUnits=0,ActionUnits=0;
        if (!ReadCooldownClockUnits(WorldUnits,ActionUnits,Error)) return false;
        if (Ability.CooldownOwnerActions<=0 || Ability.CooldownOwnerActions>MAX_int64/ActionUnits ||
            static_cast<int64>(Ability.CooldownOwnerActions)*ActionUnits!=CooldownMilliseconds*WorldUnits)
        { Error=TEXT("Authored Turn and World cooldowns must express the same exact source conversion duration."); return false; }
    }
    if (bRefundCostsOnCancel && !Ability.SourceNonlethalHpCost.IsZero())
    { Error=TEXT("This World staging requests refunds without an authored nominal HP refund contract."); return false; }
    for (const auto& Step:Steps)
        if (Ability.Targets!=EOGNativeAbilityTargets::Self && Step.Delivery==EOGWorldAbilityDelivery::Direct && Step.RangeCentimeters<=0)
        { Error=TEXT("Non-self direct delivery requires an explicit sourced range."); return false; }
    struct FInterval { int32 Start,End; };
    TMap<int32,TArray<FInterval>> Intervals;
    for (const auto& Step:Steps) for (const auto& Slice:Step.Packets)
    {
        if (!Ability.Packets.IsValidIndex(Slice.PacketIndex) ||
            Slice.FirstRepeat+Slice.RepeatCount>Ability.Packets[Slice.PacketIndex].Repeats)
        { Error=TEXT("World timing references a packet/repeat outside the original skill."); return false; }
        Intervals.FindOrAdd(Slice.PacketIndex).Add({Slice.FirstRepeat,Slice.FirstRepeat+Slice.RepeatCount});
    }
    for (int32 Index=0;Index<Ability.Packets.Num();++Index)
    {
        auto& Ranges=Intervals.FindOrAdd(Index); Ranges.Sort([](const auto& A,const auto& B){return A.Start<B.Start;});
        int32 Cursor=0;
        for (const auto& Range:Ranges)
        { if (Range.Start!=Cursor) { Error=TEXT("World steps must cover each original repeat exactly once, without overlap."); return false; } Cursor=Range.End; }
        if (Cursor!=Ability.Packets[Index].Repeats)
        { Error=TEXT("World steps omit original skill packet repeats."); return false; }
    }
    return true;
}
bool UOGWorldAbilityDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("world_ability") || !Specification.AcceptsDefinitionId(DefinitionId))
    { Error=TEXT("A distinct World staging key requires an explicit source Identity or Version."); return false; }
    return Specification.Validate(Error);
}
void UOGWorldAbilityDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{ Super::CollectRequiredDefinitions(Out); FOGDefinitionReference Ref; Ref.System=TEXT("ability"); Ref.Id=Specification.SkillId; Out.Add(Ref); }
bool UOGWorldAbilityDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    const auto* Ability=Cast<UOGNativeCombatAbility>(Resolve(TEXT("ability"),Specification.SkillId));
    if (!Ability) { Error=TEXT("World staging needs the existing native ability, including its original mechanics."); return false; }
    return Specification.ValidatePackets(Ability->Definition,Error);
}
