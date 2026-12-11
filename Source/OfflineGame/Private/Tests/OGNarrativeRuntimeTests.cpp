#include "Narrative/OGNarrativeService.h"
#include "World/OGSharedWorldStateService.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Persistence/OGSQLiteWorldStore.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Narrative/OGNarrativeKnowledge.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
// Explicitly synthetic test-only content; never installed story or canon.
FString FixtureJson()
{
    return TEXT(R"JSON({"schema":"noworld.narrative.v1","quests":[{
      "quest_id":"test:quest.fixture","display_name":"TEST ONLY quest","description":"Synthetic fixture",
      "objectives":[{"objective_id":"test:objective.fixture","display_name":"TEST ONLY objective","event_type":"test.narrative.evidence","subject":"ruler","required_count":2}],
      "accept_effects":{"costs":[{"resource_id":"test:resource.fixture","display_name":"TEST ONLY resource","amount":"3"}]},
      "completion_effects":{"rewards":[{"resource_id":"test:resource.fixture","display_name":"TEST ONLY resource","amount":"7"}]}
    }],"dialogues":[{
      "dialogue_id":"test:dialogue.fixture","display_name":"TEST ONLY dialogue",
      "subject":{"entity_kind":"test_npc","actor_id":"test:actor.fixture","state_equals":{"life_state":"alive"}},
      "entry_node_id":"test:node.entry","nodes":[
        {"node_id":"test:node.entry","text":"TEST ONLY prompt","choices":[
          {"choice_id":"test:choice.left","text":"TEST ONLY left","next_node_id":"test:node.end","effects":{"branch_locks":[{"branch_id":"test:branch.fixture","value_id":"test:value.left"}]}},
          {"choice_id":"test:choice.right","text":"TEST ONLY right","next_node_id":"test:node.end","effects":{"branch_locks":[{"branch_id":"test:branch.fixture","value_id":"test:value.right"}]}}
        ]},
        {"node_id":"test:node.end","text":"TEST ONLY end","terminal":true,"choices":[]}
      ]
    }]})JSON");
}

