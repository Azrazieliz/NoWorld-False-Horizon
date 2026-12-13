#include "Persistence/OGSQLiteWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "World/OGDomainCoreService.h"
#include "World/OGProjectService.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGProjectPhasePlan.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

namespace
{
FString MakeTerritoryTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(
            EGuidFormats::Digits));
}

bool PrepareRulerAndLocation(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& RulerId,
    const FOGEntityId& LocationId,
    FString& Error)
{
    if (!Store.UpsertEntity(
            RulerId,
            TEXT("ruler"),
            0,
            TEXT("{}"),
            Error))
    {
        return false;
    }

    FOGLocationRecord Location;
    Location.LocationId = LocationId;
    Location.Kind = TEXT("region");

    return Store.UpsertLocation(
        Location,
        0,
        Error);
}
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGTerritoryWriterNestedAtomicityTest,
    "OfflineGame.WorldState.Territory.RejectedMainWriteRollsBackOnlyItsOwnFrame",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGTerritoryWriterNestedAtomicityTest::RunTest(const FString&)
{
    const FString Directory = MakeTerritoryTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open canonical store"), Store.Open(FPaths::Combine(Directory, TEXT("territories.db")), Error)))
        return false;
    const auto Ruler = FOGEntityId::NewId(), MainLocation = FOGEntityId::NewId(), OtherLocation = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Prepare Ruler and root locations"),
        PrepareRulerAndLocation(Store, Ruler, MainLocation, Error) &&
        PrepareRulerAndLocation(Store, Ruler, OtherLocation, Error))) return false;

    FOGTerritoryRecord Main;
    Main.TerritoryId = FOGEntityId::NewId();
    Main.RulerId = Ruler;
    Main.RootLocationId = MainLocation;
    Main.bMainTerritory = true;
    Main.ControlState = TEXT("controlled");
    auto Holding = Main;
    Holding.TerritoryId = FOGEntityId::NewId();
    Holding.RootLocationId = OtherLocation;
    Holding.bMainTerritory = false;
    if (!TestTrue(TEXT("Persist Main Territory and ordinary holding"),
        Store.UpsertTerritory(Main, 1, Error) && Store.UpsertTerritory(Holding, 1, Error))) return false;

    bool bFound = false;
    FName Kind;
    FString State;
    int64 RevisionBefore = 0;
    if (!TestTrue(TEXT("Read original holding revision"),
        Store.TryReadEntity(Holding.TerritoryId, bFound, Kind, State, RevisionBefore, Error) && bFound)) return false;
    const auto RejectedId = FOGEntityId::NewId(), UnrelatedId = FOGEntityId::NewId();
    auto Rejected = Holding;
    Rejected.TerritoryId = RejectedId;
    Rejected.bMainTerritory = true;
    Holding.bMainTerritory = true;
    if (!TestTrue(TEXT("Stage unrelated parent change"),
        Store.BeginTransaction(Error) && Store.UpsertEntity(UnrelatedId, TEXT("ruler"), 2, TEXT("{}"), Error))) return false;
    TestFalse(TEXT("Reject a second Main Territory"), Store.UpsertTerritory(Rejected, 2, Error));
    TestFalse(TEXT("Reject promotion to a second Main Territory"), Store.UpsertTerritory(Holding, 2, Error));
    if (!TestTrue(TEXT("Parent change still commits"), Store.CommitTransaction(Error))) return false;

    int64 RevisionAfter = 0;
    TestTrue(TEXT("No rejected Territory entity leaked"),
        Store.TryReadEntity(RejectedId, bFound, Kind, State, RevisionAfter, Error) && !bFound);
    TestTrue(TEXT("Holding revision did not change"),
        Store.TryReadEntity(Holding.TerritoryId, bFound, Kind, State, RevisionAfter, Error) &&
        bFound && RevisionAfter == RevisionBefore);
    FOGTerritoryRecord Persisted;
    TestTrue(TEXT("Rejected promotion leaves a normal holding"),
        Store.TryReadTerritory(Holding.TerritoryId, bFound, Persisted, Error) && bFound && !Persisted.bMainTerritory);
    TestTrue(TEXT("Parent entity survives both rejections"),
        Store.TryReadEntity(UnrelatedId, bFound, Kind, State, RevisionAfter, Error) && bFound);

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDomainHeartTerritoryAuthorityTest,
    "OfflineGame.WorldState.DomainCore.ActiveHeartKeepsItsOwnTerritory",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGDomainHeartTerritoryAuthorityTest::RunTest(const FString&)
{
    const FString Directory = MakeTerritoryTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open canonical store"), Store.Open(FPaths::Combine(Directory, TEXT("hearts.db")), Error)))
        return false;
    const auto Ruler = FOGEntityId::NewId(), FirstLocation = FOGEntityId::NewId(), NextLocation = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Prepare Territory roots"),
        PrepareRulerAndLocation(Store, Ruler, FirstLocation, Error) &&
        PrepareRulerAndLocation(Store, Ruler, NextLocation, Error))) return false;
    FOGTerritoryRecord First;
    First.TerritoryId = FOGEntityId::NewId();
    First.RulerId = Ruler;
    First.RootLocationId = FirstLocation;
    First.ControlState = TEXT("controlled");
    auto Next = First;
    Next.TerritoryId = FOGEntityId::NewId();
    Next.RootLocationId = NextLocation;
    if (!TestTrue(TEXT("Persist both Territories"),
        Store.UpsertTerritory(First, 1, Error) && Store.UpsertTerritory(Next, 1, Error))) return false;
    FOGDomainCoreRecord Core;
    Core.CoreId = FOGEntityId::NewId();
    Core.TerritoryId = First.TerritoryId;
    Core.ControllerRulerId = Ruler;
    Core.Lifecycle = EOGDomainCoreLifecycle::Awakened;
    Core.CurrentDurability = Core.MaxDurability = FOGLargeNumber::FromInt64(50);
    if (!TestTrue(TEXT("Activate the Core in its own Territory"),
        Store.UpsertDomainCore(Core, 2, Error) &&
        FOGDomainCoreService(Store).ActivateAwakenedCoreAsHeart(Core.CoreId, 2, Error))) return false;

    FOGTerritoryDomainStateRecord Foreign;
    Foreign.TerritoryId = Next.TerritoryId;
    Foreign.ActiveCoreId = Core.CoreId;
    Foreign.DomainState = TEXT("functional");
    TestFalse(TEXT("Reject a cross-Territory heart link"), Store.UpsertTerritoryDomainState(Foreign, Error));
    Core.TerritoryId = Next.TerritoryId;
    TestFalse(TEXT("Reject relocating a Core while linked as an active heart"), Store.UpsertDomainCore(Core, 3, Error));

    bool bFound = false;
    FOGTerritoryDomainStateRecord Persisted;
    TestTrue(TEXT("Original Territory still owns its active heart"),
        Store.TryReadTerritoryDomainState(First.TerritoryId, bFound, Persisted, Error) &&
        bFound && Persisted.ActiveCoreId == Core.CoreId);
    FOGDomainCoreRecord SavedCore;
    TestTrue(TEXT("Core remains bound to its Territory"),
        Store.TryReadDomainCore(Core.CoreId, bFound, SavedCore, Error) && bFound && SavedCore.TerritoryId == First.TerritoryId);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGDomainCoreCaptureBreakTest,
    "OfflineGame.WorldState.DomainCore.CaptureRequiresIntactCore",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGDomainCoreCaptureBreakTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeTerritoryTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("core.db"));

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

    TestEqual(
        TEXT("Schema version is current"),
        Store.GetSchemaVersion(Error),
        FOGSQLiteWorldStore::LatestSchemaVersion());

    const FOGEntityId OriginalRuler =
        FOGEntityId::NewId();
    const FOGEntityId CapturingRuler =
        FOGEntityId::NewId();
    const FOGEntityId LocationId =
        FOGEntityId::NewId();
    const FOGEntityId TerritoryId =
        FOGEntityId::NewId();
    const FOGEntityId CoreId =
        FOGEntityId::NewId();

    TestTrue(
        TEXT("Prepare original ruler and location"),
        PrepareRulerAndLocation(
            Store,
            OriginalRuler,
            LocationId,
            Error));

    TestTrue(
        TEXT("Persist capturing ruler"),
        Store.UpsertEntity(
            CapturingRuler,
            TEXT("ruler"),
            0,
            TEXT("{}"),
            Error));

    FOGTerritoryRecord Territory;
    Territory.TerritoryId =
        TerritoryId;
    Territory.RulerId =
        OriginalRuler;
    Territory.RootLocationId =
        LocationId;
    Territory.bMainTerritory =
        true;
    Territory.Population =
        125000;
    Territory.ControlState =
        TEXT("controlled");

    TestTrue(
        TEXT("Persist territory"),
        Store.UpsertTerritory(
            Territory,
            10,
            Error));

    bool bLocationFound = false;
    FOGLocationRecord StoredLocation;

    TestTrue(
        TEXT("Read root location"),
        Store.TryReadLocation(
            LocationId,
            bLocationFound,
            StoredLocation,
            Error));

    TestTrue(
        TEXT("Root location exists"),
        bLocationFound);

    TestTrue(
        TEXT("Territory ownership is reflected in physical location state"),
        StoredLocation.TerritoryId ==
            TerritoryId);

    FOGDomainCoreRecord Core;
    Core.CoreId = CoreId;
    Core.TerritoryId = TerritoryId;
    Core.ControllerRulerId =
        OriginalRuler;
    Core.Lifecycle =
        EOGDomainCoreLifecycle::Awakened;
    Core.CurrentDurability =
        FOGLargeNumber::FromInt64(100);
    Core.MaxDurability =
        FOGLargeNumber::FromInt64(100);

    FOGDomainCoreAspect TimeAspect;
    TimeAspect.AspectId =
        FOGContentId(TEXT("test:aspect.time"));
    TimeAspect.Grade = 1;
    Core.Aspects.Add(TimeAspect);

    TestTrue(
        TEXT("Persist awakened Domain Core"),
        Store.UpsertDomainCore(
            Core,
            20,
            Error));

    FOGDomainCoreService Service(
        Store);

    TestTrue(
        TEXT("Awakened Core becomes Territory heart"),
        Service.ActivateAwakenedCoreAsHeart(
            CoreId,
            20,
            Error));

    TestTrue(
        TEXT("Intact Core can be captured"),
        Service.CaptureIntactCore(
            CoreId,
            CapturingRuler,
            30,
            Error));

    bool bCoreFound = false;
    FOGDomainCoreRecord Captured;

    TestTrue(
        TEXT("Read captured Core"),
        Store.TryReadDomainCore(
            CoreId,
            bCoreFound,
            Captured,
            Error));

    TestTrue(
        TEXT("Core exists"),
        bCoreFound);

    TestTrue(
        TEXT("Controller changed"),
        Captured.ControllerRulerId ==
            CapturingRuler);

    TestEqual(
        TEXT("Aspect persists"),
        Captured.Aspects.Num(),
        1);

    TestTrue(
        TEXT("Destroy Core by reducing durability to zero"),
        Service.ApplyCoreDurabilityDamage(
            CoreId,
            FOGLargeNumber::FromInt64(100),
            40,
            Error));

    FOGDomainCoreRecord Broken;
    bCoreFound = false;

    TestTrue(
        TEXT("Read broken Core"),
        Store.TryReadDomainCore(
            CoreId,
            bCoreFound,
            Broken,
            Error));

    TestTrue(
        TEXT("Broken Core exists"),
        bCoreFound);

    TestEqual(
        TEXT("Zero durability means broken"),
        Broken.Lifecycle,
        EOGDomainCoreLifecycle::Broken);

    TestTrue(
        TEXT("Broken Core durability is zero"),
        Broken.CurrentDurability.IsZero());

    TestFalse(
        TEXT("Broken Core has no active controller"),
        Broken.ControllerRulerId.IsValid());

    FOGTerritoryDomainStateRecord LostHeart;
    bool bDomainStateFound = false;
    TestTrue(
        TEXT("Read Domain-heart state after Core loss"),
        Store.TryReadTerritoryDomainState(
            TerritoryId,
            bDomainStateFound,
            LostHeart,
            Error));
    TestTrue(
        TEXT("Domain-heart state exists"),
        bDomainStateFound);
    TestEqual(
        TEXT("Broken active Core triggers Domain-heart ruin"),
        LostHeart.DomainState,
        FName(TEXT("heart_lost_ruining")));
    TestFalse(
        TEXT("Lost Domain heart has no active Core"),
        LostHeart.ActiveCoreId.IsValid());

    TestFalse(
        TEXT("Broken Core cannot be captured"),
        Service.CaptureIntactCore(
            CoreId,
            OriginalRuler,
            50,
            Error));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGResourceProjectLazyProgressTest,
    "OfflineGame.WorldState.Project.AggregateResourcesAndLazyProgress",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGResourceProjectLazyProgressTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeTerritoryTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("project.db"));

    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    const FOGEntityId RulerId =
        FOGEntityId::NewId();
    const FOGEntityId LocationId =
        FOGEntityId::NewId();
    const FOGContentId StoneId(
        TEXT("test:resource.stone"));

    FOGEntityId ProjectId;

    {
        FOGSQLiteWorldStore Store;
        FString Error;

        TestTrue(
            TEXT("Open database"),
            Store.Open(
                DatabasePath,
                Error));

        TestTrue(
            TEXT("Prepare ruler/location"),
            PrepareRulerAndLocation(
                Store,
                RulerId,
                LocationId,
                Error));

        TestTrue(
            TEXT("Set aggregate resource balance"),
            Store.SetResourceBalance(
                RulerId,
                StoneId,
                100,
                Error));

        FOGProjectService Service(
            Store);

        FOGProjectResourceCost Cost;
        Cost.ResourceId =
            StoneId;
        Cost.Amount =
            40;

        TestTrue(
            TEXT("Start construction-style project"),
            Service.StartProject(
                RulerId,
                LocationId,
                FOGContentId(
                    TEXT("test:project.build_gate")),
                {Cost},
                10,
                110,
                TEXT("{}"),
                ProjectId,
                Error));

        bool bKnown = false;
        int64 Balance = -1;

        TestTrue(
            TEXT("Read resource balance after project start"),
            Store.TryReadResourceBalance(
                RulerId,
                StoneId,
                bKnown,
                Balance,
                Error));

        TestTrue(
            TEXT("Resource exists"),
            bKnown);

        TestEqual(
            TEXT("Project cost is deducted transactionally"),
            Balance,
            static_cast<int64>(60));

        FOGProjectRecord Halfway;

        TestTrue(
            TEXT("Refresh project only when queried"),
            Service.RefreshProject(
                ProjectId,
                60,
                Halfway,
                Error));

        TestEqual(
            TEXT("Half elapsed time gives half progress"),
            Halfway.ProgressBps,
            5000);

        TestEqual(
            TEXT("Project remains active halfway"),
            Halfway.Status,
            EOGProjectStatus::Active);
    }

    {
        FOGSQLiteWorldStore Store;
        FString Error;

        TestTrue(
            TEXT("Reopen database"),
            Store.Open(
                DatabasePath,
                Error));

        FOGProjectService Service(
            Store);
        FOGProjectRecord Completed;

        TestTrue(
            TEXT("Refresh after due tick"),
            Service.RefreshProject(
                ProjectId,
                110,
                Completed,
                Error));

        TestEqual(
            TEXT("Due project completes"),
            Completed.Status,
            EOGProjectStatus::Completed);

        TestEqual(
            TEXT("Completed project reaches 100%"),
            Completed.ProgressBps,
            10000);
    }

    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGProjectTrainingCausalityTest,
    "OfflineGame.WorldState.Project.TrainingSkillProvenanceAndReplay",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGProjectTrainingCausalityTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeTerritoryTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    const FString Path = FPaths::Combine(Directory, TEXT("training.db"));
    const FOGEntityId Ruler = FOGEntityId::NewId(), Location = FOGEntityId::NewId();
    const FOGEntityId Learner = FOGEntityId::NewId(), Other = FOGEntityId::NewId();
    const FOGContentId Role(TEXT("test:training.learner")), SkillId(TEXT("test:skill.practice")),
        Prerequisite(TEXT("test:skill.foundation"));
    FString Error;
    FOGEntityId FirstProject;
    FOGProjectPhaseRecord FirstPhase;
    {
        FOGSQLiteWorldStore Store;
        if (!TestTrue(TEXT("Open training store"), Store.Open(Path, Error)) ||
            !TestTrue(TEXT("Persist owner and location"), PrepareRulerAndLocation(Store, Ruler, Location, Error))) return false;
        FOGTerritoryRecord Territory;
        Territory.TerritoryId = FOGEntityId::NewId();
        Territory.RulerId = Ruler;
        Territory.RootLocationId = Location;
        Territory.bMainTerritory = true;
        FOGTerritoryClaimRecord Claim;
        Claim.ClaimId = FOGEntityId::NewId();
        Claim.TerritoryId = Territory.TerritoryId;
        Claim.RulerId = Ruler;
        Claim.ControlStrengthBps = 10000;
        Claim.bHasEffectiveControlStart = true;
        if (!TestTrue(TEXT("Persist training territory"), Store.UpsertTerritory(Territory, 0, Error)) ||
            !TestTrue(TEXT("Persist effective training claim"), Store.UpsertTerritoryClaim(Claim, 0, Error))) return false;
        const FOGContentId Supplies(TEXT("test:resource.training_supplies"));
        if (!TestTrue(TEXT("Supply training resources"), Store.SetResourceBalance(Ruler, Supplies, 100, Error))) return false;
        for (const auto& Copy : {Learner, Other})
        {
            FOGCharacterManifestationRecord Row;
            Row.ManifestationId = Copy;
            Row.OwningRulerId = Ruler;
            Row.IdentityId = FOGContentId(TEXT("test:character.training"));
            Row.ActiveVersionId = FOGContentId(TEXT("test:character.training.base"));
            Row.CurrentRarity = TEXT("R");
            Row.Level = 1;
            Row.AcquisitionWorldTick = 1;
            Row.AcquisitionOrdinal = Copy == Learner ? 0 : 1;
            Row.LifecycleState = TEXT("active");
            if (!TestTrue(TEXT("Persist independent learner"), Store.UpsertCharacterManifestation(Row, 1, Error))) return false;
        }
        FOGEntitySkillRecord Base;
        Base.OwnerEntityId = Learner; Base.SkillId = Prerequisite; Base.LearnedWorldTick = 2;
        FOGSkillProvenanceRecord BaseProof;
        BaseProof.OwnerEntityId = Learner; BaseProof.SkillId = Prerequisite;
        BaseProof.SourceKind = TEXT("authored_lesson"); BaseProof.SourceContentOrEntityId = TEXT("test:lesson.prerequisite");
        BaseProof.SourceWorldTick = 2;
        if (!TestTrue(TEXT("Persist already learned prerequisite"),
            FOGCharacterProgressionService(Store).LearnSkill(Base, {BaseProof}, Error))) return false;
        FOGProjectService Service(Store);
        auto Issue = [&](int64 Start, int64 Due, int64 Assigned, const FOGContentId& Outcome,
            FOGEntityId& Project, FOGProjectPhaseRecord& Phase)
        {
            if (!Service.StartProject(Ruler, Location, FOGContentId(TEXT("test:project.training")),
                {}, Start, Due, TEXT("{}"), Project, Error)) return false;
            FOGProjectPhasePlan Plan;
            Plan.RequiredAssignmentRoles.Add(Role);
            Plan.Training.LearnerRoleId = Role;
            Plan.Training.SkillId = Outcome;
            Plan.Training.RequiredLearnerSkills.Add(Prerequisite);
            Plan.Training.MinimumAssignmentWorldTicks = 20;
            FOGProjectResourceCost Cost;
            Cost.ResourceId = Supplies; Cost.Amount = 5;
            Plan.Consumes.Add(Cost);
            auto Root = MakeShared<FJsonObject>();
            Plan.WriteTo(*Root);
            Phase = FOGProjectPhaseRecord();
            Phase.ProjectId = Project;
            Phase.PhaseId = FOGContentId(TEXT("test:phase.practice"));
            Phase.StartWorldTick = Start;
            Phase.ResolveWorldTick = Due;
            if (!FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Phase.PayloadJson)) ||
                !Service.SetProjectPhase(Phase, Error)) return false;
            return Service.SetOwnedPhaseAssignment(Ruler, Project, Role, Learner, true, Assigned, Error);
        };
        if (!TestTrue(TEXT("Issue exact training phase"), Issue(10, 50, 20, SkillId, FirstProject, FirstPhase))) return false;
        if (!TestTrue(TEXT("Set retained fixture to a mismatched canonical entity kind"),
            Store.UpsertEntity(Learner, TEXT("character"), 1, TEXT("{}"), Error))) return false;
        TestFalse(TEXT("Retained learner row cannot reaffirm assignment without the actual body kind"),
            Service.SetOwnedPhaseAssignment(Ruler, FirstProject, Role, Learner, true, 35, Error));
        if (!TestTrue(TEXT("Restore actual canonical Manifestation kind"),
            Store.UpsertEntity(Learner, TEXT("character_manifestation"), 1, TEXT("{}"), Error))) return false;
        TestTrue(TEXT("Reaffirming the same assignment does not reset elapsed training"),
            Service.SetOwnedPhaseAssignment(Ruler, FirstProject, Role, Learner, true, 35, Error));
        TestFalse(TEXT("Reject a backdated assignment change"),
            Service.SetOwnedPhaseAssignment(Ruler, FirstProject, Role, Learner, false, 19, Error));
        TestFalse(TEXT("An unresolved due stage cannot lose its learner retroactively"),
            Service.SetOwnedPhaseAssignment(Ruler, FirstProject, Role, Learner, false, 50, Error));
        FOGProjectRecord Project;
        TArray<FOGEntitySkillRecord> Skills;
        if (!TestTrue(TEXT("Refresh before due"), Service.RefreshProject(FirstProject, 49, Project, Error)) ||
            !TestTrue(TEXT("Read learner skills"), Store.ListEntitySkills(Learner, Skills, Error))) return false;
        TestFalse(TEXT("No skill before completion"), Skills.ContainsByPredicate([&](const auto& S){return S.SkillId == SkillId;}));
        if (!TestTrue(TEXT("Resolve training"), Service.RefreshProject(FirstProject, 50, Project, Error)) ||
            !TestTrue(TEXT("Read learner skills"), Store.ListEntitySkills(Learner, Skills, Error))) return false;
        TestEqual(TEXT("Training completes"), Project.Status, EOGProjectStatus::Completed);
        const auto* Learned = Skills.FindByPredicate([&](const auto& S){return S.SkillId == SkillId;});
        if (!TestNotNull(TEXT("Exact skill learned"), Learned)) return false;
        TestEqual(TEXT("Canonical acquisition time"), Learned->LearnedWorldTick, static_cast<int64>(50));
        TArray<FOGSkillProvenanceRecord> Sources;
        if (!TestTrue(TEXT("Read causal source"), Store.ListSkillProvenance(Learner, SkillId, Sources, Error))) return false;
        TestEqual(TEXT("One training source"), Sources.Num(), 1);
        if (!Sources.IsEmpty())
        {
            TestEqual(TEXT("Training source kind"), Sources[0].SourceKind, FName(TEXT("training")));
            TestEqual(TEXT("Exact project and phase"), Sources[0].SourceContentOrEntityId,
                FirstProject.ToString() + TEXT("/") + FirstPhase.PhaseId.ToString());
        }
        if (!TestTrue(TEXT("Read unassigned copy"), Store.ListEntitySkills(Other, Skills, Error))) return false;
        TestEqual(TEXT("Other copy receives no skill"), Skills.Num(), 0);
        TestFalse(TEXT("Cannot reset completed training phase"), Service.SetProjectPhase(FirstPhase, Error));

        FOGEntitySkillRecord Sealed;
        Sealed.OwnerEntityId = Learner; Sealed.SkillId = SkillId; Sealed.LearnedWorldTick = 50;
        Sealed.CurrentState = TEXT("sealed"); Sealed.DevelopmentStateJson = TEXT("{\"retained\":true}");
        FOGSkillProvenanceRecord SealProof;
        SealProof.OwnerEntityId = Learner; SealProof.SkillId = SkillId;
        SealProof.SourceKind = TEXT("seal"); SealProof.SourceContentOrEntityId = TEXT("test:seal.retained");
        SealProof.SourceWorldTick = 51;
        if (!TestTrue(TEXT("Record explicit subsequent seal"),
            FOGCharacterProgressionService(Store).LearnSkill(Sealed, {SealProof}, Error))) return false;
        FOGEntityId Second; FOGProjectPhaseRecord Phase;
        if (!TestTrue(TEXT("Issue repeated training"), Issue(60, 100, 60, SkillId, Second, Phase)) ||
            !TestTrue(TEXT("Resolve repeated training"), Service.RefreshProject(Second, 100, Project, Error)) ||
            !TestTrue(TEXT("Read retained skill"), Store.ListEntitySkills(Learner, Skills, Error))) return false;
        const auto* Retained = Skills.FindByPredicate([&](const auto& S){return S.SkillId == SkillId;});
        if (!TestNotNull(TEXT("Retained original skill"), Retained)) return false;
        TestEqual(TEXT("No implicit restoration"), Retained->CurrentState, Sealed.CurrentState);
        TestEqual(TEXT("Original learning time retained"), Retained->LearnedWorldTick, Sealed.LearnedWorldTick);
        TestEqual(TEXT("Development state retained"), Retained->DevelopmentStateJson, Sealed.DevelopmentStateJson);
        if (!Store.ListSkillProvenance(Learner, SkillId, Sources, Error)) return false;
        TestTrue(TEXT("Repeat training adds its exact causal source without changing the existing technique"),
            Sources.Num() == 3 && Sources.ContainsByPredicate([&](const auto& Proof)
            {
                return Proof.SourceKind == TEXT("training") && Proof.SourceWorldTick == 100 &&
                    Proof.SourceContentOrEntityId == Second.ToString() + TEXT("/") + Phase.PhaseId.ToString();
            }));

        FOGEntityId Late;
        const FOGContentId LateSkill(TEXT("test:skill.late"));
        if (!TestTrue(TEXT("Issue training with insufficient time"), Issue(110, 150, 145, LateSkill, Late, Phase)) ||
            !TestTrue(TEXT("Resolve inadequate assignment"), Service.RefreshProject(Late, 150, Project, Error)) ||
            !TestTrue(TEXT("Read skills after failed stage"), Store.ListEntitySkills(Learner, Skills, Error))) return false;
        TestEqual(TEXT("Insufficient assignment fails stage"), Project.Status, EOGProjectStatus::Failed);
        TestFalse(TEXT("No skill from failed stage"), Skills.ContainsByPredicate([&](const auto& S){return S.SkillId == LateSkill;}));
        bool bKnown = false; int64 Balance = 0;
        if (!TestTrue(TEXT("Read canonical supplies"), Store.TryReadResourceBalance(Ruler, Supplies, bKnown, Balance, Error))) return false;
        TestTrue(TEXT("Supplies exist"), bKnown);
        TestEqual(TEXT("Only successful stages consumed supplies"), Balance, static_cast<int64>(90));
    }
    {
        FOGSQLiteWorldStore Store;
        if (!TestTrue(TEXT("Reopen actual store"), Store.Open(Path, Error))) return false;
        FOGProjectRecord Project;
        FOGProjectService Service(Store);
        if (!TestTrue(TEXT("Replay already settled phase"), Service.RefreshProject(FirstProject, 150, Project, Error))) return false;
        TArray<FOGSkillProvenanceRecord> Sources;
        if (!TestTrue(TEXT("Read persisted training sources"), Store.ListSkillProvenance(Learner, SkillId, Sources, Error))) return false;
        TestEqual(TEXT("Exactly two separate completed training sources"), Sources.Num(), 2);
    }
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGProjectPhaseRoleDeadlineTest,
    "OfflineGame.WorldState.Project.DatedRoleMustExistBeforePhaseDeadline",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGProjectPhaseRoleDeadlineTest::RunTest(const FString&)
{
    const FString Directory = MakeTerritoryTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    const auto Ruler = FOGEntityId::NewId(), Location = FOGEntityId::NewId();
    if (!Store.Open(FPaths::Combine(Directory, TEXT("role-deadline.db")), Error) ||
        !PrepareRulerAndLocation(Store, Ruler, Location, Error)) return false;
    FOGCharacterManifestationRecord Specialist;
    Specialist.ManifestationId = FOGEntityId::NewId();
    Specialist.OwningRulerId = Ruler;
    Specialist.IdentityId = FOGContentId(TEXT("test:character.crafter"));
    Specialist.ActiveVersionId = FOGContentId(TEXT("test:character.crafter.base"));
    Specialist.CurrentRarity = TEXT("R");
    Specialist.AcquisitionWorldTick = 12;
    if (!Store.UpsertCharacterManifestation(Specialist, 12, Error)) return false;
    FOGProjectService Service(Store);
    const FOGContentId Role(TEXT("test:role.crafter"));

    auto Check = [&](const TCHAR* State, bool bShouldComplete)
    {
        FOGEntityId ProjectId;
        if (!Service.StartProject(Ruler, Location, FOGContentId(TEXT("test:project.role_deadline")),
            {}, 10, 30, TEXT("{}"), ProjectId, Error)) return false;
        FOGProjectPhasePlan Plan;
        Plan.RequiredAssignmentRoles.Add(Role);
        auto Root = MakeShared<FJsonObject>();
        Plan.WriteTo(*Root);
        FOGProjectPhaseRecord Phase;
        Phase.ProjectId = ProjectId;
        Phase.PhaseId = FOGContentId(TEXT("test:phase.work"));
        Phase.StartWorldTick = 10;
        Phase.ResolveWorldTick = 30;
        if (!FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Phase.PayloadJson)) ||
            !Service.SetProjectPhase(Phase, Error)) return false;
        FOGProjectAssignmentRecord Assignment;
        Assignment.ProjectId = ProjectId;
        Assignment.AssigneeEntityId = Specialist.ManifestationId;
        Assignment.RoleId = Role;
        Assignment.StateJson = State;
        FOGProjectRecord Project;
        if (!Service.AssignProjectRole(Assignment, Error) ||
            !Service.RefreshProject(ProjectId, 50, Project, Error)) return false;
        return TestEqual(TEXT("Only a fitting role can satisfy the exact due phase"), Project.Status,
            bShouldComplete ? EOGProjectStatus::Completed : EOGProjectStatus::Failed);
    };
    const bool bFuture = Check(TEXT(R"JSON({"assigned":true,"assignment_changed_world_tick_exact":"35"})JSON"), false);
    const bool bDeadline = Check(TEXT(R"JSON({"assigned":true,"assignment_changed_world_tick_exact":"30"})JSON"), false);
    const bool bBeforeAcquisition = Check(TEXT(R"JSON({"assigned":true,"assignment_changed_world_tick_exact":"11"})JSON"), false);
    const bool bValid = Check(TEXT(R"JSON({"assigned":true,"assignment_changed_world_tick_exact":"29"})JSON"), true);
    const bool bLegacy = Check(TEXT("{}"), true);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return bFuture && bDeadline && bBeforeAcquisition && bValid && bLegacy;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGProjectPredecessorDeadlineTest,
    "OfflineGame.WorldState.Project.SavedPredecessorMustBeEarlierAndDue",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGProjectPredecessorDeadlineTest::RunTest(const FString&)
{
    const FString Directory=MakeTerritoryTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    FString Error;
    const auto Ruler=FOGEntityId::NewId(), Location=FOGEntityId::NewId();
    if (!Store.Open(FPaths::Combine(Directory,TEXT("predecessor-deadline.db")),Error) ||
        !PrepareRulerAndLocation(Store,Ruler,Location,Error)) return false;
    FOGProjectService Service(Store);
    const FOGContentId Product(TEXT("test:resource.predecessor_output"));
    auto Check=[&](int32 EarlierSequence,int64 EarlierDue,bool ShouldProduce)
    {
        FOGEntityId ProjectId;
        if (!Service.StartProject(Ruler,Location,FOGContentId(TEXT("test:project.predecessor")),
            {},10,40,TEXT("{}"),ProjectId,Error)) return false;
        FOGProjectPhaseRecord Prerequisite;
        Prerequisite.ProjectId=ProjectId;
        Prerequisite.PhaseId=FOGContentId(TEXT("test:phase.prerequisite"));
        Prerequisite.Sequence=EarlierSequence;
        Prerequisite.StartWorldTick=10;
        Prerequisite.ResolveWorldTick=EarlierDue;
        Prerequisite.Status=TEXT("completed");
        Prerequisite.ProgressBps=10000;
        if (!Store.UpsertProjectPhase(Prerequisite,Error)) return false;
        FOGProjectPhaseRecord Producing;
        Producing.ProjectId=ProjectId;
        Producing.PhaseId=FOGContentId(TEXT("test:phase.producing"));
        Producing.Sequence=1;
        Producing.StartWorldTick=10;
        Producing.ResolveWorldTick=30;
        FOGProjectPhasePlan Plan;
        Plan.RequiredEarlierPhases.Add(Prerequisite.PhaseId);
        auto& Output=Plan.Produces.AddDefaulted_GetRef();
        Output.ResourceId=Product;
        Output.Amount=5;
        auto Root=MakeShared<FJsonObject>();
        Plan.WriteTo(*Root);
        if (!FJsonSerializer::Serialize(Root,TJsonWriterFactory<>::Create(&Producing.PayloadJson)) ||
            !Service.SetProjectPhase(Producing,Error) ||
            !Store.SetResourceBalance(Ruler,Product,0,Error)) return false;
        FOGProjectRecord Project;
        bool Found=false;
        int64 Balance=0;
        if (!Service.RefreshProject(ProjectId,40,Project,Error) ||
            !Store.TryReadResourceBalance(Ruler,Product,Found,Balance,Error) || !Found) return false;
        if (ShouldProduce)
        {
            TestFalse(TEXT("Raw phase writer cannot reopen a settled resource consequence"),
                Store.UpsertProjectPhase(Producing,Error));
            if (!Service.RefreshProject(ProjectId,41,Project,Error) ||
                !Store.TryReadResourceBalance(Ruler,Product,Found,Balance,Error) || !Found) return false;
        }
        return TestEqual(TEXT("Only a prior and due phase can authorize resource output"),
            Balance,ShouldProduce?int64(5):int64(0));
    };
    const bool bFuture=Check(0,35,false);
    const bool bLater=Check(2,30,false);
    const bool bSameTickEarlier=Check(0,30,true);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return bFuture && bLater && bSameTickEarlier;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGProjectPlanVersionCustodyTest,
    "OfflineGame.WorldState.Project.AuthoredPlanVersionCustody",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGProjectPlanVersionCustodyTest::RunTest(const FString&)
{
    FOGProjectPhasePlan Plan;
    FString Error;
    TestTrue(TEXT("Omitted legacy metadata is genuinely timing-only"),
        FOGProjectPhasePlan::ReadFrom(TEXT(""), Plan, Error) && !Plan.IsConfigured());
    TestTrue(TEXT("A metadata-only object is genuinely timing-only"),
        FOGProjectPhasePlan::ReadFrom(TEXT("{\"display_name\":\"Survey\"}"), Plan, Error) && !Plan.IsConfigured());
    TestFalse(TEXT("Corrupt JSON cannot be treated as unconditional"),
        FOGProjectPhasePlan::ReadFrom(TEXT("{\"conditional_ph"), Plan, Error));
    TestFalse(TEXT("An unsupported conditional plan cannot become elapsed-only work"),
        FOGProjectPhasePlan::ReadFrom(TEXT("{\"conditional_phase_v3\":{}}"), Plan, Error));
    TestFalse(TEXT("Incomplete facility plan cannot become elapsed-only work"),
        FOGProjectPhasePlan::ReadFrom(TEXT("{\"conditional_phase_v2\":{}}"), Plan, Error));
    TestFalse(TEXT("A bad known plan could never supply a saved prerequisite"),
        FOGProjectPhasePlan::ReadFrom(TEXT("{\"conditional_phase_v1\":null}"), Plan, Error));
    const FString Directory = MakeTerritoryTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    const auto Ruler = FOGEntityId::NewId(), Location = FOGEntityId::NewId();
    if (!Store.Open(FPaths::Combine(Directory, TEXT("authored-plan.db")), Error) ||
        !PrepareRulerAndLocation(Store, Ruler, Location, Error)) return false;
    FOGProjectService Projects(Store);
    FOGEntityId ProjectId;
    if (!Projects.StartProject(Ruler, Location, FOGContentId(TEXT("test:project.version_custody")),
            {}, 1, 25, TEXT("{}"), ProjectId, Error)) return false;
    FOGProjectPhaseRecord Original;
    Original.ProjectId = ProjectId;
    Original.PhaseId = FOGContentId(TEXT("test:phase.issued"));
    Original.StartWorldTick = 1;
    Original.ResolveWorldTick = 15;
    Original.Status = TEXT("planned");
    if (!Store.UpsertProjectPhase(Original, Error)) return false;
    FOGProjectPhasePlan FacilityPlan;
    FacilityPlan.FacilityChange.Operation = EOGProjectFacilityChange::Commission;
    FacilityPlan.FacilityChange.FacilityId = FOGEntityId::NewId();
    FacilityPlan.FacilityChange.FacilityTypeId = FOGContentId(TEXT("test:facility.workshop"));
    auto FacilityJson = MakeShared<FJsonObject>();
    FacilityPlan.WriteTo(*FacilityJson);
    FOGProjectPhaseRecord FacilityPhase = Original;
    FacilityPhase.PhaseId = FOGContentId(TEXT("test:phase.commission"));
    if (!FJsonSerializer::Serialize(FacilityJson, TJsonWriterFactory<>::Create(&FacilityPhase.PayloadJson))) return false;
    FOGProjectPhasePlan RecoveredPlan;
    TestTrue(TEXT("Facility plan retains exact identity and operation in version two"),
        FOGProjectPhasePlan::ReadFrom(FacilityPhase.PayloadJson, RecoveredPlan, Error) &&
        RecoveredPlan.FacilityChange.FacilityId == FacilityPlan.FacilityChange.FacilityId &&
        RecoveredPlan.FacilityChange.FacilityTypeId == FacilityPlan.FacilityChange.FacilityTypeId &&
        RecoveredPlan.FacilityChange.Operation == EOGProjectFacilityChange::Commission);
    TestFalse(TEXT("Generic service cannot issue a facility lifecycle"), Projects.SetProjectPhase(FacilityPhase, Error));
    TestFalse(TEXT("Generic storage cannot issue a facility lifecycle"), Store.UpsertProjectPhase(FacilityPhase, Error));
    bool bOperational = true; FOGEntityId FacilityReceipt;
    TestTrue(TEXT("No independent facility means no operational proof"),
        FOGProjectService::ReadOperationalFacilityAt(Store, FacilityPlan.FacilityChange.FacilityId,
            Location, 15, bOperational, FacilityReceipt, Error) && !bOperational && !FacilityReceipt.IsValid());
    // This fixture writes the same direct issue shape as installed admission.
    FOGWorldEvent Issue;
    Issue.EventId = FOGEntityId::NewId();
    Issue.EventType = TEXT("foundation.strategy.project_started");
    Issue.PrimaryEntity = Ruler;
    Issue.RelatedEntities = {ProjectId};
    Issue.WorldTick = 1;
    Issue.bChronicleEligible = true;
    Issue.PayloadJson = FString::Printf(
        TEXT("{\"action\":\"foundation.strategy.project_started\",\"subject_id\":\"%s\",\"project_due_tick_exact\":\"25\"}"),
        *ProjectId.ToString());
    if (!Store.AppendWorldEvent(Issue, Error)) return false;
    FOGProjectPhaseRecord Edited = Original;
    Edited.ResolveWorldTick = 16;
    TestFalse(TEXT("The raw store cannot retime an installed pending phase"), Store.UpsertProjectPhase(Edited, Error));
    Edited.PhaseId = FOGContentId(TEXT("test:phase.injection"));
    TestFalse(TEXT("Generic service cannot append a new phase to an issued plan"), Projects.SetProjectPhase(Edited, Error));
    FOGProjectAssignmentRecord Unwitnessed;
    Unwitnessed.ProjectId = ProjectId;
    Unwitnessed.AssigneeEntityId = Ruler;
    Unwitnessed.RoleId = FOGContentId(TEXT("test:role.unwitnessed"));
    TestFalse(TEXT("Direct store cannot create a raw assignment for an installed Project"),
        Store.UpsertProjectAssignment(Unwitnessed, Error));
    TestFalse(TEXT("Generic service cannot inject a dated assignment into installed work"),
        Projects.AssignProjectRole(Unwitnessed, Error));
    TArray<FOGProjectAssignmentRecord> SavedAssignments;
    TestTrue(TEXT("No rejected assignment was persisted"),
        Store.ListProjectAssignments(ProjectId, SavedAssignments, Error) && SavedAssignments.IsEmpty());
    FOGProjectRecord Header;
    TArray<FOGProjectPhaseRecord> Saved;
    bool bHeaderFound = false;
    if (!Store.TryReadProject(ProjectId, bHeaderFound, Header, Error) || !bHeaderFound) return false;
    auto Rewritten = Header;
    Rewritten.Status = EOGProjectStatus::Cancelled;
    TestFalse(TEXT("Raw header writer cannot cancel or preempt the installed order"),
        Store.UpsertProject(Rewritten, 1, Error));
    Rewritten = Header;
    Rewritten.ResolveWorldTick = 21;
    TestFalse(TEXT("Raw header writer cannot retime an installed order"),
        Store.UpsertProject(Rewritten, 1, Error));
    TestFalse(TEXT("Generic service cannot settle an installed order before its resolver"),
        Projects.RefreshProject(ProjectId, 25, Header, Error));
    TestFalse(TEXT("Generic phase service cannot settle an installed phase before its resolver"),
        Projects.RefreshProjectPhases(ProjectId, 15, Saved, Error));
    TestTrue(TEXT("Rejected edits leave the canonical issued plan intact"),
        Store.ListProjectPhases(ProjectId, Saved, Error) && Saved.Num() == 1 && Saved[0].ResolveWorldTick == 15);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSettlementCoverageHistoryTest,
    "OfflineGame.WorldState.Territory.SettlementUsesHistoricalGeographicCoverage",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGSettlementCoverageHistoryTest::RunTest(const FString&)
{
    const FString Directory=MakeTerritoryTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    FString Error;
    const auto Ruler=FOGEntityId::NewId(), Root=FOGEntityId::NewId(), Settlement=FOGEntityId::NewId();
    if (!Store.Open(FPaths::Combine(Directory,TEXT("settlement-coverage.db")),Error) ||
        !PrepareRulerAndLocation(Store,Ruler,Root,Error)) return false;
    FOGLocationRecord Place; Place.LocationId=Settlement; Place.ParentLocationId=Root; Place.Kind=TEXT("settlement");
    if (!Store.UpsertLocation(Place,0,Error)) return false;
    FOGTerritoryRecord Territory;
    Territory.TerritoryId=FOGEntityId::NewId(); Territory.RulerId=Ruler;
    Territory.RootLocationId=Root; Territory.Population=20;
    if (!Store.UpsertTerritory(Territory,1,Error)) return false;
    auto MemberAt=[&](const FOGEntityId& Site,int64 Tick,bool Expected)
    {
        bool Member=false;
        return FOGCivilizationLogisticsService::ReadSettlementMembership(Store,Site,Territory,Tick,Member,Error) && Member==Expected;
    };
    TestTrue(TEXT("Unadmitted child geography is not automatically territorial"),MemberAt(Settlement,1,false));
    TestTrue(TEXT("Canonical root has its existing relation"),MemberAt(Root,1,true));
    FOGLocationTerritoryRecord Relation;
    Relation.LocationId=Settlement; Relation.TerritoryId=Territory.TerritoryId; Relation.CoverageBps=10000;
    if (!Store.UpsertLocationTerritory(Relation,Error,2)) return false;
    TestTrue(TEXT("Actual coverage admits settlement"),MemberAt(Settlement,2,true));
    Relation.CoverageBps=0;
    if (!Store.UpsertLocationTerritory(Relation,Error,5)) return false;
    TestTrue(TEXT("Earlier admitted coverage remains historically readable"),MemberAt(Settlement,2,true));
    TestTrue(TEXT("No early coverage inferred from later admission"),MemberAt(Settlement,1,false));
    TestTrue(TEXT("Actual loss suspends settlement membership"),MemberAt(Settlement,5,false));
    Relation.LocationId=Root;
    if (!Store.UpsertLocationTerritory(Relation,Error,6)) return false;
    TestTrue(TEXT("Explicit root coverage loss defeats legacy root fallback"),MemberAt(Root,6,false));
    TestTrue(TEXT("Earlier root membership is not rewritten"),MemberAt(Root,1,true));
    return true;
}

#endif
