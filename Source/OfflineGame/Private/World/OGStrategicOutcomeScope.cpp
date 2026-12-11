#include "World/OGStrategicOutcomeScope.h"

#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGTerritoryControlService.h"

bool FOGStrategicOutcomeScope::ResolveArray(const FString& Json, const FOGStrategicRuleContext& Context,
    TArray<TSharedPtr<FJsonValue>>& Out, FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out))
    { Error = TEXT("Strategic consequences require an authored outcome array."); return false; }
    for (const auto& Value : Out)
    {
        auto Object = Value.IsValid() ? Value->AsObject() : nullptr;
        if (!Object) { Error = TEXT("A strategic outcome must be an object."); return false; }
        for (auto& Field : Object->Values)
        {
            FString Binding;
            if (Field.Value->TryGetString(Binding) && Binding.StartsWith(TEXT("$")))
            {
                const auto Id = FOGStrategicRuleExecution::ResolveEntity(Binding.Mid(1), Context);
                if (!Id.IsValid()) { Error = TEXT("An authored consequence has an unresolved canonical binding."); return false; }
                Field.Value = MakeShared<FJsonValueString>(Id.ToString());
            }
            else if (Field.Value->Type == EJson::Array)
            {
                auto Items = Field.Value->AsArray();
                for (auto& Item : Items)
                    if (Item->TryGetString(Binding) && Binding.StartsWith(TEXT("$")))
                    {
                        const auto Id = FOGStrategicRuleExecution::ResolveEntity(Binding.Mid(1), Context);
                        if (!Id.IsValid()) { Error = TEXT("An authored consequence list has an unresolved identity."); return false; }
                        Item = MakeShared<FJsonValueString>(Id.ToString());
                    }
                Field.Value = MakeShared<FJsonValueArray>(Items);
            }
        }
    }
    return true;
}

bool FOGStrategicOutcomeScope::HasDestructiveOutcome(const FString& Json, bool& Destructive, FString& Error)
{
    Destructive = false;
    TArray<TSharedPtr<FJsonValue>> Rows;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Rows))
    { Error = TEXT("Unreadable strategic consequence array."); return false; }
    for (const auto& Row : Rows)
    {
        auto Object = Row.IsValid() ? Row->AsObject() : nullptr; FString Operation;
        if (!Object || !Object->TryGetStringField(TEXT("operation"), Operation))
        { Error = TEXT("Strategic consequences need explicit operations."); return false; }
        Destructive |= Operation == TEXT("damage") || Operation == TEXT("destroy") || Operation == TEXT("capture") ||
            Operation == TEXT("suppress") || Operation == TEXT("displace") || Operation == TEXT("transfer") ||
            Operation == TEXT("neutralize") || Operation == TEXT("contest");
        const TArray<TSharedPtr<FJsonValue>>* Displaced = nullptr;
        if (Object->TryGetArrayField(TEXT("displaced_claim_ids"), Displaced) && Displaced && !Displaced->IsEmpty()) Destructive = true;
    }
    return true;
}

bool FOGStrategicOutcomeScope::CollectSovereigns(IOGWorldStore& Store,
    const TArray<TSharedPtr<FJsonValue>>& Outcomes, int64 Tick, TSet<FOGEntityId>& Out, FString& Error)
{
    for (const auto& Row : Outcomes)
    {
        const auto Object = Row->AsObject(); FString Id;
        if (!Object) return false;
        if (Object->TryGetStringField(TEXT("territory_id"), Id))
        {
            FOGEntityId Territory;
            if (!FGuid::Parse(Id, Territory.Value) || !Territory.IsValid()) return false;
            FOGTerritoryEffectiveControlResult Control;
            if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Territory, Tick, Control, Error)) return false;
            for (const auto& Ruler : Control.EffectiveRulerIds) Out.Add(Ruler);
        }
        if (Object->TryGetStringField(TEXT("facility_id"), Id))
        {
            FOGEntityId Facility;
            if (!FGuid::Parse(Id, Facility.Value)) return false;
            bool Found = false; FName Kind; FString Json; int64 Revision = 0;
            if (!Store.TryReadEntity(Facility, Found, Kind, Json, Revision, Error)) return false;
            TSharedPtr<FJsonObject> Entity; const TSharedPtr<FJsonObject>* Physical = nullptr;
            if (Found && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Entity) && Entity &&
                Entity->TryGetObjectField(TEXT("physical_state"), Physical) && Physical &&
                (*Physical)->TryGetStringField(TEXT("controller_ruler_id"), Id))
            { FOGEntityId Controller; if (FGuid::Parse(Id, Controller.Value) && Controller.IsValid()) Out.Add(Controller); }
        }
    }
    return true;
}
