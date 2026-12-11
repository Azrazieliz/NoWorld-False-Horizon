#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGDomainCoreService.h"
#include "World/OGProjectService.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "sqlite/sqlite3.h"

namespace
{
FString MakeDomainCoreTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(
            EGuidFormats::Digits));
}

bool PersistCoreTestRuler(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& RulerId,
    FString& Error)
{
    return Store.UpsertEntity(
        RulerId,
        TEXT("ruler"),
        0,
        TEXT("{}"),
        Error);
}

bool PersistCoreTestTerritory(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& RulerId,
    const FOGEntityId& LocationId,
    const FOGEntityId& TerritoryId,
    FString& Error)
{
    FOGLocationRecord Location;
    Location.LocationId =
        LocationId;
    Location.Kind =
        FName(TEXT("region"));

    if (!Store.UpsertLocation(
            Location,
            0,
            Error))
    {
        return false;
    }

    FOGTerritoryRecord Territory;
    Territory.TerritoryId =
        TerritoryId;
    Territory.RulerId =
        RulerId;
    Territory.RootLocationId =
        LocationId;
    Territory.bMainTerritory =
        false;
    Territory.Population =
        100;
    Territory.ControlState =
        FName(TEXT("controlled"));

    return Store.UpsertTerritory(
        Territory,
        0,
        Error);
}

