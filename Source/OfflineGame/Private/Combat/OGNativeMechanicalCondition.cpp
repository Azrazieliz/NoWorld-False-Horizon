#include "Combat/OGNativeMechanicalCondition.h"
#include "World/OGStrategicRuleExecution.h"

bool FOGNativeSpatialEndpoint::Validate(FString& Error) const
{
    if (Point==EOGNativeSpatialPoint::Unspecified || static_cast<uint8>(Point)>static_cast<uint8>(EOGNativeSpatialPoint::Socket) ||
        (Point==EOGNativeSpatialPoint::ActorOrigin?!ComponentName.IsNone():ComponentName.IsNone()) ||
        (Point==EOGNativeSpatialPoint::Socket?SocketName.IsNone():!SocketName.IsNone()))
    { Error=TEXT("A spatial endpoint requires an explicit actual body origin, unique component or existing component socket."); return false; }
    return true;
}
bool FOGNativeSpatialCondition::Validate(bool LineOfSight,FString& Error) const
{
    if (!Source.Validate(Error) || !Target.Validate(Error)) return false;
    if (!FMath::IsFinite(DistanceCentimeters) || DistanceCentimeters<0 ||
        (LineOfSight?(DistanceCentimeters!=0 || static_cast<uint8>(VisibilityChannel.GetValue())>=static_cast<uint8>(ECC_MAX)):
            (VisibilityChannel!=ECC_MAX || bTraceComplex)))
    { Error=TEXT("Spatial conditions require authored finite distance or explicit native line-of-sight collision policy in their own scope."); return false; }
    return true;
}
bool FOGNativeConsequenceCondition::Validate(FString& Error) const
{
    if (Kind==EOGNativeConsequenceKind::Unspecified ||
        static_cast<uint8>(Kind)>static_cast<uint8>(EOGNativeConsequenceKind::CanonicalOperation) ||
        static_cast<uint8>(Source)>static_cast<uint8>(EOGNativeConsequenceSource::AnyParticipant) || LookbackEvents<0 ||
        (bRequireCanonicalReceipt && Kind!=EOGNativeConsequenceKind::CanonicalOperation))
    { Error=TEXT("Prior consequences require an exact executable journal outcome, source relation and authored history scope."); return false; }
    return true;
}
bool FOGNativeConditionNode::operator==(const FOGNativeConditionNode& V) const
{
    return Kind==V.Kind && Subject==V.Subject && Children==V.Children && Comparison==V.Comparison &&
        Amount==V.Amount && IntegerAmount==V.IntegerAmount && ContentId==V.ContentId && Capability==V.Capability &&
        CanonicalPredicateJson==V.CanonicalPredicateJson && Spatial==V.Spatial &&
        FieldMembership==V.FieldMembership && FieldOwner==V.FieldOwner && Consequence==V.Consequence;
}
bool FOGNativeMechanicalCondition::Validate(FString& Error) const
{
    for (int32 Index=0;Index<Nodes.Num();++Index)
    {
        const auto& N=Nodes[Index];
        if (static_cast<uint8>(N.Kind)>static_cast<uint8>(EOGNativeConditionKind::PriorCombatConsequence) ||
            static_cast<uint8>(N.Subject)>static_cast<uint8>(EOGNativeConditionSubject::Target) ||
            static_cast<uint8>(N.Comparison)>static_cast<uint8>(EOGNativeConditionComparison::AtLeast))
        { Error=TEXT("Mechanical condition has an unsupported typed predicate."); return false; }
        const bool Composite=N.Kind==EOGNativeConditionKind::All || N.Kind==EOGNativeConditionKind::Any || N.Kind==EOGNativeConditionKind::Not;
        if (Composite ? (N.Children.IsEmpty() || (N.Kind==EOGNativeConditionKind::Not && N.Children.Num()!=1)) : !N.Children.IsEmpty())
        { Error=TEXT("A condition branch must have its exact nonempty child structure."); return false; }
        TSet<int32> Seen;
        for (const int32 Child:N.Children)
        {
            if (Child<0 || Child>=Index || Seen.Contains(Child))
            { Error=TEXT("Condition children must be distinct earlier nodes; cycles are not executable content."); return false; }
            Seen.Add(Child);
        }
        const bool Field=N.Kind==EOGNativeConditionKind::FieldMembership;
        const bool Spatial=N.Kind==EOGNativeConditionKind::SpatialDistance || N.Kind==EOGNativeConditionKind::SpatialLineOfSight;
        const bool Typed=N.Kind==EOGNativeConditionKind::Resource || N.Kind==EOGNativeConditionKind::ExactEffectStacks || N.Kind==EOGNativeConditionKind::CompletedSkill || Field || N.Kind==EOGNativeConditionKind::PriorCombatConsequence;
        if ((Typed && !N.ContentId.IsValid()) || (!Typed && !N.ContentId.IsEmpty()) ||
            (N.Kind==EOGNativeConditionKind::Capability ? N.Capability.IsNone() : !N.Capability.IsNone()) ||
            !N.Amount.HasValidExactEncoding() || N.Amount.GetSign()<0 ||
            (N.Kind!=EOGNativeConditionKind::NominalHp && !N.Amount.IsZero()) || N.IntegerAmount<0 ||
            (N.Kind==EOGNativeConditionKind::NominalHpRatio && N.IntegerAmount>10000))
        { Error=TEXT("Mechanical predicate needs exact typed authority and a nonnegative authored threshold."); return false; }
        if (N.Kind==EOGNativeConditionKind::PriorCombatConsequence)
        { if (!N.Consequence.Validate(Error)) return false; }
        else if (!N.Consequence.IsEmpty())
        { Error=TEXT("Only a prior consequence predicate can carry a journal outcome scope."); return false; }
        if (N.Kind==EOGNativeConditionKind::CanonicalRequirement)
        { if (!FOGStrategicRuleExecution::ValidatePredicate(N.CanonicalPredicateJson,Error)) return false; }
        else if (!N.CanonicalPredicateJson.IsEmpty())
        { Error=TEXT("Only a canonical requirement may carry a canonical predicate."); return false; }
        if (Spatial)
        { if (!N.Spatial.Validate(N.Kind==EOGNativeConditionKind::SpatialLineOfSight,Error)) return false; }
        else if (!N.Spatial.IsEmpty())
        { Error=TEXT("Only a spatial predicate may carry native endpoint or collision queries."); return false; }
        if (static_cast<uint8>(N.FieldMembership)>static_cast<uint8>(EOGNativeFieldMembership::EffectiveRecipients) ||
            static_cast<uint8>(N.FieldOwner)>static_cast<uint8>(EOGNativeFieldOwnerScope::Target) ||
            (Field?N.FieldMembership==EOGNativeFieldMembership::Unspecified:
                (N.FieldMembership!=EOGNativeFieldMembership::Unspecified || N.FieldOwner!=EOGNativeFieldOwnerScope::Any)))
        { Error=TEXT("Field membership requires explicit geometric or resolved-recipient semantics and an authored owner scope."); return false; }
    }
    return true;
}
bool FOGNativeMechanicalCondition::RequiresCapabilities() const
{ return Nodes.ContainsByPredicate([](const auto& N){return N.Kind==EOGNativeConditionKind::Capability;}); }
bool FOGNativeMechanicalCondition::RequiresSpatialWitnesses() const
{ return Nodes.ContainsByPredicate([](const auto& N)
    { return N.Kind==EOGNativeConditionKind::SpatialDistance || N.Kind==EOGNativeConditionKind::SpatialLineOfSight; }); }
bool FOGNativeMechanicalCondition::ContainsEffectiveFieldMembership() const
{ return Nodes.ContainsByPredicate([](const auto& N)
    { return N.Kind==EOGNativeConditionKind::FieldMembership && N.FieldMembership==EOGNativeFieldMembership::EffectiveRecipients; }); }
void FOGNativeMechanicalCondition::CollectEffectReferences(TArray<FOGContentId>& Out) const
{
    for (const auto& N:Nodes) if (N.Kind==EOGNativeConditionKind::ExactEffectStacks) Out.AddUnique(N.ContentId);
}
void FOGNativeMechanicalCondition::CollectFieldReferences(TArray<FOGContentId>& Out) const
{
    for (const auto& N:Nodes) if (N.Kind==EOGNativeConditionKind::FieldMembership) Out.AddUnique(N.ContentId);
}
