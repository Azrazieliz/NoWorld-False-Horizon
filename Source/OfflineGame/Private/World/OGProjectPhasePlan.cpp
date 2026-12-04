#include "World/OGProjectPhasePlan.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
constexpr const TCHAR* PlanField = TEXT("conditional_phase_v1");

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
}

bool FOGProjectPhasePlan::IsConfigured() const
{
    return bOptional || !RequiredEarlierPhases.IsEmpty() || !MinimumBalances.IsEmpty() ||
        !Consumes.IsEmpty() || !Produces.IsEmpty() || !RequiredFacilityOrders.IsEmpty() || !RequiredAssignmentRoles.IsEmpty();
}

bool FOGProjectPhasePlan::Validate(FString& Error) const
{
    if (!ValidIds(RequiredEarlierPhases) || !ValidIds(RequiredFacilityOrders) || !ValidIds(RequiredAssignmentRoles))
    {
        Error = TEXT("A Project phase requires valid, distinct predecessor, facility and assignment identities.");
        return false;
    }
    if (!ValidAmounts(MinimumBalances) || !ValidAmounts(Consumes) || !ValidAmounts(Produces))
    {
        Error = TEXT("Project phase resource requirements and outputs need positive amounts and distinct resource IDs.");
        return false;
    }
    return true;
}

void FOGProjectPhasePlan::WriteTo(FJsonObject& Payload) const
{
    if (!IsConfigured()) return;
    auto Plan = MakeShared<FJsonObject>();
    Plan->SetBoolField(TEXT("optional"), bOptional);
    WriteIds(*Plan, TEXT("earlier_phases"), RequiredEarlierPhases);
    WriteIds(*Plan, TEXT("facility_orders"), RequiredFacilityOrders);
    WriteIds(*Plan, TEXT("assignment_roles"), RequiredAssignmentRoles);
    WriteAmounts(*Plan, TEXT("minimum_balances"), MinimumBalances);
    WriteAmounts(*Plan, TEXT("consumes"), Consumes);
    WriteAmounts(*Plan, TEXT("produces"), Produces);
    Payload.SetObjectField(PlanField, Plan);
}

bool FOGProjectPhasePlan::ReadFrom(const FString& Payload, FOGProjectPhasePlan& Out, FString& Error)
{
    Out = FOGProjectPhasePlan();
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload), Root) || !Root)
    {
        if (!Payload.Contains(PlanField)) return true;
        Error = TEXT("The saved Project phase plan could not be decoded.");
        return false;
    }
    if (!Root->HasField(PlanField)) return true;
    const TSharedPtr<FJsonObject>* Plan = nullptr;
    if (!Root->TryGetObjectField(PlanField, Plan) || !Plan || !Plan->IsValid() ||
        !(*Plan)->TryGetBoolField(TEXT("optional"), Out.bOptional) ||
        !ReadIds(**Plan, TEXT("earlier_phases"), Out.RequiredEarlierPhases) ||
        !ReadIds(**Plan, TEXT("facility_orders"), Out.RequiredFacilityOrders, true) ||
        !ReadIds(**Plan, TEXT("assignment_roles"), Out.RequiredAssignmentRoles, true) ||
        !ReadAmounts(**Plan, TEXT("minimum_balances"), Out.MinimumBalances) ||
        !ReadAmounts(**Plan, TEXT("consumes"), Out.Consumes) ||
        !ReadAmounts(**Plan, TEXT("produces"), Out.Produces))
    {
        Error = TEXT("The saved Project phase plan is incomplete.");
        return false;
    }
    return Out.Validate(Error);
}
