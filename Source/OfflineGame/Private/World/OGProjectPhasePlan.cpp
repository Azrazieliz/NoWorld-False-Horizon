#include "World/OGProjectPhasePlan.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"

namespace
{
constexpr const TCHAR* PlanFieldV1 = TEXT("conditional_phase_v1");
constexpr const TCHAR* PlanFieldV2 = TEXT("conditional_phase_v2");

bool ReadExactEntityId(const FString& Value, FOGEntityId& Out)
{
    FGuid Guid;
    if (!FGuid::ParseExact(Value, EGuidFormats::DigitsWithHyphens, Guid) || !Guid.IsValid()) return false;
    Out = FOGEntityId(Guid);
    return Out.ToString().Equals(Value, ESearchCase::CaseSensitive);
}

bool ReadFacilityAuthority(const FJsonObject& Plan, FOGProjectPhasePlan& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (!Plan.TryGetArrayField(TEXT("operational_facility_ids"), Rows) || !Rows) return false;
    for (const auto& Row : *Rows)
    {
        FString Value; FOGEntityId Id;
        if (!Row || Row->Type != EJson::String || !Row->TryGetString(Value) || !ReadExactEntityId(Value, Id)) return false;
        Out.RequiredOperationalFacilities.Add(Id);
    }
    if (!Plan.HasField(TEXT("facility_change"))) return true;
    const TSharedPtr<FJsonObject>* Change = nullptr;
    FString Operation, Id;
    if (!Plan.TryGetObjectField(TEXT("facility_change"), Change) || !Change || !Change->IsValid() ||
        !(*Change)->HasTypedField<EJson::String>(TEXT("operation")) ||
        !(*Change)->TryGetStringField(TEXT("operation"), Operation) ||
        !(*Change)->HasTypedField<EJson::String>(TEXT("facility_id")) ||
        !(*Change)->TryGetStringField(TEXT("facility_id"), Id) ||
        !ReadExactEntityId(Id, Out.FacilityChange.FacilityId) ||
        !(*Change)->HasTypedField<EJson::String>(TEXT("facility_type_id")) ||
        !(*Change)->TryGetStringField(TEXT("facility_type_id"), Out.FacilityChange.FacilityTypeId.Value)) return false;
    if (Operation.Equals(TEXT("commission"), ESearchCase::CaseSensitive)) Out.FacilityChange.Operation = EOGProjectFacilityChange::Commission;
    else if (Operation.Equals(TEXT("withdraw"), ESearchCase::CaseSensitive)) Out.FacilityChange.Operation = EOGProjectFacilityChange::Withdraw;
    else if (Operation.Equals(TEXT("restore"), ESearchCase::CaseSensitive)) Out.FacilityChange.Operation = EOGProjectFacilityChange::Restore;
    else return false;
    return true;
}

bool ValidIds(const TArray<FOGContentId>& Ids)
{
    TSet<FOGContentId> Seen;
    for (const FOGContentId& Id : Ids)
    {
        if (!Id.IsValid() || Seen.Contains(Id)) return false;
        Seen.Add(Id);
    }
    return true;
}

void WriteIds(FJsonObject& Object, const TCHAR* Name, const TArray<FOGContentId>& Ids)
{
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const FOGContentId& Id : Ids) Rows.Add(MakeShared<FJsonValueString>(Id.ToString()));
    Object.SetArrayField(Name, MoveTemp(Rows));
}

bool ReadIds(const FJsonObject& Object, const TCHAR* Name, TArray<FOGContentId>& Out, bool bOptional = false)
{
    if (bOptional && !Object.HasField(Name)) return true;
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (!Object.TryGetArrayField(Name, Rows)) return false;
    for (const auto& Entry : *Rows)
    {
        FString Value;
        if (!Entry || !Entry->TryGetString(Value)) return false;
        Out.Add(FOGContentId(MoveTemp(Value)));
    }
    return true;
}

bool ValidAmounts(const TArray<FOGProjectResourceCost>& Amounts)
{
    TSet<FOGContentId> Seen;
    for (const auto& Row : Amounts)
    {
        if (!Row.ResourceId.IsValid() || Row.Amount <= 0 || Seen.Contains(Row.ResourceId)) return false;
        Seen.Add(Row.ResourceId);
    }
    return true;
}

