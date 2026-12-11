#include "Combat/OGNativeMechanicalCondition.h"
#include "World/OGStrategicRuleExecution.h"

bool FOGNativeConditionNode::operator==(const FOGNativeConditionNode& V) const
{
    return Kind==V.Kind && Subject==V.Subject && Children==V.Children && Comparison==V.Comparison &&
        Amount==V.Amount && IntegerAmount==V.IntegerAmount && ContentId==V.ContentId && Capability==V.Capability &&
        CanonicalPredicateJson==V.CanonicalPredicateJson;
}
bool FOGNativeMechanicalCondition::Validate(FString& Error) const
{
    for (int32 Index=0;Index<Nodes.Num();++Index)
    {
        const auto& N=Nodes[Index];
        if (static_cast<uint8>(N.Kind)>static_cast<uint8>(EOGNativeConditionKind::CanonicalRequirement) ||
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
        const bool Typed=N.Kind==EOGNativeConditionKind::Resource || N.Kind==EOGNativeConditionKind::ExactEffectStacks || N.Kind==EOGNativeConditionKind::CompletedSkill;
        if ((Typed && !N.ContentId.IsValid()) || (!Typed && !N.ContentId.IsEmpty()) ||
            (N.Kind==EOGNativeConditionKind::Capability ? N.Capability.IsNone() : !N.Capability.IsNone()) ||
            !N.Amount.HasValidExactEncoding() || N.Amount.GetSign()<0 ||
            (N.Kind!=EOGNativeConditionKind::NominalHp && !N.Amount.IsZero()) || N.IntegerAmount<0 ||
            (N.Kind==EOGNativeConditionKind::NominalHpRatio && N.IntegerAmount>10000))
        { Error=TEXT("Mechanical predicate needs exact typed authority and a nonnegative authored threshold."); return false; }
        if (N.Kind==EOGNativeConditionKind::CanonicalRequirement)
        { if (!FOGStrategicRuleExecution::ValidatePredicate(N.CanonicalPredicateJson,Error)) return false; }
        else if (!N.CanonicalPredicateJson.IsEmpty())
        { Error=TEXT("Only a canonical requirement may carry a canonical predicate."); return false; }
    }
    return true;
}
bool FOGNativeMechanicalCondition::RequiresCapabilities() const
{ return Nodes.ContainsByPredicate([](const auto& N){return N.Kind==EOGNativeConditionKind::Capability;}); }
void FOGNativeMechanicalCondition::CollectEffectReferences(TArray<FOGContentId>& Out) const
{
    for (const auto& N:Nodes) if (N.Kind==EOGNativeConditionKind::ExactEffectStacks) Out.AddUnique(N.ContentId);
}
