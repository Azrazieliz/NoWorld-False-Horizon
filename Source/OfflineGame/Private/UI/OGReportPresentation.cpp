#include "UI/OGReportPresentation.h"

#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGReportService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UI/OGUiViewModelService.h"

namespace
{
FString TextField(const FJsonObject& Object, const TCHAR* Name)
{
    FString Text;
    Object.TryGetStringField(Name, Text);
    return Text.TrimStartAndEnd();
}

FString FactText(const FString& ValueJson)
{
    TSharedPtr<FJsonValue> Value;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ValueJson), Value) || !Value) return FString();
    FString Text;
    if (Value->TryGetString(Text)) return Text.TrimStartAndEnd();
    const TSharedPtr<FJsonObject>* Object = nullptr;
    if (!Value->TryGetObject(Object) || !Object || !Object->IsValid()) return FString();
    Text = TextField(**Object, TEXT("summary"));
    if (Text.IsEmpty()) Text = TextField(**Object, TEXT("display_name"));
    if (Text.IsEmpty()) Text = TextField(**Object, TEXT("text"));
    return Text;
}

}

FString FOGReportPresentation::KnowledgeStateLabel(EOGUiKnowledgeState State)
{
    switch (State)
    {
    case EOGUiKnowledgeState::Confirmed: return TEXT("Confirmed");
    case EOGUiKnowledgeState::Estimated: return TEXT("Estimated");
    case EOGUiKnowledgeState::Rumor: return TEXT("Rumor");
    case EOGUiKnowledgeState::Outdated: return TEXT("Outdated");
    case EOGUiKnowledgeState::Contradicted: return TEXT("Contradicted");
    default: return FString();
    }
}

bool FOGReportPresentation::Read(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGReportRecord& Report,
    int64 WorldTick, bool bIncludeAnalysis, FOGReportPresentation& Out, FString& Error)
{
    Out = FOGReportPresentation();
    Error.Reset();
    if (!Ruler.IsValid() || Report.OwnerEntityId != Ruler || !Report.ReportId.IsValid() || WorldTick < 0 ||
        Report.CreatedWorldTick<0 || Report.CreatedWorldTick>WorldTick ||
        (Report.bAcknowledged && Report.AcknowledgedWorldTick<Report.CreatedWorldTick))
    {
        Error = TEXT("This report is unavailable for the current Ruler.");
        return false;
    }

    const bool bAcknowledgedAt=Report.bAcknowledged && Report.AcknowledgedWorldTick<=WorldTick;
    Out.bUrgent = !bAcknowledgedAt && Report.Priority >= FOGReportService::UrgentPriority;
    TSharedPtr<FJsonObject> Payload;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Report.PayloadJson), Payload) && Payload)
    {
        Out.Summary = TextField(*Payload, TEXT("summary"));
        if (Out.Summary.IsEmpty())
        {
            const TSharedPtr<FJsonObject>* Outcome = nullptr;
            if (Payload->TryGetObjectField(TEXT("outcome"), Outcome) && Outcome && Outcome->IsValid())
                Out.Summary = TextField(**Outcome, TEXT("summary"));
        }
    }

    FOGWorldEvent Source;
    bool bSourceFound = false;
    if (Report.SourceWorldEventId.IsValid() &&
        !Store.TryReadWorldEvent(Report.SourceWorldEventId, bSourceFound, Source, Error)) return false;
    if (bSourceFound && (Source.EventId!=Report.SourceWorldEventId ||
        Source.WorldTick<0 || Source.WorldTick>Report.CreatedWorldTick))
    {
        Error=TEXT("This report's retained source falls outside its causal history.");
        return false;
    }
    if (bSourceFound && Source.EventType == TEXT("territory.displaced"))
    {
        Out.bUrgent = false;
        if (Out.Summary.IsEmpty()) Out.Summary = TEXT("Control of a territory was displaced.");
        if (!Source.RelatedEntities.IsEmpty())
        {
            FOGTerritoryClaimRecord Claim;
            bool bFound = false;
            if (!Store.TryReadTerritoryClaim(Source.RelatedEntities[0], bFound, Claim, Error)) return false;
            if (bFound && Claim.RulerId == Ruler && Claim.TerritoryId == Source.PrimaryEntity &&
                Claim.bHasDisplacedWorldTick && Claim.DisplacedWorldTick == Source.WorldTick &&
                Claim.ControlState == TEXT("displaced") && Claim.bHasReclaimDeadline &&
                Claim.ReclaimDeadlineWorldTick >= WorldTick)
            {
                Out.DeadlineWorldTick = Claim.ReclaimDeadlineWorldTick;
                Out.bUrgent = !bAcknowledgedAt;
            }
        }
    }
    if (Out.Summary.IsEmpty())
    {
        Out.Summary = Report.Category.ToString();
        Out.Summary.ReplaceInline(TEXT("_"), TEXT(" "));
        if (Out.Summary.IsEmpty()) Out.Summary = TEXT("World report");
        else Out.Summary[0] = FChar::ToUpper(Out.Summary[0]);
    }

    if (!bIncludeAnalysis || !bSourceFound) return true;

    TArray<FOGKnowledgeFactRecord> Facts;
    if (!Store.ListKnowledgeFactsByOwner(Ruler, Facts, Error)) return false;
    for (const FOGKnowledgeFactRecord& Fact : Facts)
    {
        if (Fact.OwnerEntityId!=Ruler || (Fact.SourceEventId!=Source.EventId &&
            (!Fact.SubjectEntityId.IsValid() || (Fact.SubjectEntityId!=Source.PrimaryEntity &&
            !Source.RelatedEntities.Contains(Fact.SubjectEntityId))))) continue;
        bool Visible=false;
        if (!FOGUiViewModelService::VerifyProjectedKnowledgeFact(Store,Fact,WorldTick,Visible,Error)) return false;
        if (!Visible) continue;

        const auto Knowledge = FOGUiViewModelService::ProjectKnowledgeFact(&Fact, false);
        const FString Belief = KnowledgeStateLabel(Knowledge.KnowledgeState);
        if (Belief.IsEmpty()) continue;
        const FString Value = FactText(Knowledge.ValueJson);
        if (!Value.IsEmpty()) Out.Analysis.AddUnique(Belief + TEXT(" · ") + Value);
    }
    return true;
}