void WriteAmounts(FJsonObject& Object, const TCHAR* Name, const TArray<FOGProjectResourceCost>& Amounts)
{
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Entry : Amounts)
    {
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("resource_id"), Entry.ResourceId.ToString());
        Row->SetStringField(TEXT("amount_exact"), LexToString(Entry.Amount));
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Object.SetArrayField(Name, MoveTemp(Rows));
}

bool ReadAmounts(const FJsonObject& Object, const TCHAR* Name, TArray<FOGProjectResourceCost>& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (!Object.TryGetArrayField(Name, Rows)) return false;
    for (const auto& Entry : *Rows)
    {
        const TSharedPtr<FJsonObject>* Row = nullptr;
        FString Exact;
        FOGProjectResourceCost Amount;
        if (!Entry || !Entry->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !(*Row)->TryGetStringField(TEXT("resource_id"), Amount.ResourceId.Value) ||
            !(*Row)->TryGetStringField(TEXT("amount_exact"), Exact) ||
            !LexTryParseString(Amount.Amount, *Exact) || Exact != LexToString(Amount.Amount))
            return false;
        Out.Add(MoveTemp(Amount));
    }
    return true;
}
bool ReadRestoration(const FJsonObject& Plan, FOGEcologyRestorationPlan& Out)
{
    if (!Plan.HasField(TEXT("ecology_restoration"))) return true;
    const TSharedPtr<FJsonObject>* Source = nullptr;
    FString Cause;
    if (!Plan.TryGetObjectField(TEXT("ecology_restoration"), Source) || !Source || !Source->IsValid() ||
        !(*Source)->TryGetStringField(TEXT("cause"), Cause) ||
        !(*Source)->TryGetStringField(TEXT("destination_source_id"), Out.DestinationSourceId) ||
        !(*Source)->TryGetStringField(TEXT("donor_source_id"), Out.DonorSourceId)) return false;
    if (Cause == TEXT("migration")) Out.Cause = EOGEcologyRestorationCause::Migration;
    else if (Cause == TEXT("reproduction")) Out.Cause = EOGEcologyRestorationCause::Reproduction;
    else if (Cause == TEXT("preserved_stock")) Out.Cause = EOGEcologyRestorationCause::PreservedStock;
    else return false;
    return true;
}

bool ReadTraining(const FJsonObject& Plan, FOGProjectTrainingPlan& Out)
{
    if (!Plan.HasField(TEXT("training"))) return true;
    const TSharedPtr<FJsonObject>* Row = nullptr;
    FString Exact;
    if (!Plan.TryGetObjectField(TEXT("training"), Row) || !Row || !Row->IsValid() ||
        !(*Row)->TryGetStringField(TEXT("learner_role_id"), Out.LearnerRoleId.Value) ||
        !(*Row)->TryGetStringField(TEXT("skill_id"), Out.SkillId.Value) ||
        !ReadIds(**Row, TEXT("required_learner_skills"), Out.RequiredLearnerSkills) ||
        !(*Row)->TryGetStringField(TEXT("minimum_assignment_ticks_exact"), Exact) ||
        !LexTryParseString(Out.MinimumAssignmentWorldTicks, *Exact) ||
        Exact != LexToString(Out.MinimumAssignmentWorldTicks) ||
        !Out.LearnerRoleId.IsValid() || !Out.SkillId.IsValid()) return false;
    return true;
}
}

const TCHAR* FOGEcologyRestorationPlan::CauseId() const
{
    switch (Cause)
    {
    case EOGEcologyRestorationCause::Migration: return TEXT("migration");
    case EOGEcologyRestorationCause::Reproduction: return TEXT("reproduction");
    case EOGEcologyRestorationCause::PreservedStock: return TEXT("preserved_stock");
    default: return TEXT("");
    }
}

const TCHAR* FOGEcologyRestorationPlan::ReviewText() const
{
    switch (Cause)
    {
    case EOGEcologyRestorationCause::Migration: return TEXT("Restore the surveyed site by moving a living population from a secured source.");
    case EOGEcologyRestorationCause::Reproduction: return TEXT("Restore the surveyed site from a living population at a secured source.");
    case EOGEcologyRestorationCause::PreservedStock: return TEXT("Restore the surveyed site using viable preserved stock.");
    default: return TEXT("");
    }
}

