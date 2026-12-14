#include "Combat/OGNativeCombatField.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Engine/EngineTypes.h"

bool FOGNativeFieldVolumeWitness::Validate(FString& Error) const
{
    if (ComponentName.IsNone() || !Transform.IsValid() || Dimensions.ContainsNaN() ||
        static_cast<uint8>(Shape)>static_cast<uint8>(EOGNativeFieldShape::Capsule) ||
        ObjectChannel>=ECC_OverlapAll_Deprecated || CollisionResponses.Num()!=ECC_OverlapAll_Deprecated ||
        (Shape==EOGNativeFieldShape::Sphere && (Dimensions.X<=0 || Dimensions.Y!=0 || Dimensions.Z!=0)) ||
        (Shape==EOGNativeFieldShape::Box && Dimensions.GetMin()<=0) ||
        (Shape==EOGNativeFieldShape::Capsule && (Dimensions.X<=0 || Dimensions.Y<Dimensions.X || Dimensions.Z!=0)))
    { Error=TEXT("A retained field volume requires its actual finite native query shape and collision channels."); return false; }
    for (const auto Response:CollisionResponses) if (Response>ECR_Block)
    { Error=TEXT("A retained field volume has an invalid native collision response."); return false; }
    FString Previous;
    for (const auto& Member:Members)
    {
        const FString Key=Member.ToString();
        if (!Member.IsValid() || (!Previous.IsEmpty() && Key<=Previous))
        { Error=TEXT("A field volume witness requires distinct sorted canonical participants."); return false; }
        Previous=Key;
    }
    return true;
}
bool FOGNativeFieldVolumeWitness::MatchesQueryShape(const FOGNativeFieldVolumeWitness& Other) const
{
    return ComponentName==Other.ComponentName && Shape==Other.Shape &&
        Transform.Equals(Other.Transform) && Dimensions.Equals(Other.Dimensions) &&
        ObjectChannel==Other.ObjectChannel && CollisionResponses==Other.CollisionResponses;
}
bool FOGNativeFieldVolumeWitness::MatchesPhysicalQuery(const FOGNativeFieldVolumeWitness& Other) const
{ return MatchesQueryShape(Other) && Members==Other.Members; }

void FOGNativeCombatFieldSpecification::GetGeometryVolumes(TArray<FOGNativeFieldVolumeSpecification>& Out) const
{
    Out=GeometryVolumes;
    if (Out.IsEmpty() && !GeometryComponentName.IsNone())
    { FOGNativeFieldVolumeSpecification Volume; Volume.ComponentName=GeometryComponentName; Out.Add(Volume); }
}