FOGDomainCoreRecord MakeAwakenedCore(
    const FOGEntityId& CoreId,
    const FOGEntityId& TerritoryId,
    const FOGEntityId& RulerId,
    const FOGContentId& ConceptId,
    int32 Grade,
    int64 Durability)
{
    FOGDomainCoreRecord Core;
    Core.CoreId =
        CoreId;
    Core.TerritoryId =
        TerritoryId;
    Core.ControllerRulerId =
        RulerId;
    Core.Lifecycle =
        EOGDomainCoreLifecycle::Awakened;
    Core.CurrentDurability =
        FOGLargeNumber::FromInt64(
            Durability);
    Core.MaxDurability =
        FOGLargeNumber::FromInt64(
            Durability);

    FOGDomainCoreAspect Aspect;
    Aspect.AspectId =
        ConceptId;
    Aspect.Grade =
        Grade;
    Core.Aspects.Add(
        Aspect);
    return Core;
}
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDomainCoreWriterNestedAtomicityTest,
    "OfflineGame.DomainCore.Persistence.ConceptFailureRollsBackOnlyCoreWrite",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGDomainCoreWriterNestedAtomicityTest::RunTest(const FString&)
{
    const FString Directory = MakeDomainCoreTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    const FString Path = FPaths::Combine(Directory, TEXT("core_writer.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open canonical store"), Store.Open(Path, Error))) return false;
    const auto Ruler = FOGEntityId::NewId(), Location = FOGEntityId::NewId();
    const auto Territory = FOGEntityId::NewId(), CoreId = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Persist Territory for the Core"),
        PersistCoreTestRuler(Store, Ruler, Error) &&
        PersistCoreTestTerritory(Store, Ruler, Location, Territory, Error))) return false;
    auto Core = MakeAwakenedCore(CoreId, Territory, Ruler, FOGContentId(TEXT("test:concept.original")), 4, 100);
    if (!TestTrue(TEXT("Persist original Core"), Store.UpsertDomainCore(Core, 10, Error))) return false;

    bool bFound = false;
    FName Kind;
    FString State;
    int64 RevisionBefore = 0;
    if (!TestTrue(TEXT("Read original entity revision"),
        Store.TryReadEntity(CoreId, bFound, Kind, State, RevisionBefore, Error) && bFound)) return false;

    // Reject the final Concept projection after the Core and Aspect writes.
    sqlite3* Raw = nullptr;
    FTCHARToUTF8 PathUtf8(*Path);
    const bool bOpened = sqlite3_open_v2(PathUtf8.Get(), &Raw, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK;
    const bool bInjected = bOpened && sqlite3_exec(Raw,
        "CREATE TRIGGER reject_test_concept BEFORE INSERT ON domain_core_concepts "
        "WHEN NEW.concept_content_id='test:concept.reject_fixture' "
        "BEGIN SELECT RAISE(ABORT,'fixture Concept rejected'); END;",
        nullptr, nullptr, nullptr) == SQLITE_OK;
    if (Raw) sqlite3_close(Raw);
    if (!TestTrue(TEXT("Install isolated fixture rejection"), bInjected)) return false;

    const auto Sibling = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Stage unrelated parent mutation"),
        Store.BeginTransaction(Error) && PersistCoreTestRuler(Store, Sibling, Error))) return false;
    Core.CurrentDurability = FOGLargeNumber::FromInt64(75);
    Core.Aspects[0].AspectId = FOGContentId(TEXT("test:concept.reject_fixture"));
    TestFalse(TEXT("Reject failed Concept projection"), Store.UpsertDomainCore(Core, 11, Error));
    TestTrue(TEXT("Reached late Concept failure"), Error.Contains(TEXT("fixture Concept rejected")));
    if (!TestTrue(TEXT("Unrelated parent mutation still commits"), Store.CommitTransaction(Error))) return false;

    FOGDomainCoreRecord Retained;
    TestTrue(TEXT("Persisted Core retains original durability and Aspect"),
        Store.TryReadDomainCore(CoreId, bFound, Retained, Error) && bFound &&
        Retained.CurrentDurability == FOGLargeNumber::FromInt64(100) &&
        Retained.Aspects.Num() == 1 && Retained.Aspects[0].AspectId == FOGContentId(TEXT("test:concept.original")));
    int64 RevisionAfter = 0;
    TestTrue(TEXT("Rejected Core write retains old revision"),
        Store.TryReadEntity(CoreId, bFound, Kind, State, RevisionAfter, Error) && bFound && RevisionBefore == RevisionAfter);
    TestTrue(TEXT("Parent entity survives rejection"),
        Store.TryReadEntity(Sibling, bFound, Kind, State, RevisionAfter, Error) && bFound);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDomainCoreFusionLineageTest,
    "OfflineGame.DomainCore.Fusion.AsymmetricConceptsLineageAndHeartLoss",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGDomainCoreFusionLineageTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeDomainCoreTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("fusion.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open schema-9 database"),
        Store.Open(
            DatabasePath,
            Error));
    TestEqual(
        TEXT("Schema version is current"),
        Store.GetSchemaVersion(
            Error),
        FOGSQLiteWorldStore::LatestSchemaVersion());

    const FOGEntityId RulerId =
        FOGEntityId::NewId();
    const FOGEntityId LocationA =
        FOGEntityId::NewId();
    const FOGEntityId LocationB =
        FOGEntityId::NewId();
    const FOGEntityId TerritoryA =
        FOGEntityId::NewId();
    const FOGEntityId TerritoryB =
        FOGEntityId::NewId();
    const FOGEntityId CoreAId =
        FOGEntityId::NewId();
    const FOGEntityId CoreBId =
        FOGEntityId::NewId();

    TestTrue(
        TEXT("Persist fusion-test Ruler"),
        PersistCoreTestRuler(
            Store,
            RulerId,
            Error));
    TestTrue(
        TEXT("Persist absorber Territory"),
        PersistCoreTestTerritory(
            Store,
            RulerId,
            LocationA,
            TerritoryA,
            Error));
    TestTrue(
        TEXT("Persist absorbed Territory"),
        PersistCoreTestTerritory(
            Store,
            RulerId,
            LocationB,
            TerritoryB,
            Error));

    FOGDomainCoreRecord CoreA =
        MakeAwakenedCore(
            CoreAId,
            TerritoryA,
            RulerId,
            FOGContentId(
                TEXT("test:concept.time")),
            2,
            1000);
    FOGDomainCoreRecord CoreB =
        MakeAwakenedCore(
            CoreBId,
            TerritoryB,
            RulerId,
            FOGContentId(
                TEXT("test:concept.ice")),
            3,
            800);

    TestTrue(
        TEXT("Persist absorber Core"),
        Store.UpsertDomainCore(
            CoreA,
            10,
            Error));
    TestTrue(
        TEXT("Persist absorbed Core"),
        Store.UpsertDomainCore(
            CoreB,
            10,
            Error));

    FOGDomainCoreService Service(
        Store);
    TestTrue(
        TEXT("Activate absorber Domain heart"),
        Service.ActivateAwakenedCoreAsHeart(
            CoreAId,
            10,
            Error));
    TestTrue(
        TEXT("Activate absorbed Domain heart"),
        Service.ActivateAwakenedCoreAsHeart(
            CoreBId,
            10,
            Error));

    FOGDomainCoreFusionRequest Request;
    Request.AbsorberCoreId =
        CoreAId;
    Request.AbsorbedCoreId =
        CoreBId;
    Request.SynthesisRuleId =
        FOGContentId(
            TEXT("test:core_synthesis.time_ice"));
    Request.ResolutionSeed =
        0x5120;
    Request.OutcomeKind =
        FName(TEXT("stable_synthesis"));
    Request.InstabilityStateJson =
        TEXT("{\"stability\":\"stable\"}");

    FOGDomainCoreSynthesisConcept Synthesized;
    Synthesized.ConceptId =
        FOGContentId(
            TEXT("test:concept.time_frozen"));
    Synthesized.Grade = 1;
    Synthesized.StateJson =
        TEXT("{\"family\":\"time_freeze\"}");
    Request.SynthesizedConcepts.Add(
        Synthesized);

    FOGDomainCoreFusionRecord Fusion;
    for (const FOGContentId& RetainedId : {CoreA.Aspects[0].AspectId, CoreB.Aspects[0].AspectId})
    {
        auto Invalid = Request;
        Invalid.SynthesizedConcepts[0].ConceptId = RetainedId;
        TestFalse(TEXT("Reject additive synthesis that would overwrite either retained Concept"),
            Service.FuseCores(Invalid, 20, Fusion, Error));
        TArray<FOGDomainCoreFusionRecord> CommittedFusions;
        TestTrue(TEXT("Rejected synthesis creates no fusion history"),
            Store.ListDomainCoreFusionsForResult(CoreAId, CommittedFusions, Error) && CommittedFusions.IsEmpty());
    }
    TestTrue(
        TEXT("Fuse Core A absorbing Core B"),
        Service.FuseCores(
            Request,
            20,
            Fusion,
            Error));

    TestTrue(
        TEXT("Asymmetric fusion result remains absorber"),
        Fusion.ResultCoreId ==
            CoreAId);
    TestTrue(
        TEXT("Fusion persists absorber order"),
        Fusion.AbsorberCoreId ==
            CoreAId);
    TestTrue(
        TEXT("Fusion persists absorbed order"),
        Fusion.AbsorbedCoreId ==
            CoreBId);
    TestEqual(
        TEXT("Fusion seed is deterministic provenance"),
        Fusion.ResolutionSeed,
        static_cast<int64>(0x5120));

    bool bCoreFound = false;
    FOGDomainCoreRecord AbsorbedAfter;
    TestTrue(
        TEXT("Read absorbed Core"),
        Store.TryReadDomainCore(
            CoreBId,
            bCoreFound,
            AbsorbedAfter,
            Error));
    TestTrue(
        TEXT("Absorbed Core still exists historically"),
        bCoreFound);
    TestEqual(
        TEXT("Absorbed Core lifecycle is Absorbed, not Broken"),
        AbsorbedAfter.Lifecycle,
        EOGDomainCoreLifecycle::Absorbed);
    TestTrue(
        TEXT("Absorbed Core retains positive durability history"),
        AbsorbedAfter.CurrentDurability.GetSign() >
            0);
    TestFalse(
        TEXT("Absorbed Core has no active controller"),
        AbsorbedAfter.ControllerRulerId.IsValid());

    TArray<FOGDomainCoreConceptRecord> Concepts;
    TestTrue(
        TEXT("Read result Core Concepts"),
        Store.ListDomainCoreConcepts(
            CoreAId,
            Concepts,
            Error));
    TestEqual(
        TEXT("Result preserves both source Concepts plus synthesis"),
        Concepts.Num(),
        3);

    bool bHasTime = false;
    bool bHasIce = false;
    bool bHasSynthesis = false;
    for (const FOGDomainCoreConceptRecord& Concept :
         Concepts)
    {
        bHasTime |=
            Concept.ConceptId ==
                FOGContentId(
                    TEXT("test:concept.time"));
        bHasIce |=
            Concept.ConceptId ==
                FOGContentId(
                    TEXT("test:concept.ice"));

        if (Concept.ConceptId ==
            FOGContentId(
                TEXT("test:concept.time_frozen")))
        {
            bHasSynthesis = true;
            TestTrue(
                TEXT("Synthesized Concept records its rule"),
                Concept.SynthesisRuleId ==
                    Request.SynthesisRuleId);
        }
    }
    TestTrue(
        TEXT("Time Concept is preserved"),
        bHasTime);
    TestTrue(
        TEXT("Ice Concept is preserved"),
        bHasIce);
    TestTrue(
        TEXT("Bounded synthesized Concept is persisted"),
        bHasSynthesis);

    TArray<FOGDomainCoreLineageRecord> Lineage;
    TestTrue(
        TEXT("Read result Core lineage"),
        Store.ListDomainCoreLineage(
            CoreAId,
            Lineage,
            Error));
    TestEqual(
        TEXT("Fusion stores both direct lineage roles"),
        Lineage.Num(),
        2);

    bool bHasAbsorberLineage = false;
    bool bHasAbsorbedLineage = false;
    for (const FOGDomainCoreLineageRecord& Edge :
         Lineage)
    {
        bHasAbsorberLineage |=
            Edge.SourceCoreId ==
                CoreAId &&
            Edge.LineageRole ==
                FName(TEXT("absorber"));
        bHasAbsorbedLineage |=
            Edge.SourceCoreId ==
                CoreBId &&
            Edge.LineageRole ==
                FName(TEXT("absorbed"));
    }
    TestTrue(
        TEXT("Absorber lineage is explicit"),
        bHasAbsorberLineage);
    TestTrue(
        TEXT("Absorbed lineage is explicit"),
        bHasAbsorbedLineage);

    bool bStateFound = false;
    FOGTerritoryDomainStateRecord ResultDomain;
    TestTrue(
        TEXT("Read absorber Domain state"),
        Store.TryReadTerritoryDomainState(
            TerritoryA,
            bStateFound,
            ResultDomain,
            Error));
    TestTrue(
        TEXT("Absorber Domain remains functional"),
        bStateFound &&
        ResultDomain.ActiveCoreId ==
            CoreAId &&
        ResultDomain.DomainState ==
            FName(TEXT("functional")));

    FOGTerritoryDomainStateRecord LostDomain;
    bStateFound = false;
    TestTrue(
        TEXT("Read absorbed Territory Domain state"),
        Store.TryReadTerritoryDomainState(
            TerritoryB,
            bStateFound,
            LostDomain,
            Error));
    TestTrue(
        TEXT("Absorbed heart loss starts Domain ruin"),
        bStateFound &&
        !LostDomain.ActiveCoreId.IsValid() &&
        LostDomain.DomainState ==
            FName(TEXT("heart_lost_ruining")));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDomainHeartProtectionAndReconstitutionTest,
    "OfflineGame.DomainCore.Heart.ProtectedCoreSurvivesPhysicalDamageAndExceptionalReconstitution",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGDomainHeartProtectionAndReconstitutionTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeDomainCoreTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("heart.db"));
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

    const FOGEntityId RulerId =
        FOGEntityId::NewId();
    const FOGEntityId LocationId =
        FOGEntityId::NewId();
    const FOGEntityId TerritoryId =
        FOGEntityId::NewId();
    const FOGEntityId CoreId =
        FOGEntityId::NewId();

    TestTrue(
        TEXT("Persist Ruler"),
        PersistCoreTestRuler(
            Store,
            RulerId,
            Error));
    TestTrue(
        TEXT("Persist Territory"),
        PersistCoreTestTerritory(
            Store,
            RulerId,
            LocationId,
            TerritoryId,
            Error));

    FOGDomainCoreRecord Core =
        MakeAwakenedCore(
            CoreId,
            TerritoryId,
            RulerId,
            FOGContentId(
                TEXT("test:concept.memory")),
            1,
            100);
    TestTrue(
        TEXT("Persist awakened Core"),
        Store.UpsertDomainCore(
            Core,
            10,
            Error));

    FOGDomainCoreService CoreService(
        Store);
    TestTrue(
        TEXT("Activate Core as Domain heart"),
        CoreService.ActivateAwakenedCoreAsHeart(
            CoreId,
            10,
            Error));

    // Physical devastation is a separate axis. This intentionally changes only
    // the physical Territory projection while leaving the protected Core intact.
    FOGTerritoryRecord Devastated;
    bool bTerritoryFound = false;
    TestTrue(
        TEXT("Read Territory"),
        Store.TryReadTerritory(
            TerritoryId,
            bTerritoryFound,
            Devastated,
            Error));
    Devastated.Population = 0;
    Devastated.ControlState =
        FName(TEXT("devastated"));
    TestTrue(
        TEXT("Persist physical devastation"),
        Store.UpsertTerritory(
            Devastated,
            0,
            Error));

    FOGTerritoryDomainStateRecord HeartState;
    TestTrue(
        TEXT("Refresh metaphysical Domain after physical devastation"),
        CoreService.RefreshDomainHeartConsequences(
            TerritoryId,
            20,
            true,
            HeartState,
            Error));
    TestEqual(
        TEXT("Protected intact Core keeps Domain functional"),
        HeartState.DomainState,
        FName(TEXT("functional")));
    TestTrue(
        TEXT("Protected Core remains active heart"),
        HeartState.ActiveCoreId ==
            CoreId);

    TestTrue(
        TEXT("Break active Core"),
        CoreService.ApplyCoreDurabilityDamage(
            CoreId,
            FOGLargeNumber::FromInt64(
                100),
            30,
            Error));

    TestTrue(
        TEXT("Resolve authored ruin threshold"),
        CoreService.RefreshDomainHeartConsequences(
            TerritoryId,
            40,
            true,
            HeartState,
            Error));
    TestEqual(
        TEXT("Lost heart can progress to ruined"),
        HeartState.DomainState,
        FName(TEXT("ruined")));

    FOGProjectService ProjectService(
        Store);
    FOGEntityId RecoveryProjectId;
    TestTrue(
        TEXT("Start separately-authored high-order recovery Project"),
        ProjectService.StartProject(
            RulerId,
            LocationId,
            FOGContentId(
                TEXT("test:project.domain_heart_reconstitution")),
            {},
            50,
            100,
            TEXT("{\"high_order\":true}"),
            RecoveryProjectId,
            Error));

    TestTrue(
        TEXT("Begin exceptional heart reconstitution"),
        CoreService.BeginHeartReconstitution(
            TerritoryId,
            RecoveryProjectId,
            50,
            Error));

    FOGProjectRecord Completed;
    TestTrue(
        TEXT("Complete high-order recovery Project"),
        ProjectService.RefreshProject(
            RecoveryProjectId,
            100,
            Completed,
            Error));
    TestEqual(
        TEXT("Recovery Project is complete"),
        Completed.Status,
        EOGProjectStatus::Completed);

    // The exceptional recovery content restores the same historical Broken
    // Core in this fixture. Ordinary repair never performs this mutation.
    Core.Lifecycle =
        EOGDomainCoreLifecycle::Awakened;
    Core.ControllerRulerId =
        RulerId;
    Core.CurrentDurability =
        FOGLargeNumber::FromInt64(
            100);
    TestTrue(
        TEXT("Persist high-order restored Core"),
        Store.UpsertDomainCore(
            Core,
            100,
            Error));

    TestFalse(TEXT("Ordinary activation cannot supersede the exceptional recovery Project"),
        CoreService.ActivateAwakenedCoreAsHeart(CoreId, 100, Error));
    const auto SuccessorRuler = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Capture cannot shortcut heart reconstruction"),
        PersistCoreTestRuler(Store, SuccessorRuler, Error) &&
        CoreService.CaptureIntactCore(CoreId, SuccessorRuler, 100, Error))) return false;
    bool bPreservedProject = false;
    FOGTerritoryDomainStateRecord Pending;
    TestTrue(TEXT("Captured Core still waits for the same exceptional Project"),
        Store.TryReadTerritoryDomainState(TerritoryId, bPreservedProject, Pending, Error) &&
        bPreservedProject && !Pending.ActiveCoreId.IsValid() &&
        Pending.DomainState == FName(TEXT("reconstituting")) &&
        Pending.ReconstitutionProjectId == RecoveryProjectId);

    TestTrue(
        TEXT("Complete heart reconstitution"),
        CoreService.CompleteHeartReconstitution(
            TerritoryId,
            CoreId,
            100,
            Error));

    bool bStateFound = false;
    FOGTerritoryDomainStateRecord Restored;
    TestTrue(
        TEXT("Read reconstituted Domain heart"),
        Store.TryReadTerritoryDomainState(
            TerritoryId,
            bStateFound,
            Restored,
            Error));
    TestTrue(
        TEXT("Reconstituted Domain is functional"),
        bStateFound &&
        Restored.ActiveCoreId ==
            CoreId &&
        Restored.DomainState ==
            FName(TEXT("functional")));
    TestFalse(
        TEXT("Reconstitution clears lost-heart tick"),
        Restored.bHasHeartLostWorldTick);
    TestFalse(
        TEXT("Reconstitution clears Project link"),
        Restored.ReconstitutionProjectId.IsValid());

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDomainCoreWideFusionOrdinalTest,
    "OfflineGame.DomainCore.Fusion.WideChronologyAndExhaustionRollback",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGDomainCoreWideFusionOrdinalTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeDomainCoreTestDirectory();
    const FString Path = FPaths::Combine(Directory, TEXT("wide-fusion.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    const FOGEntityId Ruler = FOGEntityId::NewId();
    const FOGEntityId Absorber = FOGEntityId::NewId();
    const FOGEntityId Source = FOGEntityId::NewId();
    const FOGEntityId HistoricalSource = FOGEntityId::NewId();
    const int64 Wide = static_cast<int64>(MAX_int32) + 37;
    auto Finish = [&](bool bOk)
    {
        Store.Close();
        IFileManager::Get().DeleteDirectory(*Directory, false, true);
        return bOk;
    };
    if (!TestTrue(TEXT("Open fixture and persist Ruler"),
        Store.Open(Path, Error) && PersistCoreTestRuler(Store, Ruler, Error)))
        return Finish(false);
    auto SeedCore = [&](const FOGEntityId& Id, const TCHAR* Concept, bool bHistorical)
    {
        const FOGEntityId Territory = FOGEntityId::NewId();
        if (!PersistCoreTestTerritory(Store, Ruler, FOGEntityId::NewId(), Territory, Error))
            return false;
        FOGDomainCoreRecord Core = MakeAwakenedCore(Id, Territory, Ruler,
            FOGContentId(Concept), 1, 1000);
        if (bHistorical)
        {
            Core.Lifecycle = EOGDomainCoreLifecycle::Absorbed;
            Core.ControllerRulerId = FOGEntityId();
        }
        return Store.UpsertDomainCore(Core, 10, Error);
    };
    if (!TestTrue(TEXT("Seed distinct current and historical Cores"),
        SeedCore(Absorber, TEXT("test:concept.a"), false) &&
        SeedCore(Source, TEXT("test:concept.b"), false) &&
        SeedCore(HistoricalSource, TEXT("test:concept.historical"), true)))
        return Finish(false);

    FOGDomainCoreFusionRecord Prior;
    Prior.FusionId = FOGEntityId::NewId();
    Prior.ResultCoreId = Absorber;
    Prior.AbsorberCoreId = Absorber;
    Prior.AbsorbedCoreId = HistoricalSource;
    Prior.FusionWorldTick = 11;
    Prior.SequenceOrdinal = MAX_int64;
    Prior.SynthesisRuleId = FOGContentId(TEXT("test:core_synthesis.historical"));
    if (!TestTrue(TEXT("Persist exact exhausted history"), Store.UpsertDomainCoreFusion(Prior, 11, Error)))
        return Finish(false);
    FOGDomainCoreService Service(Store);
    FOGDomainCoreFusionRequest Request;
    Request.AbsorberCoreId = Absorber;
    Request.AbsorbedCoreId = Source;
    Request.SynthesisRuleId = FOGContentId(TEXT("test:core_synthesis.next"));
    TArray<FOGDomainCoreConceptRecord> InitialConcepts;
    if (!TestTrue(TEXT("Read original absorber Concepts"),
        Store.ListDomainCoreConcepts(Absorber, InitialConcepts, Error) &&
        InitialConcepts.Num() == 1 &&
        InitialConcepts[0].ConceptId == FOGContentId(TEXT("test:concept.a"))))
        return Finish(false);
    FOGDomainCoreFusionRecord Result;
    TestFalse(TEXT("Exhausted chronology cannot mutate or wrap"), Service.FuseCores(Request, 20, Result, Error));
    TArray<FOGDomainCoreFusionRecord> History;
    TestTrue(TEXT("Failed fusion preserves exact history"),
        Store.ListDomainCoreFusionsForResult(Absorber, History, Error) &&
        History.Num() == 1 && History[0].SequenceOrdinal == MAX_int64);
    bool bFound = false;
    FOGDomainCoreRecord StillActive;
    TestTrue(TEXT("Failed fusion preserves source Core"),
        Store.TryReadDomainCore(Source, bFound, StillActive, Error) && bFound &&
        StillActive.Lifecycle == EOGDomainCoreLifecycle::Awakened);
    TArray<FOGDomainCoreConceptRecord> Concepts;
    TestTrue(TEXT("Exhaustion preserves the existing Concept projection"),
        Store.ListDomainCoreConcepts(Absorber, Concepts, Error) &&
        Concepts.Num() == InitialConcepts.Num() &&
        Concepts[0].ConceptId == InitialConcepts[0].ConceptId &&
        Concepts[0].Grade == InitialConcepts[0].Grade);

    // Replace the synthetic fixture history with a valid wide ordinal.
    Prior.SequenceOrdinal = Wide;
    if (!TestTrue(TEXT("Seed valid wide historical ordinal"), Store.UpsertDomainCoreFusion(Prior, 11, Error)))
        return Finish(false);
    if (!TestTrue(TEXT("Fuse beyond the old int32 boundary"), Service.FuseCores(Request, 20, Result, Error)))
        return Finish(false);
    TestEqual(TEXT("Next fusion ordinal is exact"), Result.SequenceOrdinal, Wide + 1);
    Store.Close();
    if (!TestTrue(TEXT("Reopen exact wide history"), Store.Open(Path, Error)))
        return Finish(false);
    TestTrue(TEXT("Both wide ordinals survive restart and sort canonically"),
        Store.ListDomainCoreFusionsForResult(Absorber, History, Error) &&
        History.Num() == 2 && History[0].SequenceOrdinal == Wide && History[1].SequenceOrdinal == Wide + 1);
    return Finish(true);
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDomainCoreExactDurabilityTest,
    "OfflineGame.DomainCore.Durability.ExactAccumulationAndRestart",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGDomainCoreExactDurabilityTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeDomainCoreTestDirectory();
    const FString Path = FPaths::Combine(Directory, TEXT("exact-core.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    auto Finish = [&](bool bOk)
    {
        Store.Close();
        IFileManager::Get().DeleteDirectory(*Directory, false, true);
        return bOk;
    };
    const FOGEntityId Ruler = FOGEntityId::NewId();
    const FOGEntityId Territory = FOGEntityId::NewId();
    const FOGEntityId CoreId = FOGEntityId::NewId();
    FOGDomainCoreRecord Core = MakeAwakenedCore(CoreId, Territory, Ruler,
        FOGContentId(TEXT("test:concept.durability")), 1, 1000);
    const FOGLargeNumber Initial(1, 15);
    const FOGLargeNumber Unit = FOGLargeNumber::FromInt64(1);
    Core.CurrentDurability = Initial;
    Core.MaxDurability = Initial;
    FOGDomainCoreService Service(Store);
    if (!TestTrue(TEXT("Create canonical Core and activate its heart"),
        Store.Open(Path, Error) && PersistCoreTestRuler(Store, Ruler, Error) &&
        PersistCoreTestTerritory(Store, Ruler, FOGEntityId::NewId(), Territory, Error) &&
        Store.UpsertDomainCore(Core, 10, Error) && Service.ActivateAwakenedCoreAsHeart(CoreId, 10, Error)))
        return Finish(false);
    Store.Close();

    // Reconstruct the preceding physical schema in this disposable fixture.
    // The test then exercises the real migration, not an imitation of it.
    sqlite3* Raw = nullptr;
    FTCHARToUTF8 PathUtf8(*Path);
    bool bLegacy = false;
    if (sqlite3_open_v2(PathUtf8.Get(), &Raw, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK)
    {
        bLegacy = sqlite3_exec(Raw,
            "BEGIN; ALTER TABLE domain_cores DROP COLUMN durability_exact; "
            "ALTER TABLE domain_cores DROP COLUMN max_durability_exact; "
            "DELETE FROM schema_migrations WHERE version>=15; COMMIT;",
            nullptr, nullptr, nullptr) == SQLITE_OK;
    }
    if (Raw) sqlite3_close(Raw);
    if (!TestTrue(TEXT("Reconstruct schema 14 fixture"), bLegacy) ||
        !TestTrue(TEXT("Run real schema 15 migration"), Store.Open(Path, Error)))
        return Finish(false);
    bool bFound = false;
    FOGDomainCoreRecord Loaded;
    if (!TestTrue(TEXT("Migration preserves the historical numeric meaning"),
        Store.TryReadDomainCore(CoreId, bFound, Loaded, Error) && bFound &&
        Loaded.CurrentDurability == Initial && Loaded.MaxDurability == Initial))
        return Finish(false);

    FOGLargeNumber Expected;
    if (!TestTrue(TEXT("Calculate exact one-unit residual"),
        FOGLargeNumber::TrySubtract(Initial, Unit, Expected)))
        return Finish(false);
    if (!TestTrue(TEXT("Sub-projection damage is committed"),
        Service.ApplyCoreDurabilityDamage(CoreId, Unit, 11, Error) &&
        Store.TryReadDomainCore(CoreId, bFound, Loaded, Error) && bFound &&
        Loaded.CurrentDurability == Expected &&
        Loaded.CurrentDurability.RoundedProjection() == Initial &&
        Loaded.MaxDurability == Initial))
        return Finish(false);
    FOGTerritoryDomainStateRecord Heart;
    TestTrue(TEXT("Exact damage below display resolution damages the heart"),
        Store.TryReadTerritoryDomainState(Territory, bFound, Heart, Error) && bFound &&
        Heart.DomainState == FName(TEXT("damaged")));
    Store.Close();

    if (!TestTrue(TEXT("Exact damage survives reopen"), Store.Open(Path, Error) &&
        Store.TryReadDomainCore(CoreId, bFound, Loaded, Error) && bFound &&
        Loaded.CurrentDurability == Expected))
        return Finish(false);
    FOGLargeNumber Second;
    if (!TestTrue(TEXT("Calculate second exact residual"),
        FOGLargeNumber::TrySubtract(Expected, Unit, Second)))
        return Finish(false);
    if (!TestTrue(TEXT("Repeated damage accumulates exactly"),
        Service.ApplyCoreDurabilityDamage(CoreId, Unit, 12, Error) &&
        Store.TryReadDomainCore(CoreId, bFound, Loaded, Error) && bFound &&
        Loaded.CurrentDurability == Second))
        return Finish(false);
    TestTrue(TEXT("Exact lethal damage clears the Core without underflow"),
        Service.ApplyCoreDurabilityDamage(CoreId, Second, 13, Error) &&
        Store.TryReadDomainCore(CoreId, bFound, Loaded, Error) && bFound &&
        Loaded.CurrentDurability.IsZero() && Loaded.Lifecycle == EOGDomainCoreLifecycle::Broken &&
        !Loaded.ControllerRulerId.IsValid());
    FString Report;
    TestTrue(TEXT("Migrated and changed state passes application validation"),
        Store.RunApplicationValidation(Report, Error));
    return Finish(true);
}

#endif