const TCHAR* FOGProjectFacilityPlan::OperationId() const
{
    switch (Operation)
    {
    case EOGProjectFacilityChange::Commission: return TEXT("commission");
    case EOGProjectFacilityChange::Withdraw: return TEXT("withdraw");
    case EOGProjectFacilityChange::Restore: return TEXT("restore");
    default: return TEXT("");
    }
}

bool FOGProjectPhasePlan::IsConfigured() const
{
    return bOptional || !RequiredEarlierPhases.IsEmpty() || !MinimumBalances.IsEmpty() ||
        !Consumes.IsEmpty() || !Produces.IsEmpty() || !RequiredFacilityOrders.IsEmpty() || !RequiredAssignmentRoles.IsEmpty() || EcologyRestoration.IsConfigured() || Training.IsConfigured() || HasFacilityAuthority() ||
        !RequirementsJson.IsEmpty() || !InterruptedWhenJson.IsEmpty() || TerritorialOutcomesJson != TEXT("[]");
}

bool FOGProjectPhasePlan::Validate(FString& Error) const
{
    if ((!RequirementsJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(RequirementsJson, Error)) ||
        (!InterruptedWhenJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(InterruptedWhenJson, Error))) return false;
    TArray<TSharedPtr<FJsonValue>> Territorial;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(TerritorialOutcomesJson), Territorial))
    { Error = TEXT("Project territorial consequences require an authored outcome array."); return false; }
    if (!ValidIds(RequiredEarlierPhases) || !ValidIds(RequiredFacilityOrders) || !ValidIds(RequiredAssignmentRoles) || !ValidIds(ExclusiveAssignmentRoles))
    {
        Error = TEXT("A Project phase requires valid, distinct predecessor, facility and assignment identities.");
        return false;
    }
    TSet<FOGEntityId> Facilities;
    for (const auto& Role : ExclusiveAssignmentRoles)
        if (!RequiredAssignmentRoles.Contains(Role))
        { Error = TEXT("An exclusive Project duty must be one of its actual required roles."); return false; }
    bool Destructive = false;
    if (!FOGStrategicOutcomeScope::HasDestructiveOutcome(TerritorialOutcomesJson, Destructive, Error) ||
        RequestedIrreversibleLossBps < 0 || RequestedIrreversibleLossBps > 10000 ||
        MaximumOfflineLossBps < 0 || MaximumOfflineLossBps > 10000 || (Destructive && RequestedIrreversibleLossBps == 0))
    { Error = TEXT("Destructive Project consequences require their authored offline loss assessment."); return false; }
    for (const auto& Id : RequiredOperationalFacilities)
    {
        if (!Id.IsValid() || Facilities.Contains(Id))
        { Error = TEXT("Operational facility requirements need distinct exact entity identities."); return false; }
        Facilities.Add(Id);
    }
    if (FacilityChange.IsConfigured() ?
        (!FacilityChange.FacilityId.IsValid() || !FacilityChange.FacilityTypeId.IsValid() ||
         FString(FacilityChange.OperationId()).IsEmpty() ||
         (FacilityChange.Operation != EOGProjectFacilityChange::Withdraw && Facilities.Contains(FacilityChange.FacilityId))) :
        (FacilityChange.FacilityId.IsValid() || !FacilityChange.FacilityTypeId.Value.IsEmpty()))
    { Error = TEXT("A facility change needs an exact facility, type and compatible authored operation."); return false; }
    if (!ValidAmounts(MinimumBalances) || !ValidAmounts(Consumes) || !ValidAmounts(Produces))
    {
        Error = TEXT("Project phase resource requirements and outputs need positive amounts and distinct resource IDs.");
        return false;
    }
    if (Training.IsConfigured() &&
        (!Training.SkillId.IsValid() || !Training.LearnerRoleId.IsValid() ||
         !RequiredAssignmentRoles.Contains(Training.LearnerRoleId) ||
         !ValidIds(Training.RequiredLearnerSkills) || Training.MinimumAssignmentWorldTicks < 0))
    {
        Error = TEXT("Training requires an exact skill, an authored learner role, distinct prerequisite skills and a nonnegative assignment duration.");
        return false;
    }
    const auto& Restoration = EcologyRestoration;
    bool bValidRestoration = false;
    switch (Restoration.Cause)
    {
    case EOGEcologyRestorationCause::None:
        bValidRestoration = Restoration.DestinationSourceId.IsEmpty() && Restoration.DonorSourceId.IsEmpty();
        break;
    case EOGEcologyRestorationCause::Migration:
    case EOGEcologyRestorationCause::Reproduction:
        bValidRestoration = !Restoration.DestinationSourceId.IsEmpty() && !Restoration.DonorSourceId.IsEmpty() &&
            Restoration.DonorSourceId != Restoration.DestinationSourceId;
        break;
    case EOGEcologyRestorationCause::PreservedStock:
        bValidRestoration = !Restoration.DestinationSourceId.IsEmpty() && Restoration.DonorSourceId.IsEmpty() && !Consumes.IsEmpty();
        break;
    }
    if (!bValidRestoration)
    {
        Error = TEXT("A restoration phase requires a destination and either a different living source or viable stock to consume.");
        return false;
    }
    return true;
}