bool FOGNativeCombatFieldSpecification::Validate(FString& Error) const
{
    if (!FieldId.IsValid() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || PresentationClass.IsNull() ||
        (GeometryComponentName.IsNone()==GeometryVolumes.IsEmpty()) || RelativeTransform.ContainsNaN() ||
        static_cast<uint8>(GeometryComposition)>static_cast<uint8>(EOGNativeFieldVolumeComposition::All) ||
        (GeometryVolumes.IsEmpty() && GeometryComposition!=EOGNativeFieldVolumeComposition::Any) ||
        (TurnOwnerActions!=-1 && TurnOwnerActions<=0) ||
        (WorldDurationMilliseconds!=-1 && WorldDurationMilliseconds<=0) ||
        TurnPulseIntervalOwnerActions<0 || WorldPulseIntervalMilliseconds<0 ||
        static_cast<uint8>(Recipients)>static_cast<uint8>(EOGNativeFieldRecipients::Owner) ||
        static_cast<uint8>(ProjectileSources)>static_cast<uint8>(EOGNativeFieldRecipients::Owner) ||
        (!bInterceptProjectiles && (bReturnByMaterialResponse || bClipInterceptionToComposition)) ||
        (bTransferReturnedProjectileOwnership && !bReturnByMaterialResponse) ||
        (!bInterceptProjectiles && !HasProjectileSteering() && (ProjectileSources!=EOGNativeFieldRecipients::All || !ProjectileCondition.Nodes.IsEmpty())) ||
        !FMath::IsFinite(ProjectileSteeringDegreesPerSecond) || ProjectileSteeringDegreesPerSecond<0 ||
        !ProjectileSteeringLocalDirection.IsFinite() ||
        (HasProjectileSteering()?!ProjectileSteeringLocalDirection.IsNormalized():!ProjectileSteeringLocalDirection.IsZero()) ||
        ConflictGroup.IsNone() || (OverlapPolicy!=TEXT("exclusive") && OverlapPolicy!=TEXT("additive")) ||
        !Priority.SourceRuleId.IsValid() || (bLifecycleOnly?(!StatEffects.IsEmpty() || !RuleEffects.IsEmpty()):(StatEffects.IsEmpty() && RuleEffects.IsEmpty())))
    { Error=TEXT("A field requires its real authored actor/volume, explicit clocks, recipients, mechanics and overlap authority."); return false; }
    TArray<FOGNativeFieldVolumeSpecification> Volumes; GetGeometryVolumes(Volumes);
    TSet<FName> VolumeNames; bool HasInclusion=false;
    for (const auto& Volume:Volumes)
    {
        if (Volume.ComponentName.IsNone() || VolumeNames.Contains(Volume.ComponentName))
        { Error=TEXT("Compound field geometry requires distinct exact native component names."); return false; }
        VolumeNames.Add(Volume.ComponentName); HasInclusion|=!Volume.bExclude;
    }
    if (!HasInclusion)
    { Error=TEXT("Field exclusions require an authored physical inclusion volume; no unbounded complement is inferred."); return false; }
    if (!RecipientCondition.Validate(Error) || !ProjectileCondition.Validate(Error)) return false;
    if (RecipientCondition.ContainsEffectiveFieldMembership())
    { Error=TEXT("Field recipient eligibility cannot depend on effective field membership that the same projection is resolving."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto* References:{&StatEffects,&RuleEffects}) for (const auto& Ref:*References)
    {
        if (Ref.System!=TEXT("effect") || !Ref.Id.IsValid() || Seen.Contains(Ref.Id))
        { Error=TEXT("Field mechanics require distinct exact shared effect sources."); return false; }
        Seen.Add(Ref.Id);
    }
    return true;
}

bool FOGNativeFieldInstance::ContainsPoint(const FOGNativeCombatFieldSpecification& Spec,const FVector& Point,
    bool& Inside,FString& Error,FName ContactComponent) const
{
    Inside=false;
    if (!Point.IsFinite() || Spec.FieldId!=DefinitionId || GeometryWitnesses.IsEmpty() || !ValidateGeometryWitnesses(Spec,Error))
    { if (Error.IsEmpty()) Error=TEXT("Point queries require the retained field geometry."); return false; }
    TArray<FOGNativeFieldVolumeSpecification> Volumes; Spec.GetGeometryVolumes(Volumes);
    const bool All=Spec.GeometryComposition==EOGNativeFieldVolumeComposition::All;
    bool Included=All,Excluded=false,Matched=ContactComponent.IsNone();
    for (int32 Index=0;Index<Volumes.Num();++Index)
    {
        const auto& Shape=GeometryWitnesses[Index];
        // Extents are already scaled by the native collision component.
        const FVector Local=Shape.Transform.InverseTransformPositionNoScale(Point);
        if (!Local.IsFinite()) { Error=TEXT("Field-local position is not finite."); return false; }
        const auto& D=Shape.Dimensions;
        bool Hit=false;
        if (!ContactComponent.IsNone() && Shape.ComponentName==ContactComponent && !Volumes[Index].bExclude)
        {
            // The real blocking sweep witnesses its own boundary even when
            // conversion from a physics contact to World coordinates rounds.
            Hit=true; Matched=true;
        }
        else if (Shape.Shape==EOGNativeFieldShape::Box)
            Hit=FMath::Abs(Local.X)<=D.X && FMath::Abs(Local.Y)<=D.Y && FMath::Abs(Local.Z)<=D.Z;
        else
        {
            FVector Offset=Local;
            if (Shape.Shape==EOGNativeFieldShape::Capsule)
                Offset.Z-=FMath::Clamp(Local.Z,D.X-D.Y,D.Y-D.X);
            Hit=Offset.SizeSquared()<=FMath::Square(D.X);
        }
        if (Volumes[Index].bExclude) Excluded|=Hit;
        else Included=All?(Included && Hit):(Included || Hit);
    }
    if (!Matched) { Error=TEXT("The physical contact lost its included field shape."); return false; }
    Inside=Included && !Excluded; return true;
}

bool FOGNativeFieldInstance::ValidateGeometryWitnesses(const FOGNativeCombatFieldSpecification& Specification,FString& Error) const
{
    if (GeometryWitnesses.IsEmpty() && Specification.GeometryVolumes.IsEmpty()) return true;
    TArray<FOGNativeFieldVolumeSpecification> Volumes; Specification.GetGeometryVolumes(Volumes);
    if (GeometryWitnesses.Num()!=Volumes.Num())
    { Error=TEXT("The field lost a retained native volume query from its installed composition."); return false; }
    TSet<FOGEntityId> Included,Excluded; bool First=true;
    for (int32 I=0;I<Volumes.Num();++I)
    {
        const auto& Witness=GeometryWitnesses[I]; const auto& Volume=Volumes[I];
        if (Witness.ComponentName!=Volume.ComponentName || !Witness.Validate(Error))
        { if (Error.IsEmpty()) Error=TEXT("A field query differs from its exact installed volume component."); return false; }
        if (Volume.bExclude)
        { for (const auto& Member:Witness.Members) Excluded.Add(Member); continue; }
        if (First || Specification.GeometryComposition==EOGNativeFieldVolumeComposition::Any)
        { for (const auto& Member:Witness.Members) Included.Add(Member); }
        else
        {
            for (auto It=Included.CreateIterator();It;++It)
                if (!Witness.Members.Contains(*It)) It.RemoveCurrent();
        }
        First=false;
    }
    TArray<FOGEntityId> Expected;
    for (const auto& Member:Included) if (!Excluded.Contains(Member)) Expected.Add(Member);
    Expected.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    if (First || Expected!=Members)
    { Error=TEXT("Field membership differs from its exact authored composition of physical volume observations."); return false; }
    return true;
}

bool FOGNativeFieldInstance::MatchesGeometryWitnesses(const FOGNativeFieldInstance& Other) const
{
    if (GeometryWitnesses.Num()!=Other.GeometryWitnesses.Num()) return false;
    for (int32 I=0;I<GeometryWitnesses.Num();++I)
        if (!GeometryWitnesses[I].MatchesPhysicalQuery(Other.GeometryWitnesses[I])) return false;
    return true;
}
void FOGNativeCombatFieldSpecification::CollectFieldReferences(TArray<FOGContentId>& Out) const
{ RecipientCondition.CollectFieldReferences(Out); ProjectileCondition.CollectFieldReferences(Out); }
void FOGNativeCombatFieldSpecification::CollectConditionEffectReferences(TArray<FOGContentId>& Out) const
{ RecipientCondition.CollectEffectReferences(Out); ProjectileCondition.CollectEffectReferences(Out); }
bool FOGNativeCombatFieldSpecification::RequiresCapabilities() const
{ return RecipientCondition.RequiresCapabilities() || ProjectileCondition.RequiresCapabilities(); }
bool FOGNativeCombatFieldSpecification::RequiresSpatialWitnesses() const
{ return RecipientCondition.RequiresSpatialWitnesses() || ProjectileCondition.RequiresSpatialWitnesses(); }
bool FOGNativeCombatFieldSpecification::operator==(const FOGNativeCombatFieldSpecification& Other) const
{ return StaticStruct()->CompareScriptStruct(this,&Other,0); }
bool UOGNativeCombatFieldDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=SystemId() || DefinitionId!=Specification.FieldId)
    { if (Error.IsEmpty()) Error=TEXT("A field's installed identity must match its canonical specification."); return false; }
    return Specification.Validate(Error);
}
void UOGNativeCombatFieldDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); Out.Append(Specification.StatEffects); Out.Append(Specification.RuleEffects);
    TArray<FOGContentId> Conditions; Specification.CollectConditionEffectReferences(Conditions);
    for (const auto& Id:Conditions) { FOGDefinitionReference Ref; Ref.System=TEXT("effect"); Ref.Id=Id; Out.Add(Ref); }
    TArray<FOGContentId> Fields; Specification.CollectFieldReferences(Fields);
    for (const auto& Id:Fields) { FOGDefinitionReference Ref; Ref.System=SystemId(); Ref.Id=Id; Out.Add(Ref); }
}
bool UOGNativeCombatFieldDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Resolve || !ValidateDefinition(Error)) return false;
    TArray<FOGContentId> Fields; Specification.CollectFieldReferences(Fields);
    for (const auto& Id:Fields)
    {
        const auto* Field=Cast<UOGNativeCombatFieldDefinition>(Resolve(SystemId(),Id));
        if (!Field || Field->Specification.FieldId!=Id || !Field->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("A geometric field-membership dependency requires its actual installed field definition."); return false; }
    }
    for (const auto& Ref:Specification.StatEffects)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
        if (!Effect || !Effect->ValidateDefinition(Error) || Effect->Specification.Mechanic!=EOGNativeEffectMechanic::StatModifier ||
            !Effect->Specification.FreezeOtherTurnEffectIds.IsEmpty() || !Effect->Specification.FreezeOtherWorldEffectIds.IsEmpty())
        { if (Error.IsEmpty()) Error=TEXT("Field stat sources require the existing shared stat modifier executor."); return false; }
    }
    for (const auto& Ref:Specification.RuleEffects)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
        if (!Effect || !Effect->ValidateDefinition(Error) || !Effect->ValidateResolvedReferences(Resolve,Error) ||
            Effect->Specification.Mechanic!=EOGNativeEffectMechanic::RuleModifier ||
            !Effect->Specification.FreezeOtherTurnEffectIds.IsEmpty() || !Effect->Specification.FreezeOtherWorldEffectIds.IsEmpty())
        { if (Error.IsEmpty()) Error=TEXT("A contextual field rule requires exact Authority clauses without a second status lifetime."); return false; }
    }
    return true;
}

