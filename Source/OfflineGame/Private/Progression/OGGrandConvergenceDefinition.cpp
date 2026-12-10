#include "Progression/OGGrandConvergenceDefinition.h"
#include "Characters/OGCharacterGameplayDefinition.h"

namespace
{
bool Fail(FString& Error,const TCHAR* Text) { Error=Text; return false; }
bool Unique(const TArray<FOGContentId>& Ids)
{
    TSet<FOGContentId> Seen;
    for (const auto& Id:Ids)
    {
        if (!Id.IsValid() || Seen.Contains(Id)) return false;
        Seen.Add(Id);
    }
    return true;
}
bool Nodes(const TArray<FOGConvergenceRouteNode>& Values)
{
    TSet<FString> Seen;
    for (const auto& Node:Values)
    {
        const FString Key=Node.RouteId.ToString()+TEXT("|")+Node.NodeId.ToString();
        if (!Node.RouteId.IsValid() || !Node.NodeId.IsValid() || Seen.Contains(Key)) return false;
        Seen.Add(Key);
    }
    return true;
}
void Reference(const FOGContentId& Id,TArray<FOGDefinitionReference>& Out)
{
    if (!Id.IsValid()) return;
    if (Out.ContainsByPredicate([&](const auto& Ref){return Ref.System==TEXT("character") && Ref.Id==Id;})) return;
    FOGDefinitionReference Ref; Ref.System=TEXT("character"); Ref.Id=Id; Out.Add(Ref);
}
}
UOGGrandConvergenceDefinition::UOGGrandConvergenceDefinition() { System=TEXT("convergence"); }
bool UOGGrandConvergenceDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    const bool Extension=RequiredGrandVersionId.IsValid();
    const TArray<FName> Rarities={TEXT("R"),TEXT("SR"),TEXT("SSR"),TEXT("UR"),TEXT("LR"),TEXT("MR")};
    if (!ResultRarity.IsNone() && !Rarities.Contains(ResultRarity))
        return Fail(Error,TEXT("Convergence result rarity must be one of the established conventional rarities."));
    if (System!=TEXT("convergence") || !IdentityId.IsValid() || !ResultVersionId.IsValid() ||
        (!RequiredGrandVersionId.IsEmpty() && !Extension) || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        Lineages.Num()<(Extension?1:2) || ResultLevel<0 || ResultLevel>100 ||
        (!Extension && (ResultLevel==0 || ResultRarity.IsNone())) || !Nodes(ExpressedNodes))
        return Fail(Error,TEXT("Convergence requires a sourced Identity, distinct lineage set, and exact result contract."));
    TSet<FOGContentId> Seen;
    TSet<FString> RouteSignatures;
    for (const auto& L:Lineages)
    {
        if (!L.LineageId.IsValid() || Seen.Contains(L.LineageId) || L.CompletedNodes.IsEmpty() ||
            !Nodes(L.CompletedNodes) || L.RequiredReinforcementState.IsNone() ||
            (!L.RequiredVersionId.IsEmpty() && !L.RequiredVersionId.IsValid()) ||
            !Unique(L.RequiredSkills) || !Unique(L.RequiredForms))
            return Fail(Error,TEXT("A lineage needs unique identity and verifiable completed-node, reinforcement and optional skill/form requirements."));
        TArray<FString> Required;
        for (const auto& N:L.CompletedNodes) Required.Add(N.RouteId.ToString()+TEXT("|")+N.NodeId.ToString());
        Required.Sort();
        FString Signature;
        for (const auto& N:Required) Signature+=LexToString(N.Len())+TEXT(":")+N;
        if (RouteSignatures.Contains(Signature))
            return Fail(Error,TEXT("Different lineage labels cannot identify identical completed-route evidence."));
        RouteSignatures.Add(Signature); Seen.Add(L.LineageId);
    }
    Seen.Reset();
    for (const auto& R:SkillSynthesis)
    {
        if (!R.Output.IsValid() || Seen.Contains(R.Output) || R.Inputs.IsEmpty() || !Unique(R.Inputs) ||
            (R.Inputs.Contains(R.Output) && R.Inputs.Num()!=1))
            return Fail(Error,TEXT("Invalid or duplicate skill synthesis output."));
        Seen.Add(R.Output);
    }
    Seen.Reset();
    for (const auto& R:FormSynthesis)
    {
        if (!R.Output.IsValid() || !R.VersionId.IsValid() || Seen.Contains(R.Output) ||
            R.Inputs.IsEmpty() || !Unique(R.Inputs) || R.Inputs.Contains(R.Output))
            return Fail(Error,TEXT("Invalid or duplicate form synthesis output."));
        Seen.Add(R.Output);
    }
    return true;
}
void UOGGrandConvergenceDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    Reference(ResultVersionId,Out); Reference(RequiredGrandVersionId,Out);
    for (const auto& L:Lineages) Reference(L.RequiredVersionId,Out);
    for (const auto& R:FormSynthesis) Reference(R.VersionId,Out);
}
bool UOGGrandConvergenceDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!ValidateDefinition(Error)) return false;
    TArray<FOGDefinitionReference> Refs; CollectRequiredDefinitions(Refs);
    for (const auto& Ref:Refs)
        if (Ref.System==TEXT("character"))
        {
            const auto* V=Cast<UOGCharacterGameplayDefinition>(Resolve(Ref.System,Ref.Id));
            if (!V || V->IdentityId!=IdentityId || V->DefinitionId!=Ref.Id)
                return Fail(Error,TEXT("Convergence references a foreign or unavailable Version."));
        }
    const auto* Result=Cast<UOGCharacterGameplayDefinition>(Resolve(TEXT("character"),ResultVersionId));
    if (!Result) return Fail(Error,TEXT("Convergence lacks its exact result kit."));
    for (const auto& R:SkillSynthesis)
        if (!Result->Skills.ActiveSkills.Contains(R.Output) && !Result->Skills.PassiveSkills.Contains(R.Output) &&
            !Result->Skills.IsUltimate(R.Output))
            return Fail(Error,TEXT("A synthesis result must exist in the actual authored result kit."));
    return true;
}