void FOGProjectPhasePlan::WriteTo(FJsonObject& Payload) const
{
    if (!IsConfigured()) return;
    auto Plan = MakeShared<FJsonObject>();
    Plan->SetBoolField(TEXT("optional"), bOptional);
    Plan->SetNumberField(TEXT("requested_loss_bps"), RequestedIrreversibleLossBps);
    Plan->SetNumberField(TEXT("maximum_loss_bps"), MaximumOfflineLossBps);
    Plan->SetBoolField(TEXT("protected_collapse"), bProtectedCatastrophicOutcome);
    if (!RequirementsJson.IsEmpty()) Plan->SetStringField(TEXT("requirements_json"), RequirementsJson);
    if (!InterruptedWhenJson.IsEmpty()) Plan->SetStringField(TEXT("interrupted_when_json"), InterruptedWhenJson);
    if (TerritorialOutcomesJson != TEXT("[]")) Plan->SetStringField(TEXT("territorial_outcomes_json"), TerritorialOutcomesJson);
    WriteIds(*Plan, TEXT("earlier_phases"), RequiredEarlierPhases);
    WriteIds(*Plan, TEXT("facility_orders"), RequiredFacilityOrders);
    WriteIds(*Plan, TEXT("assignment_roles"), RequiredAssignmentRoles);
    WriteIds(*Plan, TEXT("exclusive_assignment_roles"), ExclusiveAssignmentRoles);
    WriteAmounts(*Plan, TEXT("minimum_balances"), MinimumBalances);
    WriteAmounts(*Plan, TEXT("consumes"), Consumes);
    WriteAmounts(*Plan, TEXT("produces"), Produces);
    if (EcologyRestoration.IsConfigured())
    {
        auto Source = MakeShared<FJsonObject>();
        Source->SetStringField(TEXT("cause"), EcologyRestoration.CauseId());
        Source->SetStringField(TEXT("destination_source_id"), EcologyRestoration.DestinationSourceId);
        Source->SetStringField(TEXT("donor_source_id"), EcologyRestoration.DonorSourceId);
        Plan->SetObjectField(TEXT("ecology_restoration"), Source);
    }
    if (Training.IsConfigured())
    {
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("learner_role_id"), Training.LearnerRoleId.ToString());
        Row->SetStringField(TEXT("skill_id"), Training.SkillId.ToString());
        WriteIds(*Row, TEXT("required_learner_skills"), Training.RequiredLearnerSkills);
        Row->SetStringField(TEXT("minimum_assignment_ticks_exact"), LexToString(Training.MinimumAssignmentWorldTicks));
        Plan->SetObjectField(TEXT("training"), Row);
    }
    if (HasFacilityAuthority())
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& Id : RequiredOperationalFacilities) Rows.Add(MakeShared<FJsonValueString>(Id.ToString()));
        Plan->SetArrayField(TEXT("operational_facility_ids"), MoveTemp(Rows));
        if (FacilityChange.IsConfigured())
        {
            auto Change = MakeShared<FJsonObject>();
            Change->SetStringField(TEXT("operation"), FacilityChange.OperationId());
            Change->SetStringField(TEXT("facility_id"), FacilityChange.FacilityId.ToString());
            Change->SetStringField(TEXT("facility_type_id"), FacilityChange.FacilityTypeId.ToString());
            Plan->SetObjectField(TEXT("facility_change"), Change);
        }
    }
    Payload.SetObjectField(HasFacilityAuthority() ? PlanFieldV2 : PlanFieldV1, Plan);
}

