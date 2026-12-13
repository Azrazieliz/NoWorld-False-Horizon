#include "World/OGEcologySourceState.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGSovereigntyJson.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Events/OGWorldEvent.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGEcologySourceIdentityTest,
    "OfflineGame.WorldState.Ecology.IndependentSourceIdentityAndLegacyMapping",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGEcologySourceIdentityTest::RunTest(const FString&)
{
    const FString Legacy=TEXT("legacy_tree_0123");
    FGuid Expected;
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*(FString(TEXT("gate02.r1.scatter:"))+Legacy)),
        EGuidFormats::Digits,Expected)) return false;
    TestTrue(TEXT("Legacy persistent identity remains exact"),FOGEcologySourceState::SourceId(Legacy)==FOGEntityId(Expected));
    const FString A=TEXT("ecology:world_a/tree_0123"), B=TEXT("ecology:world_b/tree_0123");
    TestTrue(TEXT("Independent World source identities are valid"),FOGEcologySourceState::IsQualifiedSource(A));
    const auto First=FOGEcologySourceState::SourceId(A), Second=FOGEcologySourceState::SourceId(B);
    TestTrue(TEXT("Independent Worlds do not alias identical local names"),First.IsValid() && Second.IsValid() && First!=Second);
    TestTrue(TEXT("Qualified identity is deterministic"),First==FOGEcologySourceState::SourceId(A));
    TestFalse(TEXT("Invalid qualified names cannot be treated as legacy"),FOGEcologySourceState::SourceId(TEXT("ecology:")).IsValid());
    TestFalse(TEXT("Empty identity is invalid"),FOGEcologySourceState::SourceId(FString()).IsValid());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGEcologySourceTransactionTest,
    "OfflineGame.WorldState.Ecology.SurveyDepletionAndRestorationTransactions",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGEcologySourceTransactionTest::RunTest(const FString&)
{
    const FString Directory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation"),FGuid::NewGuid().ToString(EGuidFormats::Digits));
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    FString Error;
    if (!TestTrue(TEXT("Open isolated canonical store"),Store.Open(FPaths::Combine(Directory,TEXT("ecology.db")),Error))) return false;
    const auto Ruler=FOGEntityId::NewId(), Other=FOGEntityId::NewId(), Location=FOGEntityId::NewId();
    FOGLocationRecord Place; Place.LocationId=Location; Place.Kind=TEXT("region");
    if (!TestTrue(TEXT("Seed test owner/location"),Store.UpsertEntity(Ruler,TEXT("ruler"),0,TEXT("{}"),Error) &&
        Store.UpsertEntity(Other,TEXT("ruler"),0,TEXT("{}"),Error) && Store.UpsertLocation(Place,0,Error))) return false;
    const FString Source=TEXT("ecology:test_world/source");
    const FOGContentId Rule(TEXT("test:harvest"));
    FOGEcologySourceState State;
    auto* Uninstalled = NewObject<UOGEcologyHarvestDefinition>();
    Uninstalled->DefinitionId = Rule;
    Uninstalled->SurveySites.Add(Source, Location);
    TestFalse(TEXT("Source/Location IDs on an uninstalled rule cannot publish survey"),
        FOGEcologySourceState::Survey(Store, Source, *Uninstalled, Ruler, Ruler, 1, Error));
    TestTrue(TEXT("Uninstalled rule leaves canonical ecology untouched"),
        State.Read(Store, Source, Error) && !State.bReadFound);
    if (!TestTrue(TEXT("Survey exact source"),FOGEcologySourceState::WriteObservedSurvey(Store,Source,Location,Rule,Ruler,Ruler,1,Error))) return false;
    if (!TestTrue(TEXT("Read exact persisted source"),State.Read(Store,Source,Error))) return false;
    TestTrue(TEXT("Survey retains exact rule and location"),State.Location==Location && State.HarvestRule==Rule);
    TestTrue(TEXT("New source has independent record kind"),State.RecordKind==TEXT("noworld_ecology_source_v1"));
    bool Known=false;
    TestTrue(TEXT("Future survey cannot qualify at an earlier world moment"),
        State.IsKnownTo(Store,Ruler,0,Known,Error) && !Known);
    TestFalse(TEXT("Earlier survey cannot replace retained later witness"),
        FOGEcologySourceState::WriteObservedSurvey(Store,Source,Location,Rule,Ruler,Ruler,0,Error));
    TestTrue(TEXT("Owner knows surveyed source"),State.IsKnownTo(Store,Ruler,1,Known,Error) && Known);
    TestTrue(TEXT("Uninvolved Ruler does not inherit knowledge"),State.IsKnownTo(Store,Other,1,Known,Error) && !Known);
    bool HasSurvey = false;
    FOGKnowledgeFactRecord Survey;
    if (!TestTrue(TEXT("Read canonical survey fact"), Store.TryReadKnowledgeFact(
        Ruler, TEXT("ecology.source_surveyed"), State.Id, HasSurvey, Survey, Error) && HasSurvey)) return false;
    auto FalseSurvey = Survey;
    FalseSurvey.SourceEventId = FOGEntityId::NewId();
    TestTrue(TEXT("A nonexistent receipt cannot authorize a source"),
        Store.UpsertKnowledgeFact(FalseSurvey, Error) && State.IsKnownTo(Store, Ruler, 1, Known, Error) && !Known);

    FOGWorldEvent WrongReceipt;
    WrongReceipt.EventId = FOGEntityId::NewId();
    WrongReceipt.EventType = TEXT("ecology.source_harvested");
    WrongReceipt.PrimaryEntity = Ruler;
    WrongReceipt.RelatedEntities = {Ruler, State.Id, State.Location};
    WrongReceipt.WorldTick = Survey.UpdatedWorldTick;
    WrongReceipt.PayloadJson = Survey.ValueJson;
    FalseSurvey.SourceEventId = WrongReceipt.EventId;
    TestTrue(TEXT("A different canonical event cannot authorize a survey"),
        Store.AppendWorldEvent(WrongReceipt, Error) && Store.UpsertKnowledgeFact(FalseSurvey, Error) &&
        State.IsKnownTo(Store, Ruler, 1, Known, Error) && !Known);

    FalseSurvey = Survey;
    ++FalseSurvey.EvidenceWorldTick;
    TestTrue(TEXT("Even matching receipt identity needs matching evidence chronology"),
        Store.UpsertKnowledgeFact(FalseSurvey, Error) && State.IsKnownTo(Store, Ruler, 1, Known, Error) && !Known);
    TestTrue(TEXT("Restoring exact witnessed survey brings authorization back"),
        Store.UpsertKnowledgeFact(Survey, Error) && State.IsKnownTo(Store, Ruler, 1, Known, Error) && Known);

    TestFalse(TEXT("Cannot deplete outside a transaction"),State.Write(Store,true,2,Error));
    if (!TestTrue(TEXT("Begin depletion"),Store.BeginTransaction(Error))) return false;
    if (!TestTrue(TEXT("Stage depletion"),State.Write(Store,true,2,Error))) return false;
    if (!TestTrue(TEXT("Roll back depletion"),Store.RollbackTransaction(Error))) return false;
    TestTrue(TEXT("Rollback retains source"),State.Read(Store,Source,Error) && !State.bRemoved);
    if (!TestTrue(TEXT("Commit depletion"),Store.BeginTransaction(Error) && State.Write(Store,true,2,Error) && Store.CommitTransaction(Error))) return false;
    TestTrue(TEXT("Depletion persists"),State.Read(Store,Source,Error) && State.bRemoved);
    TestFalse(TEXT("Newer population state does not prove an old snapshot"),State.RequirePopulationStateAt(1,Error));
    if (!Store.BeginTransaction(Error)) return false;
    TestFalse(TEXT("An older restoration cannot overwrite newer depletion"),State.Write(Store,false,1,Error));
    if (!Store.RollbackTransaction(Error)) return false;
    TestFalse(TEXT("Depleted source cannot be surveyed as living"),FOGEcologySourceState::WriteObservedSurvey(Store,Source,Location,Rule,Ruler,Ruler,2,Error));
    if (!TestTrue(TEXT("Commit restoration"),Store.BeginTransaction(Error) && State.Write(Store,false,3,Error) && Store.CommitTransaction(Error))) return false;
    TestTrue(TEXT("Restoration keeps stable source and survey identity"),State.Read(Store,Source,Error) && !State.bRemoved && State.Location==Location && State.HarvestRule==Rule);
    TestFalse(TEXT("Existing source cannot change its authored rule"),FOGEcologySourceState::WriteObservedSurvey(Store,Source,Location,FOGContentId(TEXT("test:other_harvest")),Ruler,Ruler,3,Error));
    const FString ClosedSource=TEXT("ecology:test_world/closed_site");
    Place.bPhysicallyAccessible=false;
    if (!Store.UpsertLocation(Place,4,Error)) return false;
    TestFalse(TEXT("Unrelated observer cannot author this Ruler's knowledge"),
        FOGEcologySourceState::WriteObservedSurvey(Store,ClosedSource,Location,Rule,Ruler,Other,4,Error));
    TestFalse(TEXT("Closed geometry cannot publish a physical survey"),
        FOGEcologySourceState::WriteObservedSurvey(Store,ClosedSource,Location,Rule,Ruler,Ruler,4,Error));
    Place.bPhysicallyAccessible=true;
    if (!Store.UpsertLocation(Place,5,Error)) return false;
    TestFalse(TEXT("Later site opening cannot cause earlier survey"),
        FOGEcologySourceState::WriteObservedSurvey(Store,ClosedSource,Location,Rule,Ruler,Ruler,4,Error));
    TestTrue(TEXT("Survey of actually accessible site is allowed at its established tick"),
        FOGEcologySourceState::WriteObservedSurvey(Store,ClosedSource,Location,Rule,Ruler,Ruler,5,Error));
    // Initial population is independent of player knowledge, and migration
    // preserves occupancy and both source identities even across rollback.
    FOGWorldEvent Genesis; Genesis.EventId=FOGEntityId::NewId(); Genesis.EventType=TEXT("world.strategic_resolved");
    Genesis.PrimaryEntity=Ruler; Genesis.WorldTick=6; Genesis.PayloadJson=TEXT("{}");
    const FString OriginName=TEXT("ecology:test_world/origin"), DestinationName=TEXT("ecology:test_world/destination");
    FOGEcologySourceState Origin,Destination; bool Created=false;
    if (!TestTrue(TEXT("Establish canonical ecology without survey"),Store.BeginTransaction(Error) &&
        Store.AppendWorldEvent(Genesis,Error) &&
        FOGEcologySourceState::WriteInitialPopulation(Store,OriginName,Location,Rule,true,Genesis.EventId,6,Origin,Created,Error) &&
        Created &&
        FOGEcologySourceState::WriteInitialPopulation(Store,DestinationName,Location,Rule,false,Genesis.EventId,6,Destination,Created,Error) &&
        Created && Store.CommitTransaction(Error))) return false;
    TestTrue(TEXT("Establishment creates no player knowledge"),Origin.IsKnownTo(Store,Ruler,6,Known,Error) && !Known);
    TestFalse(TEXT("New population does not exist before establishment"),Origin.RequirePopulationStateAt(5,Error));
    if (!Store.BeginTransaction(Error)) return false;
    const auto StaleDestination=Destination;
    if (!Destination.Write(Store,false,7,Error)) return false;
    auto StaleCopy=StaleDestination;
    TestFalse(TEXT("Stale destination cannot consume origin"),FOGEcologySourceState::TransferOccupancy(Store,Origin,StaleCopy,7,Error));
    TestTrue(TEXT("Failed second write restores origin"),Origin.Read(Store,OriginName,Error) && !Origin.bRemoved);
    if (!Store.RollbackTransaction(Error) || !Destination.Read(Store,DestinationName,Error)) return false;
    if (!TestTrue(TEXT("Migrate occupancy in canonical transaction"),Store.BeginTransaction(Error) &&
        FOGEcologySourceState::TransferOccupancy(Store,Origin,Destination,7,Error) && Store.CommitTransaction(Error))) return false;
    TestTrue(TEXT("Only occupancy moves; both site bindings persist"),Origin.Read(Store,OriginName,Error) &&
        Destination.Read(Store,DestinationName,Error) && Origin.bRemoved && !Destination.bRemoved &&
        Origin.Location==Location && Destination.Location==Location && Origin.HarvestRule==Rule && Destination.HarvestRule==Rule);
    TestFalse(TEXT("No second migration from empty origin"),FOGEcologySourceState::TransferOccupancy(Store,Origin,Destination,8,Error));
    if (!Store.BeginTransaction(Error)) return false;
    Genesis.EventId=FOGEntityId::NewId(); Genesis.WorldTick=8;
    if (!Store.AppendWorldEvent(Genesis,Error) ||
        !FOGEcologySourceState::WriteInitialPopulation(Store,OriginName,Location,Rule,true,Genesis.EventId,8,Origin,Created,Error)) return false;
    TestTrue(TEXT("Repeat establishment never resurrects depleted origin"),!Created && Origin.bRemoved);
    if (!Store.CommitTransaction(Error)) return false;
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGEcologyActiveToolProofTest,
    "OfflineGame.WorldState.Ecology.ActualToolAndEffectiveSkill",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGEcologyActiveToolProofTest::RunTest(const FString&)
{
    const FString Directory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation"),FGuid::NewGuid().ToString());
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    FString Error,Unmet;
    const auto Ruler=FOGEntityId::NewId();
    if (!Store.Open(FPaths::Combine(Directory,TEXT("harvest-tool.db")),Error) ||
        !Store.UpsertEntity(Ruler,TEXT("ruler"),0,TEXT("{}"),Error)) return false;
    auto* Rule=NewObject<UOGEcologyHarvestDefinition>();
    Rule->RequiredTool=FOGContentId(TEXT("test:object.harvest_tool"));
    Rule->RequiredSkill=FOGContentId(TEXT("test:skill.harvest"));
    Rule->RequiredSkillState=TEXT("learned");
    FOGItemInstanceRecord Tool;
    Tool.ItemId=FOGEntityId::NewId();
    Tool.OwnerEntityId=Ruler;
    Tool.DefinitionId=Rule->RequiredTool;
    Tool.DurabilityStateJson=TEXT("{\"condition_bps\":0,\"broken\":true}");
    FOGEquipmentBindingRecord Binding;
    Binding.ItemId=Tool.ItemId; Binding.WearerEntityId=Ruler;
    Binding.SlotId=FOGContentId(TEXT("test:slot.tools"));
    FOGEntitySkillRecord Skill;
    Skill.SkillId=Rule->RequiredSkill; Skill.OwnerEntityId=Ruler;
    Skill.LearnedWorldTick=15; Skill.CurrentState=TEXT("learned");
    FOGSkillProvenanceRecord Lesson;
    Lesson.OwnerEntityId = Ruler; Lesson.SkillId = Skill.SkillId; Lesson.SourceWorldTick = 15;
    Lesson.SourceKind = TEXT("authored_lesson"); Lesson.SourceContentOrEntityId = TEXT("test:lesson.harvest");
    if (!Store.UpsertItemInstance(Tool,1,Error) || !Store.UpsertEquipmentBinding(Binding,Error) ||
        !FOGCharacterProgressionService(Store).LearnSkill(Skill, {Lesson}, Error)) return false;
    TestTrue(TEXT("A broken equipped tool cannot satisfy harvesting"),
        Rule->ReadQualification(Store,Ruler,Ruler,16,Unmet,Error) && !Unmet.IsEmpty());
    Tool.DurabilityStateJson=TEXT("{}");
    if (!Store.UpsertItemInstance(Tool,16,Error)) return false;
    TestTrue(TEXT("A later technique cannot qualify an earlier harvest"),
        Rule->ReadQualification(Store,Ruler,Ruler,14,Unmet,Error) && !Unmet.IsEmpty());
    TestTrue(TEXT("Actual usable tool and learned technique qualify"),
        Rule->ReadQualification(Store,Ruler,Ruler,16,Unmet,Error) && Unmet.IsEmpty());
    auto Repetition = Lesson;
    Repetition.SourceContentOrEntityId = TEXT("test:lesson.repeat");
    Repetition.SourceWorldTick = 17;
    if (!FOGCharacterProgressionService(Store).LearnSkill(Skill, {Repetition}, Error)) return false;
    TestTrue(TEXT("Later source without a state change preserves proven qualification"),
        Rule->ReadQualification(Store,Ruler,Ruler,16,Unmet,Error) && Unmet.IsEmpty());
    auto Seal = Lesson;
    Seal.SourceContentOrEntityId = TEXT("test:lesson.seal");
    Seal.SourceWorldTick = 18;
    Skill.CurrentState = TEXT("sealed");
    if (!FOGCharacterProgressionService(Store).LearnSkill(Skill, {Seal}, Error)) return false;
    TestFalse(TEXT("Newer lifecycle cannot settle an older harvest or mark it failed"),
        Rule->ReadQualification(Store,Ruler,Ruler,17,Unmet,Error));
    TestTrue(TEXT("The actual current seal stops qualification at its causal tick"),
        Rule->ReadQualification(Store,Ruler,Ruler,18,Unmet,Error) && !Unmet.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGConstructedEcologyBindingTest,
    "OfflineGame.WorldState.Ecology.GeneratedSiteAndGroupCustody",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGConstructedEcologyBindingTest::RunTest(const FString&)
{
    const FString Directory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation"),FGuid::NewGuid().ToString());
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    FString Error;
    if (!Store.Open(FPaths::Combine(Directory,TEXT("constructed-ecology.db")),Error)) return false;
    auto* Rule=NewObject<UOGEcologyHarvestDefinition>();
    Rule->DefinitionId=FOGContentId(TEXT("test:harvest.generated"));
    Rule->bAllowConstructedSites=true;
    const auto Build=FOGEntityId::NewId(), OtherBuild=FOGEntityId::NewId();
    const auto Location=FOGEntityId::NewId(), OtherLocation=FOGEntityId::NewId();
    auto Publish=[&](const FOGEntityId& Request,const FOGEntityId& PlaceId,FOGEntityId& ReceiptId)
    {
        FOGLocationRecord Place; Place.LocationId=PlaceId; Place.Kind=TEXT("ecology_site");
        FOGWorldEvent Receipt; Receipt.EventId=FOGEntityId::NewId();
        Receipt.EventType=TEXT("world.construction_completed"); Receipt.PrimaryEntity=Request;
        Receipt.WorldTick=5; Receipt.PayloadJson=TEXT("{}");
        ReceiptId=Receipt.EventId;
        auto Site=MakeShared<FJsonObject>();
        Site->SetStringField(TEXT("location_id"),PlaceId.ToString());
        Site->SetStringField(TEXT("construction_id"),Request.ToString());
        Site->SetStringField(TEXT("receipt_id"),ReceiptId.ToString());
        Site->SetStringField(TEXT("ecology_definition_id"),Rule->DefinitionId.ToString());
        Site->SetStringField(TEXT("ecology_source_id"),Rule->ConstructedSourceId(PlaceId));
        return Store.UpsertEntity(Request,TEXT("world_construction"),5,TEXT("{}"),Error) &&
            Store.UpsertLocation(Place,5,Error) && Store.AppendWorldEvent(Receipt,Error) &&
            OGSovereigntyJson::Save(Store,OGSovereigntyJson::StableId(TEXT("constructed_site"),PlaceId.ToString()),
                TEXT("constructed_site"),5,Site,Error);
    };
    FOGEntityId ReceiptId,OtherReceipt;
    if (!Publish(Build,Location,ReceiptId) || !Publish(OtherBuild,OtherLocation,OtherReceipt)) return false;
    const FString Original=Rule->ConstructedSourceId(Location), Other=Rule->ConstructedSourceId(OtherLocation);
    FOGEntityId Bound,Construction;
    TestTrue(TEXT("Exact generated source resolves its original Location and construction"),
        Rule->ReadExactSite(Store,Original,5,Bound,Error,&Construction) && Bound==Location && Construction==Build);
    TestTrue(TEXT("No future generated site admission"),
        Rule->ReadExactSite(Store,Original,4,Bound,Error,&Construction) && !Bound.IsValid());
    TestTrue(TEXT("No fabricated source resolves"),
        Rule->ReadExactSite(Store,Rule->ConstructedSourceId(FOGEntityId::NewId()),5,Bound,Error) && !Bound.IsValid());
    Rule->bAllowConstructedSites=false;
    TestTrue(TEXT("Installed source must opt into generated sites"),
        Rule->ReadExactSite(Store,Original,5,Bound,Error) && !Bound.IsValid());
    Rule->bAllowConstructedSites=true;
    const auto Definition=Rule->DefinitionId;
    Rule->DefinitionId=FOGContentId(TEXT("test:harvest.other"));
    TestTrue(TEXT("A different rule cannot claim the site"),
        Rule->ReadExactSite(Store,Original,5,Bound,Error) && !Bound.IsValid());
    Rule->DefinitionId=Definition;
    auto Group=MakeShared<FJsonObject>();
    Group->SetStringField(TEXT("construction_id"),Build.ToString());
    Group->SetStringField(TEXT("receipt_id"),ReceiptId.ToString());
    Group->SetStringField(TEXT("definition_id"),Definition.ToString());
    auto GroupId=OGSovereigntyJson::StableId(TEXT("constructed_ecology_group"),Build.ToString()+TEXT(":")+Definition.ToString());
    auto SaveGroup=[&](const TArray<FString>& Members,int64 Tick)
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& Member:Members) Rows.Add(MakeShared<FJsonValueString>(Member));
        Group->SetArrayField(TEXT("source_ids"),Rows);
        return OGSovereigntyJson::Save(Store,GroupId,TEXT("constructed_ecology_group"),Tick,Group,Error);
    };
    if (!SaveGroup({Original},5)) return false;
    TArray<FString> Members;
    TestTrue(TEXT("Original group resolves exactly"),
        Rule->ReadConstructedGroup(Store,Build,5,Members,Error) && Members.Num()==1 && Members[0]==Original);
    TestTrue(TEXT("Group unavailable before actual construction"),
        Rule->ReadConstructedGroup(Store,Build,4,Members,Error) && Members.IsEmpty());
    if (!SaveGroup({Original,Other},6)) return false;
    TestFalse(TEXT("Same rule does not permit a foreign construction member"),
        Rule->ReadConstructedGroup(Store,Build,6,Members,Error));
    return true;
}

#endif
