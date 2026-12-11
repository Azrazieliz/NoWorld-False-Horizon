#include "World/OGFactionDiplomacyPolicy.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Persistence/OGSQLiteWorldStore.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDiplomacyKnowledgePolicyTest,
    "OfflineGame.Strategy.Diplomacy.AuthoredResponsesReadOnlyResponderKnowledge",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDiplomacyKnowledgePolicyTest::RunTest(const FString&)
{
    const FString Directory=FPaths::ProjectSavedDir()/TEXT("Automation")/FGuid::NewGuid().ToString();
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    FString Error;
    if (!Store.Open(Directory/TEXT("diplomacy-knowledge.db"),Error)) return false;
    FOGFactionRecord Requester,Responder;
    Requester.FactionId=FOGEntityId::NewId(); Responder.FactionId=FOGEntityId::NewId();
    if (!Store.UpsertFaction(Requester,0,Error) || !Store.UpsertFaction(Responder,0,Error)) return false;

    auto* Policy=NewObject<UOGFactionDiplomacyPolicy>();
    Policy->DefinitionId=FOGContentId(TEXT("test:faction.knowledge_policy"));
    Policy->OriginalSourceReference=TEXT("Neutral native test of responder knowledge");
    Policy->RespondingFactionId=Responder.FactionId;
    FOGFactionProposalRule Informed,Fallback;
    Informed.RuleId=TEXT("informed"); Informed.bAccept=true; Informed.Reply=FText::FromString(TEXT("Evidence arrived."));
    Fallback.RuleId=TEXT("fallback"); Fallback.Reply=FText::FromString(TEXT("Evidence is not known."));
    FOGFactionProposalKnowledge Requirement;
    Requirement.FactKey=TEXT("test.diplomacy.claim");
    Requirement.RequiredBelief=TEXT("confirmed");
    Requirement.ExactValueJson=TEXT("true");
    Informed.Knowledge={Requirement}; Policy->Rules={Informed,Fallback};

    FOGKnowledgeFactRecord Fact;
    Fact.OwnerEntityId=Requester.FactionId; Fact.SubjectEntityId=Requester.FactionId;
    Fact.FactKey=Requirement.FactKey; Fact.ValueJson=TEXT("true");
    Fact.BeliefState=TEXT("confirmed"); Fact.LearnedWorldTick=1; Fact.UpdatedWorldTick=1;
    if (!Store.UpsertKnowledgeFact(Fact,Error)) return false;
    const FOGFactionProposalRule* Decision=nullptr;
    if (!TestTrue(TEXT("Requester knowledge does not inform responder"),
        Policy->Decide(Store,EOGFactionProposal::Alliance,Requester,Responder,Decision,Error,1) &&
        Decision && !Decision->bAccept)) return false;

    FOGWorldEvent Report;
    Report.EventId=FOGEntityId::NewId(); Report.EventType=TEXT("test.diplomacy_report");
    Report.PrimaryEntity=Responder.FactionId; Report.RelatedEntities={Requester.FactionId}; Report.WorldTick=2;
    if (!Store.AppendWorldEvent(Report,Error)) return false;
    Fact.OwnerEntityId=Responder.FactionId; Fact.SourceEventId=Report.EventId;
    Fact.LearnedWorldTick=Fact.UpdatedWorldTick=2;
    Fact.bHasEvidenceWorldTick=true; Fact.EvidenceWorldTick=2;
    if (!Store.UpsertKnowledgeFact(Fact,Error)) return false;
    TestTrue(TEXT("Future report is not read as present knowledge"),
        Policy->Decide(Store,EOGFactionProposal::Alliance,Requester,Responder,Decision,Error,1) &&
        Decision && !Decision->bAccept);
    return TestTrue(TEXT("Current confirmed responder evidence selects the authored reply"),
        Policy->Decide(Store,EOGFactionProposal::Alliance,Requester,Responder,Decision,Error,2) &&
        Decision && Decision->bAccept);
}
#endif