bool FOGProjectPhasePlan::ReadFrom(const FString& Payload, FOGProjectPhasePlan& Out, FString& Error)
{
    Out = FOGProjectPhasePlan();
    if (Payload.TrimStartAndEnd().IsEmpty()) return true; // An omitted legacy plan was timing-only.
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload), Root) || !Root)
    {
        Error = TEXT("The saved Project phase plan could not be decoded.");
        return false;
    }
    const bool bV2 = Root->HasField(PlanFieldV2);
    const TCHAR* PlanField = bV2 ? PlanFieldV2 : PlanFieldV1;
    for (const auto& Field : Root->Values)
    {
        if (Field.Key.StartsWith(TEXT("conditional_phase_"), ESearchCase::IgnoreCase) && !Field.Key.Equals(PlanField, ESearchCase::CaseSensitive))
        {
            Error = TEXT("The saved Project phase needs a supported authored plan version.");
            return false;
        }
    }
    if (!Root->HasField(PlanField)) return true;
    const TSharedPtr<FJsonObject>* Plan = nullptr;
    if (!Root->TryGetObjectField(PlanField, Plan) || !Plan || !Plan->IsValid() ||
        !(*Plan)->TryGetBoolField(TEXT("optional"), Out.bOptional) ||
        !ReadIds(**Plan, TEXT("earlier_phases"), Out.RequiredEarlierPhases) ||
        !ReadIds(**Plan, TEXT("facility_orders"), Out.RequiredFacilityOrders, true) ||
        !ReadIds(**Plan, TEXT("assignment_roles"), Out.RequiredAssignmentRoles, true) ||
        !ReadIds(**Plan, TEXT("exclusive_assignment_roles"), Out.ExclusiveAssignmentRoles, true) ||
        !ReadAmounts(**Plan, TEXT("minimum_balances"), Out.MinimumBalances) ||
        !ReadAmounts(**Plan, TEXT("consumes"), Out.Consumes) ||
        !ReadAmounts(**Plan, TEXT("produces"), Out.Produces) ||
        !ReadRestoration(**Plan, Out.EcologyRestoration) || !ReadTraining(**Plan, Out.Training) ||
        (bV2 ? !ReadFacilityAuthority(**Plan, Out) || !Out.HasFacilityAuthority() :
         ((*Plan)->HasField(TEXT("operational_facility_ids")) || (*Plan)->HasField(TEXT("facility_change")))))
    {
        Error = TEXT("The saved Project phase plan is incomplete.");
        return false;
    }
    for (const auto& Field : {TPair<const TCHAR*, FString*>(TEXT("requirements_json"), &Out.RequirementsJson),
         TPair<const TCHAR*, FString*>(TEXT("interrupted_when_json"), &Out.InterruptedWhenJson),
         TPair<const TCHAR*, FString*>(TEXT("territorial_outcomes_json"), &Out.TerritorialOutcomesJson)})
        if ((*Plan)->HasField(Field.Key) && !(*Plan)->TryGetStringField(Field.Key, *Field.Value))
        { Error = TEXT("Project phase has an unreadable strategic execution contract."); return false; }
    if (((*Plan)->HasField(TEXT("requested_loss_bps")) && !(*Plan)->TryGetNumberField(TEXT("requested_loss_bps"), Out.RequestedIrreversibleLossBps)) ||
        ((*Plan)->HasField(TEXT("maximum_loss_bps")) && !(*Plan)->TryGetNumberField(TEXT("maximum_loss_bps"), Out.MaximumOfflineLossBps)) ||
        ((*Plan)->HasField(TEXT("protected_collapse")) && !(*Plan)->TryGetBoolField(TEXT("protected_collapse"), Out.bProtectedCatastrophicOutcome)))
    { Error = TEXT("Project phase has an unreadable consequence governor policy."); return false; }
    return Out.Validate(Error);
}
