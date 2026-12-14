#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGDispatchService.h"
#include "World/OGFactionWarService.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGDispatchAuthored.h"
#include "World/OGSharedWorldStateService.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
FString MakeStrategyTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
}

bool PersistEntity(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& EntityId,
    FName Kind,
    FString& Error)
{
    return Store.UpsertEntity(
        EntityId,
        Kind,
        0,
        TEXT("{}"),
        Error);
}
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGFactionSubordinationDagTest,
    "OfflineGame.WorldState.Faction.SubordinationRejectsCyclesWithoutBlockingSupport",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGFactionSubordinationDagTest::RunTest(const FString&)
{
    const FString Directory = MakeStrategyTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open canonical faction store"),
        Store.Open(FPaths::Combine(Directory, TEXT("faction_hierarchy.db")), Error))) return false;
    const auto A = FOGEntityId::NewId(), B = FOGEntityId::NewId(), C = FOGEntityId::NewId();
    for (const FOGEntityId& Id : {A, B, C})
    {
        FOGFactionRecord Faction;
        Faction.FactionId = Id;
        Faction.Kind = TEXT("guild");
        if (!TestTrue(TEXT("Persist independent faction"), Store.UpsertFaction(Faction, 0, Error))) return false;
    }
    FOGFactionWarService Service(Store);
    if (!TestTrue(TEXT("Persist hierarchical subordination"),
        Service.SetSubordination(A, B, true, 10, Error) &&
        Service.SetSubordination(B, C, true, 10, Error))) return false;
    TestFalse(TEXT("Reject third edge forming a delegated command cycle"),
        Service.SetSubordination(C, A, true, 11, Error));
    bool bFound = false;
    FOGFactionLinkRecord Rejected;
    TestTrue(TEXT("Rejected cycle is not persisted"), Store.TryReadFactionLink(C, A,
        EOGFactionLinkType::Subordination, bFound, Rejected, Error) && !bFound);
    TestTrue(TEXT("Reciprocal support does not participate in this hierarchy"),
        Service.SetSupport(C, A, true, 12, Error) &&
        Service.SetSupport(A, C, true, 12, Error));
    TestTrue(TEXT("An authority edge may be added after the old cycle path is cut"),
        Service.SetSubordination(B, C, false, 13, Error) &&
        Service.SetSubordination(C, A, true, 14, Error));
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDispatchPersistenceTest,
    "OfflineGame.WorldState.Dispatch.ResultOrientedPersistence",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGDispatchPersistenceTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeStrategyTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("dispatch.db"));

    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    const FOGEntityId RulerId =
        FOGEntityId::NewId();
    const FOGEntityId ScoutId =
        FOGEntityId::NewId();
    const FOGEntityId SpyId =
        FOGEntityId::NewId();
    const FOGEntityId TargetId =
        FOGEntityId::NewId();

    FOGEntityId DispatchId;

    {
        FOGSQLiteWorldStore Store;
        FString Error;

        TestTrue(
            TEXT("Open database"),
            Store.Open(
                DatabasePath,
                Error));

        TestEqual(
            TEXT("Schema version is current"),
            Store.GetSchemaVersion(Error),
            FOGSQLiteWorldStore::LatestSchemaVersion());

        TestTrue(
            TEXT("Persist owner"),
            PersistEntity(
                Store,
                RulerId,
                TEXT("ruler"),
                Error));

        TestTrue(
            TEXT("Persist scout"),
            PersistEntity(
                Store,
                ScoutId,
                TEXT("character_manifestation"),
                Error));

        TestTrue(
            TEXT("Persist spy"),
            PersistEntity(
                Store,
                SpyId,
                TEXT("character_manifestation"),
                Error));

        TestTrue(
            TEXT("Persist target"),
            PersistEntity(
                Store,
                TargetId,
                TEXT("faction"),
                Error));

        FOGDispatchService Service(Store);

        TestTrue(
            TEXT("Start espionage dispatch"),
            Service.StartDispatch(
                RulerId,
                TargetId,
                EOGDispatchType::Espionage,
                {ScoutId, SpyId},
                100,
                300,
                2500,
                123456,
                DispatchId,
                Error));

        TArray<FOGEntityId> History;
        TestFalse(TEXT("Reservation discovery must not grant ownerless history"),
            Store.ListDispatchIds(FOGEntityId(),false,History,Error));
        TSet<FOGEntityId> Reserved;
        TestTrue(TEXT("Active assignments are visible across owner boundaries"),
            FOGGatheringDispatch::ReadAssignedParticipants(Store,Reserved,Error) &&
            Reserved.Contains(ScoutId) && Reserved.Contains(SpyId));

        FOGDispatchRecord Early;
        TestFalse(
            TEXT("Dispatch cannot resolve before due tick"),
            Service.ResolveDispatch(
                DispatchId,
                299,
                true,
                TEXT("{\"intel\":\"gate\"}"),
                Early,
                Error));

        FOGDispatchRecord Resolved;
        TestTrue(
            TEXT("Dispatch resolves at due tick"),
            Service.ResolveDispatch(
                DispatchId,
                300,
                true,
                TEXT("{\"intel\":\"gate\"}"),
                Resolved,
                Error));

        TestTrue(TEXT("Ordinary completion releases both members"),
            FOGGatheringDispatch::ReadAssignedParticipants(Store,Reserved,Error) &&
            !Reserved.Contains(ScoutId) && !Reserved.Contains(SpyId));
        TestTrue(TEXT("Recovery remains a candidate after deadline settlement"),
            Store.UpsertEntity(DispatchId,TEXT("dispatch"),100,
                TEXT("{\"mission_execution\":{\"recovering\":true}}"),Error));
        FOGEntityId Next;
        TestTrue(TEXT("Recovery page includes the exact terminal reservation"),
            Store.ListDispatchReservationIdsPage({},1,History,Next,Error) &&
            History.Num()==1 && History[0]==DispatchId && Next==DispatchId);
        TestTrue(TEXT("A terminal flag alone is not an issued recovery order"),
            FOGGatheringDispatch::ReadAssignedParticipants(Store,Reserved,Error) &&
            !Reserved.Contains(ScoutId) && !Reserved.Contains(SpyId));
        FOGEntityId End;
        TestTrue(TEXT("A subsequent reservation page cannot repeat the same order"),
            Store.ListDispatchReservationIdsPage(Next,1,History,End,Error) && History.IsEmpty() && !End.IsValid());
        TestTrue(TEXT("Released recovery is no longer a reservation candidate"),
            Store.UpsertEntity(DispatchId,TEXT("dispatch"),100,
                TEXT("{\"mission_execution\":{\"recovering\":false}}"),Error) &&
            Store.ListDispatchReservationIdsPage({},1,History,Next,Error) && History.IsEmpty() && !Next.IsValid());

        TestEqual(
            TEXT("Dispatch result status is stored"),
            Resolved.Status,
            EOGDispatchStatus::Succeeded);

        TestEqual(
            TEXT("Dispatch keeps participant count"),
            Resolved.ParticipantEntityIds.Num(),
            2);
    }

    {
        FOGSQLiteWorldStore Store;
        FString Error;

        TestTrue(
            TEXT("Reopen database"),
            Store.Open(
                DatabasePath,
                Error));

        bool bFound = false;
        FOGDispatchRecord Stored;

        TestTrue(
            TEXT("Read dispatch after restart"),
            Store.TryReadDispatch(
                DispatchId,
                bFound,
                Stored,
                Error));

        TestTrue(
            TEXT("Dispatch survives restart"),
            bFound);

        TestEqual(
            TEXT("Dispatch type persists"),
            Stored.Type,
            EOGDispatchType::Espionage);

        TestEqual(
            TEXT("Dispatch participants persist"),
            Stored.ParticipantEntityIds.Num(),
            2);

        TestTrue(
            TEXT("Participant order is stable"),
            Stored.ParticipantEntityIds[0] == ScoutId &&
            Stored.ParticipantEntityIds[1] == SpyId);

        TestEqual(
            TEXT("Resolution seed persists"),
            Stored.ResolutionSeed,
            static_cast<int64>(123456));

        TestEqual(
            TEXT("Result payload persists"),
            Stored.ResultJson,
            FString(TEXT("{\"intel\":\"gate\"}")));
    }

    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGFactionArmyWarStateTest,
    "OfflineGame.WorldState.FactionWar.MinimalPersistentState",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGFactionArmyWarStateTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeStrategyTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("war.db"));

    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;

    TestTrue(
        TEXT("Open database"),
        Store.Open(
            DatabasePath,
            Error));

    const FOGEntityId FactionAId =
        FOGEntityId::NewId();
    const FOGEntityId FactionBId =
        FOGEntityId::NewId();
    const FOGEntityId CommanderId =
        FOGEntityId::NewId();
    const FOGEntityId LocationId =
        FOGEntityId::NewId();
    const FOGEntityId ArmyId =
        FOGEntityId::NewId();

    FOGFactionRecord FactionA;
    FactionA.FactionId = FactionAId;
    FactionA.Kind = TEXT("kingdom");
    FactionA.Population = 500000;

    FOGFactionRecord FactionB;
    FactionB.FactionId = FactionBId;
    FactionB.Kind = TEXT("domain");
    FactionB.Population = 800000;

    TestTrue(
        TEXT("Persist faction A"),
        Store.UpsertFaction(
            FactionA,
            0,
            Error));

    TestTrue(
        TEXT("Persist faction B"),
        Store.UpsertFaction(
            FactionB,
            0,
            Error));

    TestTrue(
        TEXT("Persist named commander"),
        PersistEntity(
            Store,
            CommanderId,
            TEXT("character_manifestation"),
            Error));

    FOGLocationRecord Location;
    Location.LocationId = LocationId;
    Location.Kind = TEXT("frontier");

    TestTrue(
        TEXT("Persist army location"),
        Store.UpsertLocation(
            Location,
            0,
            Error));

    FOGArmyRecord Army;
    Army.ArmyId = ArmyId;
    Army.FactionId = FactionAId;
    Army.LocationId = LocationId;
    Army.Headcount = 100000;
    Army.EffectivePower =
        FOGLargeNumber::FromInt64(2500000);
    Army.CommanderEntityIds.Add(
        CommanderId);

    TestTrue(
        TEXT("Persist aggregated army"),
        Store.UpsertArmy(
            Army,
            10,
            Error));

    bool bArmyFound = false;
    FOGArmyRecord StoredArmy;

    TestTrue(
        TEXT("Read aggregated army"),
        Store.TryReadArmy(
            ArmyId,
            bArmyFound,
            StoredArmy,
            Error));

    TestTrue(
        TEXT("Army exists"),
        bArmyFound);

    TestEqual(
        TEXT("Ordinary force remains aggregate headcount"),
        StoredArmy.Headcount,
        static_cast<int64>(100000));

    TestEqual(
        TEXT("Named commander remains individualized"),
        StoredArmy.CommanderEntityIds.Num(),
        1);

    FOGFactionWarService Service(Store);

    TestTrue(
        TEXT("Form alliance"),
        Service.FormAlliance(
            FactionAId,
            FactionBId,
            20,
            Error));

    FOGEntityId CanonA = FactionAId;
    FOGEntityId CanonB = FactionBId;

    if (CanonA.ToString().Compare(
            CanonB.ToString(),
            ESearchCase::CaseSensitive) > 0)
    {
        Swap(CanonA, CanonB);
    }

    bool bAllianceFound = false;
    FOGFactionLinkRecord Alliance;

    TestTrue(
        TEXT("Read alliance"),
        Store.TryReadFactionLink(
            CanonA,
            CanonB,
            EOGFactionLinkType::Alliance,
            bAllianceFound,
            Alliance,
            Error));

    TestTrue(
        TEXT("Alliance exists"),
        bAllianceFound && Alliance.bActive);

    TestTrue(
        TEXT("Provide support is an explicit directional state"),
        Service.SetSupport(
            FactionAId,
            FactionBId,
            true,
            25,
            Error));

    bool bSupportFound = false;
    FOGFactionLinkRecord Support;

    TestTrue(
        TEXT("Read support link"),
        Store.TryReadFactionLink(
            FactionAId,
            FactionBId,
            EOGFactionLinkType::Support,
            bSupportFound,
            Support,
            Error));

    TestTrue(
        TEXT("Support state is active"),
        bSupportFound && Support.bActive);

    FOGEntityId WarId;

    TestTrue(
        TEXT("War can be declared without Casus Belli/treaty prerequisite"),
        Service.DeclareWar(
            FactionAId,
            FactionBId,
            TEXT("capture_core"),
            FOGEntityId(),
            30,
            WarId,
            Error));

    bAllianceFound = false;
    Alliance = FOGFactionLinkRecord();

    TestTrue(
        TEXT("Read alliance after declaration"),
        Store.TryReadFactionLink(
            CanonA,
            CanonB,
            EOGFactionLinkType::Alliance,
            bAllianceFound,
            Alliance,
            Error));

    TestTrue(
        TEXT("Existing alliance record remains explicit"),
        bAllianceFound);

    TestFalse(
        TEXT("Declaring war breaks active alliance"),
        Alliance.bActive);

    bool bWarFound = false;
    FOGWarRecord War;

    TestTrue(
        TEXT("Read active war"),
        Store.TryReadWar(
            WarId,
            bWarFound,
            War,
            Error));

    TestTrue(
        TEXT("War exists"),
        bWarFound);

    TestEqual(
        TEXT("War is active"),
        War.Status,
        EOGWarStatus::Active);

    TestEqual(
        TEXT("War has two participants"),
        War.Participants.Num(),
        2);

    TestTrue(
        TEXT("Resolve only after actual world/strategic outcome"),
        Service.ResolveWar(
            WarId,
            EOGWarStatus::Resolved,
            100,
            TEXT("{\"outcome\":\"objective_completed\"}"),
            Error));

    bWarFound = false;
    War = FOGWarRecord();

    TestTrue(
        TEXT("Read resolved war"),
        Store.TryReadWar(
            WarId,
            bWarFound,
            War,
            Error));

    TestTrue(
        TEXT("Resolved war persists"),
        bWarFound);

    TestEqual(
        TEXT("War resolution state persists"),
        War.Status,
        EOGWarStatus::Resolved);

    TestEqual(
        TEXT("War end tick persists"),
        War.EndWorldTick,
        static_cast<int64>(100));

    TestEqual(
        TEXT("Resolution is concise state, not treaty document"),
        War.ResolutionJson,
        FString(TEXT("{\"outcome\":\"objective_completed\"}")));

    FOGWarRecord Replay = War;
    Replay.Participants.Swap(0, 1);
    TestTrue(TEXT("Terminal War replay ignores participant iteration order"),
        Store.UpsertWar(Replay, War.StartWorldTick, Error));
    Replay.ResolutionJson = TEXT("{\"outcome\":\"different\"}");
    TestFalse(TEXT("Same terminal tick cannot replace the decision"),
        Store.UpsertWar(Replay, War.StartWorldTick, Error));
    Replay = War;
    Replay.Participants[0].bPrimary = !Replay.Participants[0].bPrimary;
    TestFalse(TEXT("Same terminal tick cannot replace participant authority"),
        Store.UpsertWar(Replay, War.StartWorldTick, Error));
    Replay = War;
    Replay.ObjectiveType = TEXT("different_objective");
    TestFalse(TEXT("Same terminal tick cannot replace the objective"),
        Store.UpsertWar(Replay, War.StartWorldTick, Error));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGWarDeclarationDoesNotInventAllianceTest,
    "OfflineGame.WorldState.FactionWar.DeclareWarDoesNotInventAllianceHistory",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGWarDeclarationDoesNotInventAllianceTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeStrategyTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("no_fake_alliance.db"));

    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;

    TestTrue(
        TEXT("Open database"),
        Store.Open(
            DatabasePath,
            Error));

    const FOGEntityId FactionAId =
        FOGEntityId::NewId();
    const FOGEntityId FactionBId =
        FOGEntityId::NewId();

    FOGFactionRecord A;
    A.FactionId = FactionAId;
    A.Kind = TEXT("a");

    FOGFactionRecord B;
    B.FactionId = FactionBId;
    B.Kind = TEXT("b");

    TestTrue(
        TEXT("Persist faction A"),
        Store.UpsertFaction(A, 0, Error));

    TestTrue(
        TEXT("Persist faction B"),
        Store.UpsertFaction(B, 0, Error));

    FOGFactionWarService Service(Store);
    FOGEntityId WarId;

    TestTrue(
        TEXT("Declare war between never-allied factions"),
        Service.DeclareWar(
            FactionAId,
            FactionBId,
            TEXT("conquest"),
            FOGEntityId(),
            10,
            WarId,
            Error));

    FOGEntityId CanonA = FactionAId;
    FOGEntityId CanonB = FactionBId;
    if (CanonA.ToString().Compare(
            CanonB.ToString(),
            ESearchCase::CaseSensitive) > 0)
    {
        Swap(CanonA, CanonB);
    }

    bool bAllianceFound = true;
    FOGFactionLinkRecord Alliance;

    TestTrue(
        TEXT("Alliance lookup succeeds"),
        Store.TryReadFactionLink(
            CanonA,
            CanonB,
            EOGFactionLinkType::Alliance,
            bAllianceFound,
            Alliance,
            Error));

    TestFalse(
        TEXT("War declaration does not fabricate inactive alliance history"),
        bAllianceFound);

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDispatchKnowledgeAdmissionTest,
    "OfflineGame.WorldState.Dispatch.ExactSavedKnowledgeAdmission",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDispatchKnowledgeAdmissionTest::RunTest(const FString&)
{
    const FString Directory=MakeStrategyTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    FString Error;
    FOGSQLiteWorldStore Store;
    if (!Store.Open(FPaths::Combine(Directory,TEXT("dispatch-knowledge.db")),Error)) return false;

    FOGDispatchRecord Order;
    Order.DispatchId=FOGEntityId::NewId();
    Order.OwnerEntityId=FOGEntityId::NewId();
    Order.Type=EOGDispatchType::Reconnaissance;
    Order.TargetEntityId=FOGEntityId::NewId();
    Order.ParticipantEntityIds={Order.OwnerEntityId};
    Order.StartWorldTick=1;
    Order.ResolveWorldTick=10;
    FOGLocationRecord Target;
    Target.LocationId=Order.TargetEntityId;
    Target.Kind=TEXT("region");
    Target.bPhysicallyAccessible=true;
    if (!PersistEntity(Store,Order.OwnerEntityId,TEXT("ruler"),Error) || !Store.UpsertLocation(Target,0,Error))
        return false;

    const FOGContentId Definition(TEXT("test:dispatch.knowledge"));
    const auto Write=[](const TSharedRef<FJsonObject>& Json)
    {
        FString Out;
        FJsonSerializer::Serialize(Json,TJsonWriterFactory<>::Create(&Out));
        return Out;
    };
    const FOGEntityId HoldingOrigin=FOGEntityId::NewId();
    const auto Evaluate=[&](bool Reveal,double Level,const FString& FactKey,const FString& Belief,
        double Confidence,FOGDispatchResolutionResult& Result,bool bMatchOrigin=true,
        const TSet<FOGEntityId>* LaunchBaseline=nullptr,FName RequiredEvent=NAME_None)
    {
        auto Plan=MakeShared<FJsonObject>();
        Plan->SetStringField(TEXT("origin"),(bMatchOrigin?HoldingOrigin:FOGEntityId::NewId()).ToString());
        Plan->SetStringField(TEXT("target"),Order.TargetEntityId.ToString());
        Plan->SetNumberField(TEXT("type"),static_cast<int32>(Order.Type));
        Plan->SetStringField(TEXT("skill_id"),TEXT(""));
        Plan->SetStringField(TEXT("skill_state"),TEXT("None"));
        Plan->SetStringField(TEXT("summary"),TEXT("Surveyed"));
        Plan->SetBoolField(TEXT("transfer"),false);
        Plan->SetStringField(TEXT("resource"),TEXT(""));
        Plan->SetStringField(TEXT("resource_name"),TEXT(""));
        Plan->SetStringField(TEXT("amount"),TEXT("0"));
        Plan->SetBoolField(TEXT("reveal_location"),Reveal);
        Plan->SetNumberField(TEXT("knowledge_level"),Level);
        Plan->SetStringField(TEXT("knowledge_fact"),FactKey);
        Plan->SetStringField(TEXT("knowledge_summary"),FactKey==TEXT("None") ? TEXT("") : TEXT("Evidence"));
        Plan->SetStringField(TEXT("knowledge_belief"),Belief);
        Plan->SetNumberField(TEXT("knowledge_confidence"),Confidence);
        const FString Encoded=Write(Plan);
        auto Envelope=MakeShared<FJsonObject>();
        Envelope->SetStringField(TEXT("definition_id"),Definition.ToString());
        Envelope->SetStringField(TEXT("authored_plan"),Encoded);
        FOGDispatchResolutionContext Policy;
        Policy.AbortPolicyJson=Write(Envelope);
        auto& Constraint=Policy.HardConstraints.AddDefaulted_GetRef();
        Constraint.ConstraintId=Definition; Constraint.StateJson=Encoded;
        auto& Objective=Policy.MandatoryObjectives.AddDefaulted_GetRef();
        Objective.ObjectiveId=FOGContentId(TEXT("test:survey"));
        Objective.TargetEntityId=Order.TargetEntityId;
        Objective.bMandatory=true;
        auto ObjectiveSpec=MakeShared<FJsonObject>();
        ObjectiveSpec->SetStringField(TEXT("name"),TEXT("Survey"));
        ObjectiveSpec->SetStringField(TEXT("target_event"),RequiredEvent.ToString());
        ObjectiveSpec->SetBoolField(TEXT("requires_access"),true);
        ObjectiveSpec->SetBoolField(TEXT("allow_prior"),false);
        Objective.StateJson=Write(ObjectiveSpec);
        const auto ReceiptId=FOGEntityId::NewId();
        TOptional<EOGLocationKnowledgeLevel> Discovery;
        TOptional<FOGKnowledgeFactRecord> Knowledge;
        if (!OGDispatchAuthored::Evaluate(Store,Order,Policy,HoldingOrigin,ReceiptId,10,false,true,{},Result,Discovery,Knowledge,Error,LaunchBaseline)) return false;
        if (!Discovery.IsSet() && !Knowledge.IsSet()) return true;
        if (Knowledge.IsSet())
        {
            FOGKnowledgeFactRecord Prior;
            bool Found=false;
            if (!Store.TryReadKnowledgeFact(Order.OwnerEntityId,Knowledge.GetValue().FactKey,Order.TargetEntityId,Found,Prior,Error) ||
                !TestFalse(TEXT("Evaluation alone cannot publish its knowledge consequence"),Found)) return false;
        }
        FOGWorldEvent Receipt;
        Receipt.EventId=ReceiptId; Receipt.EventType=TEXT("dispatch.authored_resolved");
        Receipt.PrimaryEntity=Order.OwnerEntityId; Receipt.RelatedEntities={Order.TargetEntityId};
        Receipt.WorldTick=10; Receipt.PayloadJson=Result.ResultJson;
        return Store.AppendWorldEvent(Receipt,Error) &&
            (!Knowledge.IsSet() || Store.UpsertKnowledgeFact(Knowledge.GetValue(),Error)) &&
            (!Discovery.IsSet() || FOGSharedWorldStateService(Store).RecordLocationDiscovery(Order.OwnerEntityId,Order.TargetEntityId,
                Discovery.GetValue(),10,Error,ReceiptId));
    };

    FOGDispatchResolutionResult Result;
    const FName SearchWitness(TEXT("test.dispatch.search"));
    FOGWorldEvent Prior;
    Prior.EventId=FOGEntityId::NewId(); Prior.EventType=SearchWitness;
    Prior.PrimaryEntity=Order.TargetEntityId; Prior.WorldTick=Order.StartWorldTick;
    if (!Store.AppendWorldEvent(Prior,Error)) return false;
    auto* Authored=NewObject<UOGGatheringDispatchDefinition>();
    Authored->TargetLocationId=Order.TargetEntityId;
    Authored->Objectives.AddDefaulted_GetRef().TargetEventType=SearchWitness;
    TArray<FOGEntityId> PriorIds;
    if (!Store.BeginTransaction(Error) ||
        !OGDispatchAuthored::CaptureLaunchEvidence(Store,*Authored,Order.StartWorldTick,PriorIds,Error) ||
        !Store.CommitTransaction(Error)) return false;
    TestTrue(TEXT("Capture pre-launch same-tick evidence"),PriorIds.Num()==1 && PriorIds[0]==Prior.EventId);
    TSet<FOGEntityId> Baseline;
    for (const auto& Id : PriorIds) Baseline.Add(Id);
    TestTrue(TEXT("Earlier same-tick evidence does not settle a new objective"),
        Evaluate(false,0,TEXT("None"),TEXT("None"),-1,Result,true,&Baseline,SearchWitness) && !Result.bSucceeded);
    auto After=Prior; After.EventId=FOGEntityId::NewId();
    if (!Store.AppendWorldEvent(After,Error)) return false;
    TestTrue(TEXT("New same-tick evidence may settle when the launch baseline proves it"),
        Evaluate(false,0,TEXT("None"),TEXT("None"),-1,Result,true,&Baseline,SearchWitness) && Result.bSucceeded);
    TestTrue(TEXT("Legacy orders do not guess historical same-tick precedence"),
        Evaluate(false,0,TEXT("None"),TEXT("None"),-1,Result,true,nullptr,SearchWitness) && !Result.bSucceeded);
    TestFalse(TEXT("Reject a different effect origin even when the holding origin is accessible"),
        Evaluate(false,0,TEXT("None"),TEXT("None"),-1,Result,false));
    TestFalse(TEXT("Reject a fractional saved discovery level"),
        Evaluate(true,2.5,TEXT("None"),TEXT("None"),-1,Result));
    TestFalse(TEXT("Reject an unapproved belief with an active fact"),
        Evaluate(false,0,TEXT("test.news"),TEXT("incorrect"),7500,Result));
    TestFalse(TEXT("Reject fractional confidence even when it would round to an allowed amount"),
        Evaluate(false,0,TEXT("test.news"),TEXT("estimated"),7500.5,Result));
    TestFalse(TEXT("Do not admit the separately owned location knowledge key as a generic fact"),
        Evaluate(false,0,FOGSharedWorldStateService::LocationKnowledgeFactKey().ToString(),TEXT("confirmed"),7500,Result));
    TestTrue(TEXT("Legacy single-participant plans with inactive knowledge use the original default sentinel"),
        Evaluate(false,0,TEXT("None"),TEXT("None"),-1,Result) && Result.bSucceeded);
    TestTrue(TEXT("An exact actual location revelation remains admitted"),
        Evaluate(true,2,TEXT("None"),TEXT("None"),-1,Result) && Result.bSucceeded);
    TestTrue(TEXT("An exact actual general report can publish its staged fact with the receipt"),
        Evaluate(false,0,TEXT("test.news"),TEXT("estimated"),7500,Result) && Result.bSucceeded);
    bool bReportFactFound=false;
    FOGKnowledgeFactRecord ReportFact;
    TestTrue(TEXT("The published fact retains its actual immutable report"),
        Store.TryReadKnowledgeFact(Order.OwnerEntityId,TEXT("test.news"),Order.TargetEntityId,
            bReportFactFound,ReportFact,Error) && bReportFactFound && ReportFact.SourceEventId.IsValid());
    bool bReportFound=false;
    FOGWorldEvent ReportEvidence;
    TestTrue(TEXT("Actual report evidence names the exact typed observed fact"),
        Store.TryReadWorldEvent(ReportFact.SourceEventId,bReportFound,ReportEvidence,Error) && bReportFound &&
            ReportEvidence.RelatedEntities.Contains(Order.TargetEntityId) &&
            ReportEvidence.PayloadJson.Contains(TEXT("\"recorded_fact\"")));
    bool bKnown=false;
    EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
    TestTrue(TEXT("The actual exact level was persisted"),
        FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Order.OwnerEntityId,Order.TargetEntityId,bKnown,Level,Error) &&
        bKnown && Level==EOGLocationKnowledgeLevel::Located);
    FOGKnowledgeFactRecord Fact;
    TestTrue(TEXT("Discovery retains the actual Dispatch receipt and evidence tick"),
        Store.TryReadKnowledgeFact(Order.OwnerEntityId,FOGSharedWorldStateService::LocationKnowledgeFactKey(),
            Order.TargetEntityId,bKnown,Fact,Error) && bKnown && Fact.SourceEventId.IsValid() &&
            Fact.bHasEvidenceWorldTick && Fact.EvidenceWorldTick==10);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDispatchOrderedRoleTest,
    "OfflineGame.WorldState.Dispatch.SelectsActualOrderedRolesWithoutInventingPartyMembers",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDispatchOrderedRoleTest::RunTest(const FString&)
{
    const FString Directory=MakeStrategyTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    FString Error;
    const auto Ruler=FOGEntityId::NewId(),Territory=FOGEntityId::NewId(),Site=FOGEntityId::NewId();
    const auto Courier=FOGEntityId::NewId(),Guide=FOGEntityId::NewId(),Bystander=FOGEntityId::NewId();
    if (!Store.Open(FPaths::Combine(Directory,TEXT("dispatch-roles.db")),Error) ||
        !PersistEntity(Store,Ruler,TEXT("ruler"),Error) || !PersistEntity(Store,Territory,TEXT("territory"),Error) ||
        !PersistEntity(Store,Site,TEXT("location"),Error) || !PersistEntity(Store,Courier,TEXT("npc"),Error) ||
        !PersistEntity(Store,Guide,TEXT("npc"),Error) || !PersistEntity(Store,Bystander,TEXT("npc"),Error) ||
        !Store.SetResourceBalance(Guide,FOGContentId(TEXT("test:map")),1,Error) ||
        !Store.SetResourceBalance(Courier,FOGContentId(TEXT("test:letter")),1,Error)) return false;
    auto* Definition=NewObject<UOGGatheringDispatchDefinition>();
    Definition->LocationId=Definition->TargetLocationId=Site;
    Definition->MaximumPartySize=3;
    auto& Objective=Definition->Objectives.AddDefaulted_GetRef();
    Objective.ObjectiveId=FOGContentId(TEXT("test:delivery"));
    Objective.MinimumQualifiedParticipants=1;
    Objective.ParticipantRequirementJson=TEXT("{\"all\":[")
        TEXT("{\"source\":\"resource\",\"entity\":\"actor\",\"id\":\"test:letter\",\"op\":\"gte\",\"value\":\"1\"},")
        TEXT("{\"source\":\"resource\",\"entity\":\"participant_1\",\"id\":\"test:map\",\"op\":\"gte\",\"value\":\"1\"}]}");
    OGDispatchAuthored::FPartyShape Shape;
    TestTrue(TEXT("A named second slot requires two real participants"),
        OGDispatchAuthored::DescribePartyShape(*Definition,Shape,Error) && Shape.Minimum==2 &&
        Shape.QualificationSlots.Num()==1 && Shape.QualificationSlots[0]==1);
    TArray<FOGEntityId> Selected;
    TestTrue(TEXT("The guide occupies slot one even when offered first; the courier supplies the other requirement"),
        OGDispatchAuthored::SelectOrderedParty(Store,*Definition,Ruler,Territory,1,{Guide,Bystander,Courier},Selected,Error) &&
        Selected.Num()==2 && Selected[0]==Courier && Selected[1]==Guide);
    FOGGatheringDispatchQuote Quote;
    Quote.RulerId=Ruler;
    Quote.TerritoryId=Territory;
    Quote.ParticipantIds=Selected;
    bool Qualified=false;
    TestTrue(TEXT("Explicit confirmation sees the same roles as selection"),
        OGDispatchAuthored::CheckQualification(Store,*Definition,Quote,1,Qualified,Error) && Qualified);
    Quote.ParticipantIds={Guide,Courier};
    TestTrue(TEXT("A manual reordering cannot inherit the previous qualification"),
        OGDispatchAuthored::CheckQualification(Store,*Definition,Quote,1,Qualified,Error) && !Qualified);
    TestTrue(TEXT("An unsatisfied roster produces no made-up substitute"),
        OGDispatchAuthored::SelectOrderedParty(Store,*Definition,Ruler,Territory,1,{Bystander,Courier},Selected,Error) &&
        Selected.IsEmpty());
    auto& Stage=Definition->MissionStages.AddDefaulted_GetRef();
    Stage.FacilityOutcomesJson=TEXT("[{\"workers\":[\"$participant_2\"],\"label\":\"participant_90\"}]");
    TestTrue(TEXT("A consequence list binds a role; an unrelated literal does not"),
        OGDispatchAuthored::DescribePartyShape(*Definition,Shape,Error) && Shape.Minimum==3 &&
        Shape.QualificationSlots.Num()==1);
    Stage.ResourceTransfers.AddDefaulted_GetRef().DestinationBinding=TEXT("participant_3");
    TestFalse(TEXT("Reject a transfer to an impossible seat before any order can be issued"),
        OGDispatchAuthored::DescribePartyShape(*Definition,Shape,Error));
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDispatchMilestoneReceiptTest,
    "OfflineGame.WorldState.Dispatch.MilestonesUseCommittedEvidence",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDispatchMilestoneReceiptTest::RunTest(const FString&)
{
    const FString Directory=MakeStrategyTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    const FString Database=FPaths::Combine(Directory,TEXT("dispatch-stage.db"));
    FString Error;
    FOGSQLiteWorldStore Store;
    if (!Store.Open(Database,Error)) return false;
    FOGDispatchRecord Order;
    Order.DispatchId=FOGEntityId::NewId(); Order.OwnerEntityId=FOGEntityId::NewId();
    Order.TargetEntityId=FOGEntityId::NewId(); Order.ParticipantEntityIds={FOGEntityId::NewId()};
    Order.StartWorldTick=11; Order.ResolveWorldTick=16;
    if (!PersistEntity(Store,Order.OwnerEntityId,TEXT("ruler"),Error) ||
        !PersistEntity(Store,Order.TargetEntityId,TEXT("location"),Error) ||
        !PersistEntity(Store,Order.DispatchId,TEXT("dispatch"),Error) ||
        !PersistEntity(Store,Order.ParticipantEntityIds[0],TEXT("npc"),Error)) return false;
    auto Plan=MakeShared<FJsonObject>();
    auto Stage=MakeShared<FJsonObject>();
    Stage->SetStringField(TEXT("stage_id"),TEXT("test:survey"));
    Stage->SetStringField(TEXT("objective_id"),TEXT("test:record"));
    Stage->SetStringField(TEXT("offset_world_ticks_exact"),TEXT("2"));
    Plan->SetArrayField(TEXT("mission_stages"),{MakeShared<FJsonValueObject>(Stage)});
    auto Mission=MakeShared<FJsonObject>();
    Mission->SetBoolField(TEXT("aborted"),false);
    Mission->SetObjectField(TEXT("stage_outcomes"),MakeShared<FJsonObject>());
    TestTrue(TEXT("A due milestone may be unsettled before execution"),
        OGDispatchAuthored::BindMissionEvidence(Store,Order,*Plan,Mission,13,Error));
    TestFalse(TEXT("The deadline cannot jump over missing earlier work"),
        OGDispatchAuthored::BindMissionEvidence(Store,Order,*Plan,Mission,16,Error));

    FOGWorldEvent Event;
    Event.EventId=FOGEntityId::NewId(); Event.EventType=TEXT("world.strategic_resolved");
    Event.WorldTick=13; Event.PrimaryEntity=Order.OwnerEntityId;
    Event.RelatedEntities={Order.DispatchId,Order.TargetEntityId,Order.ParticipantEntityIds[0]};
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("receipt_event_id"),Event.EventId.ToString());
    Payload->SetStringField(TEXT("system"),TEXT("dispatch"));
    Payload->SetStringField(TEXT("stage_id"),TEXT("test:survey"));
    Payload->SetStringField(TEXT("objective_id"),TEXT("test:record"));
    Payload->SetStringField(TEXT("world_tick_exact"),TEXT("13"));
    Payload->SetBoolField(TEXT("completed"),false);
    Payload->SetBoolField(TEXT("aborted"),false);
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
        !Store.AppendWorldEvent(Event,Error)) return false;
    Store.Close();
    if (!Store.Open(Database,Error)) return false;
    Payload->SetBoolField(TEXT("completed"),true);
    Mission->GetObjectField(TEXT("stage_outcomes"))->SetObjectField(TEXT("test:survey"),Payload);
    TestTrue(TEXT("Reload can rejoin the original journal receipt"),
        OGDispatchAuthored::BindMissionEvidence(Store,Order,*Plan,Mission,16,Error));
    TestFalse(TEXT("A mutable completion flag cannot reverse a failed milestone"),
        Mission->GetObjectField(TEXT("stage_outcomes"))->GetObjectField(TEXT("test:survey"))->GetBoolField(TEXT("completed")));
    TestFalse(TEXT("A future receipt cannot settle an earlier observation"),
        OGDispatchAuthored::BindMissionEvidence(Store,Order,*Plan,Mission,12,Error));
    Mission->SetBoolField(TEXT("aborted"),true);
    TestFalse(TEXT("Abort requires its actual receipt"),
        OGDispatchAuthored::BindMissionEvidence(Store,Order,*Plan,Mission,16,Error));
    Mission->SetBoolField(TEXT("aborted"),false);
    Order.DispatchId=FOGEntityId::NewId();
    TestFalse(TEXT("A different order cannot consume this receipt"),
        OGDispatchAuthored::BindMissionEvidence(Store,Order,*Plan,Mission,16,Error));
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDispatchReturnEvidenceTest,
    "OfflineGame.WorldState.Dispatch.ReturnEvidenceBindsPartyAndDeadline",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDispatchReturnEvidenceTest::RunTest(const FString&)
{
    const FString Directory=MakeStrategyTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    const FString Database=FPaths::Combine(Directory,TEXT("dispatch-return.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!Store.Open(Database,Error)) return false;
    FOGDispatchRecord Order;
    Order.DispatchId=FOGEntityId::NewId(); Order.OwnerEntityId=FOGEntityId::NewId();
    Order.TargetEntityId=FOGEntityId::NewId(); Order.ParticipantEntityIds={FOGEntityId::NewId()};
    Order.StartWorldTick=11; Order.ResolveWorldTick=16; Order.Type=EOGDispatchType::Gathering;
    Order.AbortPolicyJson=TEXT("{\"definition_id\":\"test:collection\"}");
    const auto Schedule=FOGEntityId::NewId();
    if (!PersistEntity(Store,Order.OwnerEntityId,TEXT("ruler"),Error) ||
        !PersistEntity(Store,Order.ParticipantEntityIds[0],TEXT("npc"),Error) ||
        !PersistEntity(Store,Order.DispatchId,TEXT("dispatch"),Error)) return false;
    FOGWorldEvent Event;
    Event.EventId=FOGEntityId::NewId(); Event.EventType=TEXT("dispatch.return_ordered");
    Event.WorldTick=12; Event.PrimaryEntity=Order.OwnerEntityId;
    Event.RelatedEntities={Order.DispatchId,Order.ParticipantEntityIds[0]};
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("dispatch_id"),Order.DispatchId.ToString());
    Payload->SetStringField(TEXT("deadline_schedule_id"),Schedule.ToString());
    Payload->SetStringField(TEXT("expected_return_world_tick_exact"),TEXT("16"));
    Payload->SetStringField(TEXT("reviewed_revision_exact"),TEXT("0"));
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
        !Store.AppendWorldEvent(Event,Error)) return false;
    FOGWorldEvent Recall; int64 Revision=-1;
    TestFalse(TEXT("A stray event is not a return instruction"),
        OGDispatchAuthored::ReadRecall(Store,Order,Schedule,16,Recall,Revision,Error));
    const FString State=FString::Printf(TEXT("{\"dispatch_recall_id\":\"%s\"}"),*Event.EventId.ToString());
    if (!Store.UpsertEntity(Order.DispatchId,TEXT("dispatch"),11,State,Error)) return false;
    Store.Close();
    if (!Store.Open(Database,Error)) return false;
    TestFalse(TEXT("The order cannot use a different deadline"),
        OGDispatchAuthored::ReadRecall(Store,Order,FOGEntityId::NewId(),16,Recall,Revision,Error));
    TestFalse(TEXT("An earlier observation cannot consume a later return"),
        OGDispatchAuthored::ReadRecall(Store,Order,Schedule,11,Recall,Revision,Error));
    TestTrue(TEXT("The exact return survives a reopen"),
        OGDispatchAuthored::ReadRecall(Store,Order,Schedule,16,Recall,Revision,Error) &&
        Recall.EventId==Event.EventId && Revision==0);
    FOGDispatchResolutionContext Policy;
    Policy.AbortPolicyJson=Order.AbortPolicyJson;
    auto& Objective=Policy.MandatoryObjectives.AddDefaulted_GetRef();
    Objective.DispatchId=Order.DispatchId; Objective.ObjectiveId=FOGContentId(TEXT("test:collection"));
    Objective.TargetEntityId=Order.TargetEntityId; Objective.bMandatory=true;
    FOGDispatchResolutionResult Result;
    TestTrue(TEXT("A recalled collection never produces a success or a second transfer"),
        OGDispatchAuthored::SettleRecall(Store,Order,Policy,Recall,false,Result,Error) &&
        !Result.bSucceeded && Result.OutcomeState==TEXT("recalled") && Result.ResultJson.Contains(TEXT("delivered_exact")));
    Order.ParticipantEntityIds[0]=FOGEntityId::NewId();
    TestFalse(TEXT("A different party cannot use the return instruction"),
        OGDispatchAuthored::ReadRecall(Store,Order,Schedule,16,Recall,Revision,Error));
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

#endif