struct FFixture
{
    FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation/Narrative"), FGuid::NewGuid().ToString());
    FString Path = FPaths::Combine(Directory, TEXT("world.db"));
    FOGSQLiteWorldStore Store;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    FOGContentId QuestId{TEXT("test:quest.fixture")};
    FOGContentId DialogueId{TEXT("test:dialogue.fixture")};
    FOGContentId ResourceId{TEXT("test:resource.fixture")};
    ~FFixture() { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory, false, true); }
    bool Open(FString& Error)
    {
        IFileManager::Get().MakeDirectory(*Directory, true);
        if (!Store.Open(Path, Error) || !FOGNarrativeCatalog::Parse(FixtureJson(), Catalog, Error)) return false;
        Context.RulerId = FOGEntityId::NewId(); Context.SubjectId = FOGEntityId::NewId(); Context.LocationId = FOGEntityId::NewId();
        FOGLocationRecord Location; Location.LocationId = Context.LocationId; Location.Kind = FName(TEXT("test_location"));
        if (!Store.UpsertEntity(Context.RulerId, FName(TEXT("ruler")), 0, TEXT("{}"), Error) ||
            !SetSubject(TEXT("alive"), Error) || !Store.UpsertLocation(Location, 0, Error)) return false;
        for (const auto& Id : {Context.RulerId, Context.SubjectId})
        {
            FOGWorldPresenceRecord Presence; Presence.EntityId = Id; Presence.LocationId = Context.LocationId;
            if (!Store.UpsertWorldPresence(Presence, Error)) return false;
        }
        return Store.SetResourceBalance(Context.RulerId, ResourceId, 10, Error);
    }
    bool SetSubject(const TCHAR* Life, FString& Error)
    {
        return Store.UpsertEntity(Context.SubjectId, FName(TEXT("test_npc")), 0,
            FString::Printf(TEXT("{\"narrative_actor_id\":\"test:actor.fixture\",\"life_state\":\"%s\"}"), Life), Error);
    }
    FOGNarrativeCommand Command(EOGNarrativeCommand Kind) const
    {
        FOGNarrativeCommand C; C.Context = Context; C.Kind = Kind;
        C.ContentId = Kind == EOGNarrativeCommand::StartDialogue || Kind == EOGNarrativeCommand::ChooseDialogue ? DialogueId : QuestId;
        return C;
    }
    bool Execute(const FOGNarrativeCommand& C, int64 Tick, FString& Error)
    {
        FOGNarrativeService Service(Store); FOGNarrativePreview Preview; bool Already = false;
        return Service.Preview(Catalog, C, Tick, Preview, Error) && Preview.bCanApply &&
            Service.Apply(Catalog, C, Preview.ConfirmationToken, FOGEntityId::NewId(), Tick, Already, Error);
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeDiscoveryPromotionTest,
    "OfflineGame.Narrative.Codex.LaterConfirmedObservationRefinesRumor",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeDiscoveryPromotionTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!F.Open(Error)) return false;
    FOGNarrativeDiscovery Rumor;
    Rumor.EntryId=FOGContentId(TEXT("noworld:recipe.test_preparation"));
    Rumor.Category=TEXT("items"); Rumor.DisplayName=TEXT("Fixture preparation");
    Rumor.Summary=TEXT("Someone proposed a technique.");
    Rumor.BeliefState=TEXT("rumor"); Rumor.ConfidenceBps=3000;
    auto Confirmed=Rumor;
    Confirmed.Summary=TEXT("A verified teacher demonstrated the technique.");
    Confirmed.BeliefState=TEXT("confirmed"); Confirmed.ConfidenceBps=10000;
    auto LaterQuest=F.Catalog.Quests[0];
    LaterQuest.QuestId=FOGContentId(TEXT("test:quest.later_rumor"));
    LaterQuest.Objectives[0].ObjectiveId=FOGContentId(TEXT("test:objective.later_rumor"));
    LaterQuest.AcceptEffects.Costs.Reset();
    LaterQuest.AcceptEffects.Discoveries.Add(Rumor);
    F.Catalog.Quests.Add(LaterQuest);
    F.Catalog.Quests[0].AcceptEffects.Discoveries.Add(Rumor);
    F.Catalog.Dialogues[0].Nodes[0].Choices[0].Effects.Discoveries.Add(Confirmed);
    if (!F.Execute(F.Command(EOGNarrativeCommand::AcceptQuest),1,Error) ||
        !F.Execute(F.Command(EOGNarrativeCommand::StartDialogue),1,Error)) return false;
    FOGKnowledgeFactRecord Prior, Result;
    bool Found=false;
    if (!TestTrue(TEXT("First canonical report remains a rumor"),
        OGNarrative::ReadDiscoveryFact(F.Store,F.Context.RulerId,Rumor.EntryId,Found,Prior,Error) &&
        Found && Prior.BeliefState==TEXT("rumor"))) return false;
    auto Choice=F.Command(EOGNarrativeCommand::ChooseDialogue);
    Choice.ChoiceId=F.Catalog.Dialogues[0].Nodes[0].Choices[0].ChoiceId;
    if (!F.Execute(Choice,2,Error)) return false;
    if (!TestTrue(TEXT("Actual stronger evidence promotes belief but preserves first discovery"),
        OGNarrative::ReadDiscoveryFact(F.Store,F.Context.RulerId,Rumor.EntryId,Found,Result,Error) &&
        Found && Result.BeliefState==TEXT("confirmed") && Result.LearnedWorldTick==1 &&
        Result.UpdatedWorldTick==2 && Result.SourceEventId!=Prior.SourceEventId)) return false;
    const auto Proof=Result.SourceEventId;
    auto Later=F.Command(EOGNarrativeCommand::AcceptQuest);
    Later.ContentId=LaterQuest.QuestId;
    if (!F.Execute(Later,3,Error)) return false;
    return TestTrue(TEXT("Later weaker report changes neither truth label nor proof"),
        OGNarrative::ReadDiscoveryFact(F.Store,F.Context.RulerId,Rumor.EntryId,Found,Result,Error) &&
        Found && Result.BeliefState==TEXT("confirmed") && Result.SourceEventId==Proof);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeQuestGuidanceTest,
    "OfflineGame.Narrative.Quest.GuidanceOnlyNamesLocatedSite",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeQuestGuidanceTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!F.Open(Error)) return false;
    auto& Quest=F.Catalog.Quests[0];
    Quest.Guidance.ExactLocationId=F.Context.LocationId;
    Quest.Guidance.ExactLocationLabel=TEXT("Fixture exact place");
    Quest.Guidance.Clue=TEXT("Fixture search clue");
    if (!F.Execute(F.Command(EOGNarrativeCommand::AcceptQuest),1,Error)) return false;
    FOGNarrativeService Narrative(F.Store);
    FOGSharedWorldStateService Knowledge(F.Store);
    FString Text; FOGEntityId Exact;
    if (!Knowledge.RecordLocationDiscovery(F.Context.RulerId,F.Context.LocationId,
            EOGLocationKnowledgeLevel::Rumored,1,Error)) return false;
    if (!TestTrue(TEXT("Rumor provides clue but never the exact site"),
        Narrative.ReadQuestGuidance(Quest,F.Context.RulerId,1,Text,Exact,Error) &&
        Text==Quest.Guidance.Clue && !Exact.IsValid())) return false;
    if (!Knowledge.RecordLocationDiscovery(F.Context.RulerId,F.Context.LocationId,
            EOGLocationKnowledgeLevel::Located,2,Error)) return false;
    TestTrue(TEXT("Later location evidence cannot disclose the earlier site"),
        Narrative.ReadQuestGuidance(Quest,F.Context.RulerId,1,Text,Exact,Error) &&
        Text==Quest.Guidance.Clue && !Exact.IsValid());
    return TestTrue(TEXT("Exact current knowledge discloses authored label and canonical Location"),
        Narrative.ReadQuestGuidance(Quest,F.Context.RulerId,2,Text,Exact,Error) &&
        Text==Quest.Guidance.ExactLocationLabel && Exact==F.Context.LocationId);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeWorldResolvedQuestTest,
    "OfflineGame.Narrative.Quest.IndependentWorldResolutionDoesNotAwardPlayer",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeWorldResolvedQuestTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!F.Open(Error)) return false;
    auto& Quest=F.Catalog.Quests[0];
    Quest.ExpirationEvent.EventType=TEXT("test.quest.world_resolved");
    Quest.bWorldResolvesOnExpiration=true;
    if (!F.Execute(F.Command(EOGNarrativeCommand::AcceptQuest),1,Error)) return false;
    FOGWorldEvent Cause;
    Cause.EventId=FOGEntityId::NewId(); Cause.EventType=Quest.ExpirationEvent.EventType;
    Cause.PrimaryEntity=F.Context.RulerId; Cause.WorldTick=2;
    if (!F.Store.AppendWorldEvent(Cause,Error)) return false;
    FOGNarrativeService Narrative(F.Store);
    FOGNarrativeQuestState State;
    bool Missed=false;
    if (!TestTrue(TEXT("World cause produces distinct terminal status"),
        Narrative.ReconcileQuestLifecycle(Quest,F.Context.RulerId,2,State,Missed,Error) &&
        State.bResolvedByWorld && !State.bCompleted && !State.bFailed && !Missed)) return false;
    bool Found=false; int64 Balance=0;
    TestTrue(TEXT("No player completion reward is fabricated"),
        F.Store.TryReadResourceBalance(F.Context.RulerId,F.ResourceId,Found,Balance,Error) && Found && Balance==7);
    return TestTrue(TEXT("Typed terminal result recovers from its exact cause"),
        Narrative.ReadQuest(F.Context.RulerId,F.QuestId,State,Error) && State.bResolvedByWorld);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeExactWorldOutcomeTest,
    "OfflineGame.Narrative.Quest.SameEventTypeDifferentOutcomeCannotCreditObjective",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeExactWorldOutcomeTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!F.Open(Error)) return false;
    auto& Objective=F.Catalog.Quests[0].Objectives[0];
    Objective.Event.PayloadStringEquals.Add(TEXT("outcome"),TEXT("rescued"));
    Objective.Event.bRequirePrimarySubject=true;
    if (!F.Execute(F.Command(EOGNarrativeCommand::AcceptQuest),1,Error)) return false;
    FOGWorldEvent Failure;
    Failure.EventId=FOGEntityId::NewId(); Failure.EventType=Objective.Event.EventType;
    Failure.PrimaryEntity=F.Context.RulerId; Failure.WorldTick=2;
    Failure.PayloadJson=TEXT("{\"outcome\":\"abandoned\"}");
    auto Success=Failure;
    Success.EventId=FOGEntityId::NewId(); Success.PayloadJson=TEXT("{\"outcome\":\"rescued\"}");
    if (!F.Store.AppendWorldEvent(Failure,Error) || !F.Store.AppendWorldEvent(Success,Error)) return false;
    auto Advance=F.Command(EOGNarrativeCommand::AdvanceQuest);
    auto Related=Success;
    Related.EventId=FOGEntityId::NewId(); Related.PrimaryEntity=F.Context.SubjectId;
    Related.RelatedEntities={F.Context.RulerId};
    if (!F.Store.AppendWorldEvent(Related,Error)) return false;
    Advance.EvidenceEventIds={Failure.EventId,Related.EventId,Success.EventId};
    if (!F.Execute(Advance,2,Error)) return false;
    FOGNarrativeQuestState State;
    if (!FOGNarrativeService(F.Store).ReadQuest(F.Context.RulerId,F.QuestId,State,Error)) return false;
    const auto* Credits=State.CreditedEvents.Find(Objective.ObjectiveId);
    return TestTrue(TEXT("Only actual qualifying World outcome was credited"),
        Credits && Credits->Num()==1 && (*Credits)[0]==Success.EventId);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeLanguageConditionTest,
    "OfflineGame.Narrative.Dialogue.AuthorLanguageUsesExactInteractorAndChannel",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeLanguageConditionTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!F.Open(Error)) return false;
    FOGNarrativeLanguageCondition Language;
    Language.LanguageId=FOGContentId(TEXT("test:language.fixture"));
    Language.bWritten=true; Language.MinimumProficiencyBps=5000;
    F.Catalog.Dialogues[0].Conditions.RequiredLanguages.Add(Language);
    const auto Start=F.Command(EOGNarrativeCommand::StartDialogue);
    FOGNarrativeService Narrative(F.Store);
    FOGNarrativePreview Quote;
    if (!TestTrue(TEXT("Catalog access alone cannot invent literacy"),
        Narrative.Preview(F.Catalog,Start,1,Quote,Error) && !Quote.bCanApply)) return false;
    FOGEntityLanguageRecord Evidence;
    Evidence.EntityId=F.Context.RulerId; Evidence.LanguageId=Language.LanguageId;
    Evidence.SpokenProficiencyBps=10000; Evidence.WrittenProficiencyBps=2000;
    Evidence.bHasObservedWorldTick=true; Evidence.ObservedWorldTick=1;
    if (!F.Store.UpsertEntityLanguage(Evidence,Error)) return false;
    TestTrue(TEXT("Speech does not substitute for writing"),
        Narrative.Preview(F.Catalog,Start,1,Quote,Error) && !Quote.bCanApply);
    Evidence.ObservedWorldTick=2; Evidence.WrittenProficiencyBps=7000;
    if (!F.Store.UpsertEntityLanguage(Evidence,Error)) return false;
    TestTrue(TEXT("A later language observation cannot establish an earlier conversation"),
        Narrative.Preview(F.Catalog,Start,1,Quote,Error) && !Quote.bCanApply);
    return TestTrue(TEXT("The actual authored requirement admits established literacy"),
        Narrative.Preview(F.Catalog,Start,2,Quote,Error) && Quote.bCanApply);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeLanguageTeachingTest,
    "OfflineGame.Narrative.Dialogue.AuthoredTeachingRaisesOnlyItsOwnedLanguageChannel",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeLanguageTeachingTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!F.Open(Error)) return false;
    FOGNarrativeLanguageTeaching Lesson;
    Lesson.LanguageId=FOGContentId(TEXT("test:language.taught"));
    Lesson.AuthoredSpokenBps=7000; Lesson.AuthoredWrittenBps=1000;
    auto& Choice=F.Catalog.Dialogues[0].Nodes[0].Choices[0];
    Choice.Effects.LanguageTeaching.Add(Lesson);
    FOGEntityLanguageRecord Prior;
    Prior.EntityId=F.Context.RulerId; Prior.LanguageId=Lesson.LanguageId;
    Prior.WrittenProficiencyBps=5000;
    if (!F.Store.UpsertEntityLanguage(Prior,Error) ||
        !F.Execute(F.Command(EOGNarrativeCommand::StartDialogue),1,Error)) return false;
    auto Selection=F.Command(EOGNarrativeCommand::ChooseDialogue);
    Selection.ChoiceId=Choice.ChoiceId;
    if (!F.Execute(Selection,2,Error)) return false;
    TArray<FOGEntityLanguageRecord> Retained;
    if (!F.Store.ListEntityLanguages(F.Context.RulerId,Retained,Error) || Retained.Num()!=1) return false;
    if (!TestTrue(TEXT("Actual lesson improves speech without erasing literacy and retains provenance"),
        Retained[0].SpokenProficiencyBps==7000 && Retained[0].WrittenProficiencyBps==5000 &&
        Retained[0].bHasObservedWorldTick && Retained[0].ObservedWorldTick==2 &&
        Retained[0].StateJson.Contains(TEXT("language_teaching_event_id")))) return false;
    FOGNarrativeLanguageCondition Need;
    Need.LanguageId=Lesson.LanguageId; Need.MinimumProficiencyBps=7000;
    F.Catalog.Quests[0].Conditions.RequiredLanguages.Add(Need);
    FOGNarrativeService Narrative(F.Store); FOGNarrativePreview Quote;
    const auto Accept=F.Command(EOGNarrativeCommand::AcceptQuest);
    if (!TestTrue(TEXT("The actual lesson unlocks an authored quest condition"),
        Narrative.Preview(F.Catalog,Accept,2,Quote,Error) && Quote.bCanApply)) return false;
    // Simulate a recovered projection with the genuine receipt pointer but an unearned value.
    Retained[0].SpokenProficiencyBps=9000;
    if (!F.Store.UpsertEntityLanguage(Retained[0],Error)) return false;
    return TestTrue(TEXT("A mismatched lesson projection cannot unlock the authored quest"),
        Narrative.Preview(F.Catalog,Accept,2,Quote,Error) && !Quote.bCanApply);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeCatalogContractTest,
    "OfflineGame.Narrative.Catalog.StrictTypedContract",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeCatalogContractTest::RunTest(const FString&)
{
    FOGNarrativeCatalog C; FString Error;
    TestTrue(TEXT("Synthetic authored catalog parses"), FOGNarrativeCatalog::Parse(FixtureJson(), C, Error));
    TestTrue(TEXT("Empty approved content is valid"), FOGNarrativeCatalog::Parse(
        TEXT("{\"schema\":\"noworld.narrative.v1\",\"quests\":[],\"dialogues\":[]}"), C, Error));
    for (const TCHAR* Bad : {TEXT("0"), TEXT("-1"), TEXT("01"), TEXT("1e3"), TEXT("9223372036854775808")})
        TestFalse(TEXT("Resource amount must be exact positive int64 decimal string"),
            FOGNarrativeCatalog::Parse(FixtureJson().Replace(TEXT("\"amount\":\"3\""),
                *FString::Printf(TEXT("\"amount\":\"%s\""), Bad)), C, Error));
    TestFalse(TEXT("Duplicate JSON member rejected"), FOGNarrativeCatalog::Parse(
        FixtureJson().Replace(TEXT("\"required_count\":2"), TEXT("\"required_count\":2,\"required_count\":3")), C, Error));
    TestFalse(TEXT("Rumor confidence is not a condition"), FOGNarrativeCatalog::Parse(
        FixtureJson().Replace(TEXT("\"subject\":\"ruler\""), TEXT("\"subject\":\"ruler\",\"minimum_confidence_bps\":1")), C, Error));
    TestFalse(TEXT("Dialogue loops cannot farm rewards"), FOGNarrativeCatalog::Parse(
        FixtureJson().Replace(TEXT("\"terminal\":true,\"choices\":[]"),
            TEXT("\"terminal\":false,\"choices\":[{\"choice_id\":\"test:choice.loop\",\"text\":\"TEST ONLY loop\",\"next_node_id\":\"test:node.entry\"}]")), C, Error));
    TestTrue(TEXT("Reachable loop fails specifically on cycle validation"), Error.Contains(TEXT("cycles")));
    TestFalse(TEXT("Generic NPC kind alone cannot authorize dialogue"), FOGNarrativeCatalog::Parse(
        FixtureJson().Replace(TEXT("\"actor_id\":\"test:actor.fixture\","), TEXT("")), C, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeQuestExpirationAsOfTest,
    "OfflineGame.Narrative.Quest.ExpirationUsesEffectiveWorldHistory",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeQuestExpirationAsOfTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!F.Open(Error)) return false;
    FOGNarrativeService Service(F.Store);
    auto Quest=F.Catalog.Quests[0];
    Quest.ExpirationEvent.EventType=TEXT("test.quest.closing_world_event");
    Quest.ExpirationEvent.bSubjectIsRuler=true;
    FOGWorldEvent Closing;
    Closing.EventType=Quest.ExpirationEvent.EventType;
    Closing.PrimaryEntity=F.Context.RulerId;
    Closing.EventId=FOGEntityId::NewId();
    Closing.WorldTick=130;
    if (!F.Store.AppendWorldEvent(Closing,Error)) return false;
    bool Expired=true;
    TestTrue(TEXT("A genuine future close does not hide a currently open opportunity"),
        Service.ReadQuestExpiration(Quest,F.Context.RulerId,F.Context.SubjectId,5,Expired,Error) && !Expired);
    Closing.EventId=FOGEntityId::NewId();
    Closing.WorldTick=7;
    if (!F.Store.AppendWorldEvent(Closing,Error)) return false;
    TestTrue(TEXT("An effective older closure is not masked by the more recent future event"),
        Service.ReadQuestExpiration(Quest,F.Context.RulerId,F.Context.SubjectId,7,Expired,Error) && Expired);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeQuestPersistenceTest,
    "OfflineGame.Narrative.Quest.CanonicalEvidenceRestartAndIdempotency",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeQuestPersistenceTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!TestTrue(TEXT("Open SQLite fixture"), F.Open(Error))) { AddError(Error); return false; }
    FOGNarrativeService Service(F.Store);
    FOGWorldEvent BeforeAcceptance; BeforeAcceptance.EventId = FOGEntityId::NewId();
    BeforeAcceptance.EventType = FName(TEXT("test.narrative.evidence")); BeforeAcceptance.PrimaryEntity = F.Context.RulerId; BeforeAcceptance.WorldTick = 5;
    TestTrue(TEXT("Canonical same-tick event existed before acceptance"), F.Store.AppendWorldEvent(BeforeAcceptance,Error));
    TestTrue(TEXT("Accept authored quest and debit its cost"), F.Execute(F.Command(EOGNarrativeCommand::AcceptQuest), 5, Error));
    FOGKnowledgeFactRecord Rumor; Rumor.OwnerEntityId = F.Context.RulerId; Rumor.SubjectEntityId = F.Context.SubjectId;
    Rumor.FactKey = FName(TEXT("test.narrative.evidence")); Rumor.ValueJson = TEXT("true");
    TestTrue(TEXT("Persist subjective rumor"), F.Store.UpsertKnowledgeFact(Rumor, Error));
    FOGNarrativePreview Quote;
    TestTrue(TEXT("Preview incomplete quest"), Service.Preview(F.Catalog, F.Command(EOGNarrativeCommand::CompleteQuest), 6, Quote, Error));
    TestFalse(TEXT("Rumor cannot complete an objective"), Quote.bCanApply);
    auto Advance = F.Command(EOGNarrativeCommand::AdvanceQuest);
    Advance.EvidenceEventIds.Add(BeforeAcceptance.EventId);
    for (int32 Index = 0; Index < 2; ++Index)
    {
        FOGWorldEvent Event; Event.EventId = FOGEntityId::NewId(); Event.EventType = Rumor.FactKey;
        Event.PrimaryEntity = F.Context.RulerId; Event.WorldTick = Index == 0 ? 5 : 8;
        TestTrue(TEXT("Append canonical objective evidence"), F.Store.AppendWorldEvent(Event, Error));
        Advance.EvidenceEventIds.Add(Event.EventId);
    }
    TestTrue(TEXT("Credit two distinct canonical events"), F.Execute(Advance, 9, Error));
    TestTrue(TEXT("Preview duplicate evidence safely"), Service.Preview(F.Catalog, Advance, 9, Quote, Error));
    TestFalse(TEXT("Evidence cannot count twice"), Quote.bCanApply);
    F.Store.Close();
    TestTrue(TEXT("Restart same canonical SQLite world"), F.Store.Open(F.Path, Error));
    FOGNarrativeQuestState State;
    TestTrue(TEXT("Read quest after restart"), Service.ReadQuest(F.Context.RulerId, F.QuestId, State, Error));
    const auto* Credits = State.CreditedEvents.Find(FOGContentId(TEXT("test:objective.fixture")));
    TestTrue(TEXT("Distinct objective evidence persisted"), Credits && Credits->Num() == 2);
    TestTrue(TEXT("Preaccept same-tick evidence is excluded"), Credits && !Credits->Contains(BeforeAcceptance.EventId));
    TestTrue(TEXT("Postaccept same-tick evidence is credited"), Credits && Credits->Contains(Advance.EvidenceEventIds[1]));
    auto Complete = F.Command(EOGNarrativeCommand::CompleteQuest);
    FString ProjectKey;
    for (const auto& Segment : {FString(TEXT("noworld.narrative.project.v1")),F.Context.RulerId.ToString(),
        FString(TEXT("quest")),F.QuestId.Value,FOGEntityId().ToString()}) OGNarrative::Part(ProjectKey,Segment);
    FGuid ProjectGuid;
    FOGProjectRecord Saved;
    bool bSaved=false;
    if (!FGuid::ParseExact(OGNarrative::Digest(ProjectKey),EGuidFormats::Digits,ProjectGuid) ||
        !F.Store.TryReadProject(FOGEntityId(ProjectGuid),bSaved,Saved,Error) || !bSaved) return false;
    auto WrongCredit=Saved;
    if (WrongCredit.PayloadJson.ReplaceInline(*Advance.EvidenceEventIds[2].ToString(),
        *BeforeAcceptance.EventId.ToString())!=1 || !F.Store.UpsertProject(WrongCredit,5,Error)) return false;
    TestFalse(TEXT("Same-tick preacceptance event cannot pay via a restored credit ID"),
        Service.Preview(F.Catalog,Complete,10,Quote,Error));
    bool bBalanceFound=false;
    int64 BeforeReward=0;
    TestTrue(TEXT("Invalid retained evidence leaves the post-acceptance balance unchanged"),
        F.Store.TryReadResourceBalance(F.Context.RulerId,F.ResourceId,bBalanceFound,BeforeReward,Error) &&
        bBalanceFound && BeforeReward==7);
    if (!F.Store.UpsertProject(Saved,5,Error)) return false;
    if (!TestTrue(TEXT("Preview completion"), Service.Preview(F.Catalog, Complete, 10, Quote, Error)) || !Quote.bCanApply) return false;
    const auto RequestId = FOGEntityId::NewId(); bool Already = false;
    TestTrue(TEXT("Apply authored reward"), Service.Apply(F.Catalog, Complete, Quote.ConfirmationToken, RequestId, 10, Already, Error));
    TestFalse(TEXT("First completion is new"), Already);
    TestFalse(TEXT("A future receipt cannot report prior success"),
        Service.Apply(F.Catalog, Complete, Quote.ConfirmationToken, RequestId, 9, Already, Error));
    TestFalse(TEXT("A future receipt is not a replay"), Already);
    FOGWorldEvent WrongRole; bool bReceiptFound=false;
    if (!F.Store.TryReadWorldEvent(RequestId,bReceiptFound,WrongRole,Error) || !bReceiptFound) return false;
    WrongRole.EventId=FOGEntityId::NewId(); WrongRole.RelatedEntities.Reset();
    if (Complete.Context.SubjectId.IsValid() || (Complete.Context.InteractorEntityId.IsValid() &&
            Complete.Context.InteractorEntityId!=Complete.Context.RulerId))
    {
        if (!F.Store.AppendWorldEvent(WrongRole,Error)) return false;
        TestFalse(TEXT("A duplicate receipt hash cannot replace the ordered subject or actual interactor"),
            Service.Apply(F.Catalog, Complete, Quote.ConfirmationToken, WrongRole.EventId, 11, Already, Error));
    }
    TestTrue(TEXT("Exact request retry succeeds"), Service.Apply(F.Catalog, Complete, Quote.ConfirmationToken, RequestId, 11, Already, Error));
    TestTrue(TEXT("Retry recognized from persistent event receipt"), Already);
    bool Found = false; int64 Balance = 0;
    TestTrue(TEXT("Read canonical balance"), F.Store.TryReadResourceBalance(F.Context.RulerId, F.ResourceId, Found, Balance, Error));
    TestEqual(TEXT("One cost and exactly one reward"), Balance, 14LL);
    F.Catalog.Dialogues[0].Conditions.CompletedQuests.Add(F.QuestId);
    FOGNarrativePreview Dependent;
    auto StartDialogue=F.Command(EOGNarrativeCommand::StartDialogue);
    TestTrue(TEXT("Dependent conversation cannot use a future quest completion"),
        Service.Preview(F.Catalog,StartDialogue,9,Dependent,Error) && !Dependent.bCanApply);
    TestTrue(TEXT("Dependent conversation can use exactly the committed completion tick"),
        Service.Preview(F.Catalog,StartDialogue,10,Dependent,Error) && Dependent.bCanApply);
    TestFalse(TEXT("Reusing request for a different command is rejected"),
        Service.Apply(F.Catalog, Advance, Quote.ConfirmationToken, RequestId, 12, Already, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeDialogueBranchTest,
    "OfflineGame.Narrative.Dialogue.SubjectDeathStalenessAndBranchLocks",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeDialogueBranchTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!TestTrue(TEXT("Open dialogue fixture"), F.Open(Error))) { AddError(Error); return false; }
    FOGNarrativeService Service(F.Store); FOGNarrativePreview Quote;
    FOGNarrativeConversationView View;
    TestTrue(TEXT("Conversation view is read-only before start"), Service.GetConversation(F.Catalog,F.Context,F.DialogueId,1,View,Error));
    TestFalse(TEXT("View does not create persistent conversation"), View.State.bExists);
    TestTrue(TEXT("Start eligible authored dialogue"), F.Execute(F.Command(EOGNarrativeCommand::StartDialogue), 1, Error));
    auto Choice = F.Command(EOGNarrativeCommand::ChooseDialogue); Choice.ChoiceId = FOGContentId(TEXT("test:choice.left"));
    TestTrue(TEXT("Preview authored choice"), Service.Preview(F.Catalog, Choice, 2, Quote, Error));
    TestTrue(TEXT("Canonical NPC death"), F.SetSubject(TEXT("dead"), Error));
    bool Already = false;
    TestFalse(TEXT("Dead NPC invalidates previously eligible choice"),
        Service.Apply(F.Catalog, Choice, Quote.ConfirmationToken, FOGEntityId::NewId(), 2, Already, Error));
    FOGNarrativeDialogueState State;
    TestTrue(TEXT("Read unchanged conversation"), Service.ReadDialogue(F.Context, F.DialogueId, State, Error));
    TestFalse(TEXT("Rejected choice did not complete dialogue"), State.bCompleted);
    TestTrue(TEXT("Explicit canonical state restoration"), F.SetSubject(TEXT("alive"), Error));
    TestFalse(TEXT("Changed entity revision makes old quote stale even when state returns"),
        Service.Apply(F.Catalog, Choice, Quote.ConfirmationToken, FOGEntityId::NewId(), 3, Already, Error));
    TestTrue(TEXT("Fresh choice applies and locks branch"), F.Execute(Choice, 3, Error));
    F.Store.Close();
    TestTrue(TEXT("Dialogue and shared branch locks survive restart"), F.Store.Open(F.Path, Error));
    auto Other = F.Catalog.Dialogues[0]; Other.DialogueId = FOGContentId(TEXT("test:dialogue.other"));
    auto& PriorBranch=Other.Conditions.RequiredBranches.AddDefaulted_GetRef();
    PriorBranch.BranchId=FOGContentId(TEXT("test:branch.fixture"));
    PriorBranch.ValueId=FOGContentId(TEXT("test:value.left"));
    F.Catalog.Dialogues.Add(Other);
    auto StartOther = F.Command(EOGNarrativeCommand::StartDialogue); StartOther.ContentId = Other.DialogueId;
    TestTrue(TEXT("A later choice cannot unlock an earlier branch-dependent conversation"),
        Service.Preview(F.Catalog,StartOther,2,Quote,Error) && !Quote.bCanApply);
    TestTrue(TEXT("Another authored dialogue can start"), F.Execute(StartOther, 4, Error));
    Choice.ContentId = Other.DialogueId; Choice.ChoiceId = FOGContentId(TEXT("test:choice.right"));
    TestTrue(TEXT("Preview incompatible branch"), Service.Preview(F.Catalog, Choice, 5, Quote, Error));
    TestFalse(TEXT("Persisted branch lock excludes alternative"), Quote.bCanApply);
    const auto SavedSubject = F.Context.SubjectId;
    F.Context.SubjectId = FOGEntityId::NewId();
    TestTrue(TEXT("Persist arbitrary NPC"), F.Store.UpsertEntity(F.Context.SubjectId, FName(TEXT("test_npc")), 0, TEXT("{}"), Error));
    Choice.Context = F.Context;
    TestTrue(TEXT("Preview arbitrary subject safely"), Service.Preview(F.Catalog, Choice, 5, Quote, Error));
    TestFalse(TEXT("Unbound NPC cannot execute authored dialogue"), Quote.bCanApply);
    F.Context.SubjectId = SavedSubject;
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeInteractorJournalTest,
    "OfflineGame.Narrative.Context.OwnedInteractorAndExplicitRemoteJournalPolicy",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeInteractorJournalTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!TestTrue(TEXT("Open interactor fixture"), F.Open(Error))) { AddError(Error); return false; }
    FOGNarrativeService Service(F.Store);
    FOGLocationRecord Remote; Remote.LocationId = FOGEntityId::NewId(); Remote.Kind = FName(TEXT("test_remote"));
    TestTrue(TEXT("Persist other canonical location"), F.Store.UpsertLocation(Remote,0,Error));
    FOGWorldPresenceRecord RulerPresence; RulerPresence.EntityId = F.Context.RulerId; RulerPresence.LocationId = Remote.LocationId;
    TestTrue(TEXT("Ruler physical presence can differ from controlled copy"), F.Store.UpsertWorldPresence(RulerPresence,Error));
    FOGCharacterManifestationRecord M; M.ManifestationId = FOGEntityId::NewId(); M.OwningRulerId = F.Context.RulerId;
    M.IdentityId = FOGContentId(TEXT("test:identity.interactor")); M.ActiveVersionId = FOGContentId(TEXT("test:version.interactor"));
    M.CurrentRarity = FName(TEXT("R")); M.LifecycleState = FName(TEXT("active")); M.Level = 1;
    TestTrue(TEXT("Persist active owned interactor"), F.Store.UpsertCharacterManifestation(M,0,Error));
    FOGWorldPresenceRecord CopyPresence; CopyPresence.EntityId = M.ManifestationId; CopyPresence.LocationId = F.Context.LocationId;
    TestTrue(TEXT("Controlled copy is beside authored NPC"), F.Store.UpsertWorldPresence(CopyPresence,Error));
    F.Context.InteractorEntityId = M.ManifestationId;
    TestTrue(TEXT("Selected copy permits local dialogue despite ruler elsewhere"), F.Execute(F.Command(EOGNarrativeCommand::StartDialogue),1,Error));
    F.Catalog.Quests[0].Subject = F.Catalog.Dialogues[0].Subject;
    auto RemoteQuest = F.Catalog.Quests[0]; RemoteQuest.QuestId = FOGContentId(TEXT("test:quest.remote")); RemoteQuest.bAllowRemoteCompletion = true;
    F.Catalog.Quests.Add(RemoteQuest);
    TestTrue(TEXT("Accept subject-bound local quest"), F.Execute(F.Command(EOGNarrativeCommand::AcceptQuest),2,Error));
    auto AcceptRemote = F.Command(EOGNarrativeCommand::AcceptQuest); AcceptRemote.ContentId = RemoteQuest.QuestId;
    TestTrue(TEXT("Accept explicitly remote-completable quest locally"), F.Execute(AcceptRemote,2,Error));
    CopyPresence.LocationId = Remote.LocationId;
    TestTrue(TEXT("Move exact controlled copy away"), F.Store.UpsertWorldPresence(CopyPresence,Error));
    FOGNarrativePreview Quote; auto Choice = F.Command(EOGNarrativeCommand::ChooseDialogue); Choice.ChoiceId = FOGContentId(TEXT("test:choice.left"));
    TestTrue(TEXT("Preview remote dialogue"), Service.Preview(F.Catalog,Choice,3,Quote,Error));
    TestFalse(TEXT("Remote NPC choice cannot execute"), Quote.bCanApply);
    F.Context.InteractorEntityId = FOGEntityId(); F.Context.LocationId = FOGEntityId();
    auto Advance = F.Command(EOGNarrativeCommand::AdvanceQuest);
    for (int32 Index = 0; Index < 2; ++Index)
    {
        FOGWorldEvent E; E.EventId = FOGEntityId::NewId(); E.EventType = FName(TEXT("test.narrative.evidence"));
        E.PrimaryEntity = F.Context.RulerId; E.WorldTick = 3 + Index;
        TestTrue(TEXT("Canonical remote objective event"), F.Store.AppendWorldEvent(E,Error)); Advance.EvidenceEventIds.Add(E.EventId);
    }
    TestTrue(TEXT("Journal evidence needs no new local observation"), F.Execute(Advance,5,Error));
    Advance.ContentId = RemoteQuest.QuestId;
    TestTrue(TEXT("Evidence also advances explicitly remote quest"), F.Execute(Advance,5,Error));
    auto Complete = F.Command(EOGNarrativeCommand::CompleteQuest);
    TestTrue(TEXT("Preview default local turn-in from journal"), Service.Preview(F.Catalog,Complete,6,Quote,Error));
    TestFalse(TEXT("Default subject-bound completion remains local"), Quote.bCanApply);
    Complete.ContentId = RemoteQuest.QuestId;
    TestTrue(TEXT("Authored remote completion succeeds without presence or context location"), F.Execute(Complete,6,Error));
    FOGNarrativeQuestState State;
    TestTrue(TEXT("Accepted subject remains bound after remote completion"), Service.ReadQuest(F.Context.RulerId,RemoteQuest.QuestId,State,Error));
    TestTrue(TEXT("Remote completion is canonical and persistent"), State.bCompleted && State.SubjectId == F.Context.SubjectId);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeAtomicFailureTest,
    "OfflineGame.Narrative.Transactions.StaleBalanceAndLateFailureRollback",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeAtomicFailureTest::RunTest(const FString&)
{
    FFixture F; FString Error;
    if (!TestTrue(TEXT("Open rollback fixture"), F.Open(Error))) { AddError(Error); return false; }
    FOGNarrativeService Service(F.Store); auto Accept = F.Command(EOGNarrativeCommand::AcceptQuest);
    FOGNarrativePreview Quote; bool Already = false;
    TestTrue(TEXT("Persist wrong-kind owner for boundary check"), F.Store.UpsertEntity(F.Context.RulerId,FName(TEXT("test_npc")),0,TEXT("{}"),Error));
    TestTrue(TEXT("Preview non-ruler owner safely"), Service.Preview(F.Catalog,Accept,1,Quote,Error));
    TestFalse(TEXT("Only canonical rulers may own quests/rewards"), Quote.bCanApply);
    TestTrue(TEXT("Persist diagnostic ruler marker"), F.Store.UpsertEntity(F.Context.RulerId,FName(TEXT("ruler")),0,TEXT("{\"diagnosticFixture\":true}"),Error));
    TestTrue(TEXT("Preview diagnostic ruler safely"), Service.Preview(F.Catalog,Accept,1,Quote,Error));
    TestFalse(TEXT("Diagnostic fixtures cannot receive narrative rewards"), Quote.bCanApply);
    TestTrue(TEXT("Restore canonical ruler"), F.Store.UpsertEntity(F.Context.RulerId,FName(TEXT("ruler")),0,TEXT("{}"),Error));
    TestTrue(TEXT("Preview accept cost"), Service.Preview(F.Catalog,Accept,1,Quote,Error));
    TestTrue(TEXT("Balance changed after preview"), F.Store.SetResourceBalance(F.Context.RulerId,F.ResourceId,11,Error));
    TestFalse(TEXT("Stale balance quote cannot consume resources"),
        Service.Apply(F.Catalog,Accept,Quote.ConfirmationToken,FOGEntityId::NewId(),1,Already,Error));
    TestTrue(TEXT("Refresh quoted balance"), Service.Preview(F.Catalog,Accept,1,Quote,Error));
    TestTrue(TEXT("Inject failure at final canonical receipt"), F.Store.ExecuteSql(
        TEXT("CREATE TEMP TRIGGER test_narrative_receipt_failure BEFORE INSERT ON world_events WHEN NEW.event_type = 'noworld.narrative.command_applied' BEGIN SELECT RAISE(ABORT, 'test failure'); END;"),Error));
    const auto Request = FOGEntityId::NewId();
    TestTrue(TEXT("Caller owns an outer transaction"), F.Store.BeginTransaction(Error));
    TestFalse(TEXT("Late event failure rejects complete mutation"), Service.Apply(F.Catalog,Accept,Quote.ConfirmationToken,Request,1,Already,Error));
    TestTrue(TEXT("Caller transaction remains usable after nested rollback"), F.Store.CommitTransaction(Error));
    bool Found = false; int64 Balance = 0;
    TestTrue(TEXT("Read balance after rollback"), F.Store.TryReadResourceBalance(F.Context.RulerId,F.ResourceId,Found,Balance,Error));
    TestEqual(TEXT("Cost was rolled back"), Balance,11LL);
    FOGNarrativeQuestState State;
    TestTrue(TEXT("Read quest after rollback"), Service.ReadQuest(F.Context.RulerId,F.QuestId,State,Error));
    TestFalse(TEXT("Quest project was rolled back"), State.bExists);
    TestTrue(TEXT("Remove failure injection"), F.Store.ExecuteSql(TEXT("DROP TRIGGER test_narrative_receipt_failure;"),Error));
    TestTrue(TEXT("Same request can apply after rejected transaction"),
        Service.Apply(F.Catalog,Accept,Quote.ConfirmationToken,Request,1,Already,Error));
    TestFalse(TEXT("Rejected attempt did not leave a replay receipt"), Already);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeKnowledgeReceiptTest,
    "OfflineGame.Narrative.Knowledge.ExactCanonicalOutcomeReceipt",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeKnowledgeReceiptTest::RunTest(const FString&)
{
    using namespace OGNarrative;
    FString Error;
    FFixture F;
    if (!F.Open(Error)) return false;
    const auto& Ruler=F.Context.RulerId;
    const auto& Witness=F.Context.SubjectId;
    const FOGContentId Id(TEXT("test:observation.fixture"));
    const FOGContentId Value(TEXT("test:observation_value.fixture"));
    FOGWorldEvent Receipt;
    Receipt.EventId=FOGEntityId::NewId();
    Receipt.EventType=NarrativeReceiptType;
    Receipt.PrimaryEntity=Ruler;
    Receipt.RelatedEntities={Witness};
    Receipt.WorldTick=5;
    Receipt.PayloadJson=TEXT(R"JSON({"schema":"noworld.narrative_receipt.v1","command_hash":"fixture","confirmation_token":"fixture"})JSON");
    FOGNarrativeSubjectFact Learned;
    Learned.FactId=Id;
    Learned.ValueId=Value;
    if (!F.Store.BeginTransaction(Error) ||
        !F.Store.AppendWorldEvent(Receipt,Error) ||
        !RecordWitnessedFacts(F.Store,F.Context,{Learned},Receipt.EventId,5,Error) ||
        !F.Store.CommitTransaction(Error)) return false;

    bool Found=false;
    FOGContentId Resolved;
    FOGKnowledgeFactRecord Fact;
    if (!TestTrue(TEXT("A real causal receipt is eligible"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Id,5,Found,Resolved,Fact,Error))) return false;
    TestTrue(TEXT("The actual witnessed value is read"),Found && Resolved==Value);
    FOGKnowledgeFactRecord AsOf;
    TestTrue(TEXT("A later witnessed fact is unavailable, rather than a failure, in earlier conditions"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Id,4,Found,Resolved,AsOf,Error) &&
        !Found && !Resolved.IsValid() && !AsOf.SourceEventId.IsValid());
    TestFalse(TEXT("The same later fact prevents writing from the earlier tick"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Id,4,Found,Resolved,AsOf,Error,EWitnessFactAccess::CheckWrite));
    auto Unrelated=Receipt;
    Unrelated.EventId=FOGEntityId::NewId();
    Unrelated.RelatedEntities.Reset();
    if (!F.Store.AppendWorldEvent(Unrelated,Error)) return false;
    Fact.SourceEventId=Unrelated.EventId;
    if (!F.Store.UpsertKnowledgeFact(Fact,Error)) return false;
    FOGKnowledgeFactRecord Other;
    TestFalse(TEXT("An unrelated outcome at the same tick does not establish a witness"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Id,5,Found,Resolved,Other,Error));
    auto Closure=Receipt;
    Closure.EventId=FOGEntityId::NewId();
    Closure.PayloadJson=TEXT(R"JSON({"schema":"noworld.narrative_receipt.v1","kind":"quest_failed"})JSON");
    if (!F.Store.AppendWorldEvent(Closure,Error)) return false;
    Fact.SourceEventId=Closure.EventId;
    if (!F.Store.UpsertKnowledgeFact(Fact,Error)) return false;
    TestFalse(TEXT("Quest lifecycle events cannot masquerade as learned outcomes"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Id,5,Found,Resolved,Other,Error));
    auto MissingRoles=Receipt;
    MissingRoles.EventId=FOGEntityId::NewId();
    MissingRoles.PayloadJson=TEXT(R"JSON({"schema":"noworld.narrative_receipt.v3","command_hash":"fixture","confirmation_token":"fixture","witnessed_facts":[{"fact_id":"test:observation.fixture","value_id":"test:observation_value.fixture"}]})JSON");
    if (!F.Store.AppendWorldEvent(MissingRoles,Error)) return false;
    Fact.SourceEventId=MissingRoles.EventId;
    if (!F.Store.UpsertKnowledgeFact(Fact,Error)) return false;
    TestFalse(TEXT("Current witness effects cannot borrow unordered event participants"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Id,5,Found,Resolved,Other,Error));
    Fact.SourceEventId=Receipt.EventId;
    Fact.UpdatedWorldTick=6;
    Fact.EvidenceWorldTick=6;
    if (!F.Store.UpsertKnowledgeFact(Fact,Error)) return false;
    TestFalse(TEXT("An older outcome cannot be retimestamped as recent knowledge"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Id,6,Found,Resolved,Other,Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeKnowledgeReassignedCounterpartTest,
    "OfflineGame.Narrative.Knowledge.WitnessPersistsAcrossManifestationReassignment",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeKnowledgeReassignedCounterpartTest::RunTest(const FString&)
{
    using namespace OGNarrative;
    FString Error;
    FFixture F;
    if (!F.Open(Error)) return false;
    FOGCharacterManifestationRecord Counterpart;
    Counterpart.ManifestationId=FOGEntityId::NewId();
    Counterpart.OwningRulerId=F.Context.RulerId;
    Counterpart.IdentityId=FOGContentId(TEXT("test:identity.fixture"));
    Counterpart.ActiveVersionId=FOGContentId(TEXT("test:version.fixture"));
    Counterpart.CurrentRarity=TEXT("fixture");
    F.Context.InteractorEntityId=Counterpart.ManifestationId;
    if (!F.Store.UpsertCharacterManifestation(Counterpart,0,Error)) return false;

    FOGWorldEvent Receipt;
    Receipt.EventId=FOGEntityId::NewId();
    Receipt.EventType=NarrativeReceiptType;
    Receipt.PrimaryEntity=F.Context.RulerId;
    Receipt.RelatedEntities={F.Context.SubjectId,Counterpart.ManifestationId};
    Receipt.WorldTick=5;
    Receipt.PayloadJson=TEXT(R"JSON({"schema":"noworld.narrative_receipt.v1","command_hash":"fixture","confirmation_token":"fixture"})JSON");
    FOGNarrativeSubjectFact Learned;
    Learned.FactId=FOGContentId(TEXT("test:observation.fixture"));
    Learned.ValueId=FOGContentId(TEXT("test:observation_value.fixture"));
    if (!F.Store.BeginTransaction(Error) ||
        !F.Store.AppendWorldEvent(Receipt,Error) ||
        !RecordWitnessedFacts(F.Store,F.Context,{Learned},Receipt.EventId,5,Error) ||
        !F.Store.CommitTransaction(Error)) return false;

    FOGNarrativeContext Reassigned=F.Context;
    Reassigned.RulerId=FOGEntityId::NewId();
    Counterpart.OwningRulerId=Reassigned.RulerId;
    if (!F.Store.UpsertEntity(Reassigned.RulerId,TEXT("ruler"),6,TEXT("{}"),Error)) return false;
    const FString RestoredOwner=FString::Printf(
        TEXT("UPDATE character_manifestations SET owning_ruler_entity_id='%s' WHERE manifestation_entity_id='%s';"),
        *Reassigned.RulerId.ToString(),*Counterpart.ManifestationId.ToString());
    if (!F.Store.ExecuteSql(RestoredOwner,Error)) return false;
    FString Stamp;
    TArray<FString> Missing;
    TestTrue(TEXT("The resident can still read the same counterpart's old outcome from its original Ruler"),
        ReviewSubjectFacts(F.Store,Reassigned,{Learned},6,Stamp,&Missing,Error));
    TestTrue(TEXT("The witnessed value remains available and retains the original event"),
        Missing.IsEmpty() && Stamp.Contains(Receipt.EventId.ToString()));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeKnowledgeExactEffectTest,
    "OfflineGame.Narrative.Knowledge.CommandReceiptBindsExactWitnessedEffect",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeKnowledgeExactEffectTest::RunTest(const FString&)
{
    using namespace OGNarrative;
    FString Error;
    FFixture F;
    if (!F.Open(Error)) return false;
    FOGNarrativeSubjectFact Learned;
    Learned.FactId=FOGContentId(TEXT("test:observation.fixture"));
    Learned.ValueId=FOGContentId(TEXT("test:observation_value.fixture"));
    F.Catalog.Dialogues[0].Nodes[0].Choices[0].Effects.WitnessedFacts.Add(Learned);
    if (!F.Execute(F.Command(EOGNarrativeCommand::StartDialogue),1,Error)) return false;
    auto Choice=F.Command(EOGNarrativeCommand::ChooseDialogue);
    Choice.ChoiceId=FOGContentId(TEXT("test:choice.left"));
    if (!F.Execute(Choice,2,Error)) return false;
    const auto& Ruler=F.Context.RulerId;
    const auto& Witness=F.Context.SubjectId;
    bool Found=false;
    FOGContentId Resolved;
    FOGKnowledgeFactRecord Fact;
    if (!TestTrue(TEXT("The actual choice writes a witnessed effect its receipt can substantiate"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Learned.FactId,2,Found,Resolved,Fact,Error))) return false;
    if (!TestTrue(TEXT("The written effect resolves to the actual authored value"),Found && Resolved==Learned.ValueId)) return false;
    Fact.ValueJson.ReplaceInline(TEXT("test:observation_value.fixture"),TEXT("test:observation_value.wrong"));
    if (!F.Store.UpsertKnowledgeFact(Fact,Error)) return false;
    FOGKnowledgeFactRecord Other;
    TestFalse(TEXT("A real receipt for these same participants and tick cannot substantiate the wrong fact value"),
        ReadWitnessedFact(F.Store,Witness,Ruler,Learned.FactId,2,Found,Resolved,Other,Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNarrativeKnowledgeExactDiscoveryTest,
    "OfflineGame.Narrative.Knowledge.CommandReceiptBindsExactDiscovery",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNarrativeKnowledgeExactDiscoveryTest::RunTest(const FString&)
{
    using namespace OGNarrative;
    FString Error;
    FFixture F;
    if (!F.Open(Error)) return false;
    FOGNarrativeDiscovery Discovery;
    Discovery.EntryId=FOGContentId(TEXT("test:codex.fixture"));
    Discovery.Category=TEXT("character_identities");
    Discovery.DisplayName=TEXT("Fixture discovery");
    Discovery.Summary=TEXT("Fixture excerpt");
    Discovery.BeliefState=TEXT("estimated");
    Discovery.ConfidenceBps=5400;
    F.Catalog.Dialogues[0].Nodes[0].Choices[0].Effects.Discoveries.Add(Discovery);
    if (!F.Execute(F.Command(EOGNarrativeCommand::StartDialogue),1,Error)) return false;
    auto Choice=F.Command(EOGNarrativeCommand::ChooseDialogue);
    Choice.ChoiceId=FOGContentId(TEXT("test:choice.left"));
    if (!F.Execute(Choice,2,Error)) return false;
    const auto& Ruler=F.Context.RulerId;
    bool Found=false;
    FOGKnowledgeFactRecord Fact;
    if (!TestTrue(TEXT("The actual choice writes a discovery substantiated by its receipt"),
        ReadDiscoveryFact(F.Store,Ruler,Discovery.EntryId,Found,Fact,Error) && Found)) return false;
    const FOGKnowledgeFactRecord Original=Fact;
    auto Reject = [&](const FOGKnowledgeFactRecord& Alternate, const TCHAR* Message)
    {
        if (!F.Store.UpsertKnowledgeFact(Alternate,Error)) return false;
        FOGKnowledgeFactRecord Other;
        return TestFalse(Message,ReadDiscoveryFact(F.Store,Ruler,Discovery.EntryId,Found,Other,Error));
    };
    Fact.ValueJson.ReplaceInline(TEXT("Fixture excerpt"),TEXT("Different excerpt"));
    if (!Reject(Fact,TEXT("Changing the excerpt invalidates receipt evidence"))) return false;
    Fact=Original;
    Fact.ConfidenceBps=9500;
    if (!Reject(Fact,TEXT("Inflating confidence invalidates receipt evidence"))) return false;
    Fact=Original;
    Fact.SourceEntityId=Ruler;
    if (!Reject(Fact,TEXT("Changing the source entity invalidates receipt evidence"))) return false;
    return F.Store.UpsertKnowledgeFact(Original,Error) &&
        TestTrue(TEXT("The correct saved discovery remains readable"),
            ReadDiscoveryFact(F.Store,Ruler,Discovery.EntryId,Found,Fact,Error) && Found);
}
#endif
