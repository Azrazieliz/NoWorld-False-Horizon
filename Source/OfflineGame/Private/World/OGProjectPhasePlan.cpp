#include "World/OGProjectPhasePlan.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
constexpr const TCHAR* PlanField = TEXT("conditional_phase_v1");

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
        !Consumes.IsEmpty() || !Produces.IsEmpty();
}

bool FOGProjectPhasePlan::Validate(FString& Error) const
{
    TSet<FOGContentId> Seen;
    for (const FOGContentId& Phase : RequiredEarlierPhases)
    {
        if (!Phase.IsValid() || Seen.Contains(Phase))
        {
            Error = TEXT("A Project phase requires distinct earlier phase IDs.");
            return false;
        }
        Seen.Add(Phase);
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
    TArray<TSharedPtr<FJsonValue>> Earlier;
    for (const FOGContentId& Phase : RequiredEarlierPhases)
        Earlier.Add(MakeShared<FJsonValueString>(Phase.ToString()));
    Plan->SetArrayField(TEXT("earlier_phases"), MoveTemp(Earlier));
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
    const TArray<TSharedPtr<FJsonValue>>* Earlier = nullptr;
    if (!Root->TryGetObjectField(PlanField, Plan) || !Plan || !Plan->IsValid() ||
        !(*Plan)->TryGetBoolField(TEXT("optional"), Out.bOptional) ||
        !(*Plan)->TryGetArrayField(TEXT("earlier_phases"), Earlier) ||
        !ReadAmounts(**Plan, TEXT("minimum_balances"), Out.MinimumBalances) ||
        !ReadAmounts(**Plan, TEXT("consumes"), Out.Consumes) ||
        !ReadAmounts(**Plan, TEXT("produces"), Out.Produces))
    {
        Error = TEXT("The saved Project phase plan is incomplete.");
        return false;
    }
    for (const auto& Entry : *Earlier)
    {
        FString Name;
        if (!Entry || !Entry->TryGetString(Name))
        {
            Error = TEXT("The saved Project predecessor is invalid.");
            return false;
        }
        Out.RequiredEarlierPhases.Add(FOGContentId(MoveTemp(Name)));
    }
    return Out.Validate(Error);
}
