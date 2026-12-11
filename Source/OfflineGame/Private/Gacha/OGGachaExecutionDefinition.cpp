#include "Gacha/OGGachaExecutionDefinition.h"
#include "World/OGStrategicRuleExecution.h"

bool UOGGachaExecutionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("gacha_execution") || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        AcceptedSourceEventTypes.IsEmpty() || BannerPriority.IsEmpty() || PullCount<1 || PullCount>10 ||
        ((PullCount!=1 && PullCount!=10) && !BatchTicketId.IsValid()) ||
        (!DesignatedVersionId.IsEmpty() && (!DesignatedVersionId.IsValid() || !BatchTicketId.IsValid() || PullCount!=1)))
    { Error=TEXT("Acquisition execution needs its original source, actual trigger and existing authored draw contract."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto& Banner:BannerPriority)
    { if (!Banner.IsValid() || Seen.Contains(Banner)) { Error=TEXT("Acquisition priorities need distinct published banner identities."); return false; } Seen.Add(Banner); }
    for (const auto& Balance:MinimumBalancesAfter)
        if (!Balance.ResourceId.IsValid() || Balance.Amount<0)
        { Error=TEXT("Retained acquisition budgets require nonnegative exact authored resource amounts."); return false; }
    return FOGStrategicRuleExecution::ValidatePredicate(RequirementsJson,Error);
}