bool FOGNativeCombatFieldSpecification::ApplyProjectileSteering(const FVector& DirectionRate,double DeltaSeconds,FVector& Velocity,FString& Error)
{
    if (!DirectionRate.IsFinite() || !Velocity.IsFinite() || !FMath::IsFinite(DeltaSeconds) || DeltaSeconds<0)
    { Error=TEXT("Field steering requires finite native motion and elapsed time."); return false; }
    const double Rate=DirectionRate.Size(), Speed=Velocity.Size();
    if (!FMath::IsFinite(Rate) || !FMath::IsFinite(Speed))
    { Error=TEXT("Field steering exceeds representable native geometry."); return false; }
    if (Rate==0 || Speed==0 || DeltaSeconds==0) return true;
    const FVector Current=Velocity/Speed, Desired=DirectionRate/Rate;
    const FQuat Rotation=FQuat::FindBetweenNormals(Current,Desired);
    const double Angle=Rotation.GetAngle(), Allowed=FMath::DegreesToRadians(Rate)*DeltaSeconds;
    if (!FMath::IsFinite(Angle) || !FMath::IsFinite(Allowed))
    { Error=TEXT("Field steering exceeds representable native angular motion."); return false; }
    if (Angle<=UE_DOUBLE_SMALL_NUMBER) return true;
    const FVector Next=FQuat::Slerp(FQuat::Identity,Rotation,FMath::Min(Allowed/Angle,1.0)).RotateVector(Current).GetSafeNormal()*Speed;
    if (!Next.IsFinite() || Next.IsNearlyZero() && !Velocity.IsNearlyZero())
    { Error=TEXT("Field steering could not retain the incoming speed."); return false; }
    Velocity=Next; return true;
}
