#include "World/OGItemDurabilityState.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool FOGItemDurabilityState::Read(const FString& Json,FOGItemDurabilityState& Out,FString& Error,
    TSharedPtr<FJsonObject>* Document)
{
    Error.Reset(); Out=FOGItemDurabilityState();
    if (Document) Document->Reset();
    TSharedPtr<FJsonObject> Root;
    FOGItemDurabilityState Candidate;
    double Number=10000;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root)
    { Error=TEXT("Canonical item condition is not a JSON object."); return false; }
    if (const auto* Value=Root->Values.Find(TEXT("condition_bps")))
    {
        if (!Value->IsValid() || (*Value)->Type!=EJson::Number ||
            !Root->TryGetNumberField(TEXT("condition_bps"),Number) ||
            !FMath::IsFinite(Number) || Number<0 || Number>10000 ||
            static_cast<int32>(Number)!=Number)
        { Error=TEXT("Canonical item condition must be integral basis points."); return false; }
    }
    if (const auto* Value=Root->Values.Find(TEXT("broken")))
    {
        if (!Value->IsValid() || (*Value)->Type!=EJson::Boolean ||
            !Root->TryGetBoolField(TEXT("broken"),Candidate.bBroken))
        { Error=TEXT("Canonical item breakage flag is malformed."); return false; }
    }
    Candidate.ConditionBps=static_cast<int32>(Number);
    Candidate.bBroken=Candidate.bBroken || Candidate.ConditionBps==0;
    Out=Candidate;
    if (Document) *Document=MoveTemp(Root);
    return true;
}
