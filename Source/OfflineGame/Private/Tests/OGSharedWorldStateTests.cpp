#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGSharedWorldStateService.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
FString MakeWorldStateTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(
            EGuidFormats::Digits));
}
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGCanonicalLocationContainmentTest,
    "OfflineGame.WorldState.LocationContainmentRejectsCyclesWithoutLeakingRevision",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCanonicalLocationContainmentTest::RunTest(const FString&)
{
    const FString Directory = MakeWorldStateTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open canonical store"), Store.Open(FPaths::Combine(Directory, TEXT("topology.db")), Error)))
        return false;
    FOGLocationRecord Root;
    Root.LocationId = FOGEntityId::NewId();
    Root.Kind = TEXT("region");
    auto Branch = Root;
    Branch.LocationId = FOGEntityId::NewId();
    Branch.ParentLocationId = Root.LocationId;
    auto Leaf = Branch;
    Leaf.LocationId = FOGEntityId::NewId();
    Leaf.ParentLocationId = Branch.LocationId;
    if (!TestTrue(TEXT("Persist valid rooted geography"), Store.UpsertLocation(Root, 0, Error) &&
        Store.UpsertLocation(Branch, 0, Error) && Store.UpsertLocation(Leaf, 0, Error))) return false;

    bool bFound = false;
    FName Kind;
    FString State;
    int64 RevisionBefore = 0;
    if (!TestTrue(TEXT("Record original canonical revision"),
        Store.TryReadEntity(Root.LocationId, bFound, Kind, State, RevisionBefore, Error) && bFound)) return false;
    const auto Sibling = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Stage unrelated World change"), Store.BeginTransaction(Error) &&
        Store.UpsertEntity(Sibling, TEXT("ruler"), 1, TEXT("{}"), Error))) return false;
    auto InvalidRoot = Root;
    InvalidRoot.ParentLocationId = Leaf.LocationId;
    TestFalse(TEXT("Reject making a descendant the parent"), Store.UpsertLocation(InvalidRoot, 1, Error));
    auto Self = Root;
    Self.LocationId = FOGEntityId::NewId();
    Self.ParentLocationId = Self.LocationId;
    TestFalse(TEXT("Reject a self-contained location"), Store.UpsertLocation(Self, 1, Error));
    if (!TestTrue(TEXT("Parent operation stays usable"), Store.CommitTransaction(Error))) return false;

    int64 RevisionAfter = 0;
    FOGLocationRecord Persisted;
    TestTrue(TEXT("Original World root and its revision are preserved"),
        Store.TryReadEntity(Root.LocationId, bFound, Kind, State, RevisionAfter, Error) &&
        bFound && RevisionAfter == RevisionBefore &&
        Store.TryReadLocation(Root.LocationId, bFound, Persisted, Error) &&
        bFound && !Persisted.ParentLocationId.IsValid());
    TestTrue(TEXT("Rejected self-parent created no orphan entity"),
        Store.TryReadEntity(Self.LocationId, bFound, Kind, State, RevisionAfter, Error) && !bFound);
    TestTrue(TEXT("Sibling mutation survives rejection"),
        Store.TryReadEntity(Sibling, bFound, Kind, State, RevisionAfter, Error) && bFound);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGSharedWorldStateCrossModeTest,
    "OfflineGame.WorldState.WorldModeDiscoveryVisibleInRulerModeAfterRestart",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGSharedWorldStateCrossModeTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeWorldStateTestDirectory();

    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("shared_world.db"));

    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    const FOGEntityId RulerId =
        FOGEntityId::NewId();

    const FOGEntityId OtherObserverId =
        FOGEntityId::NewId();

    const FOGEntityId RuinLocationId =
        FOGEntityId::NewId();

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
            TEXT("Persist Ruler entity"),
            Store.UpsertEntity(
                RulerId,
                TEXT("ruler"),
                0,
                TEXT("{}"),
                Error));

        TestTrue(
            TEXT("Persist second observer entity"),
            Store.UpsertEntity(
                OtherObserverId,
                TEXT("faction"),
                0,
                TEXT("{}"),
                Error));

        FOGLocationRecord Ruin;
        Ruin.LocationId =
            RuinLocationId;
        Ruin.Kind =
            TEXT("ruin");
        Ruin.bPhysicallyAccessible =
            true;

        TestTrue(
            TEXT("Persist physical ruin"),
            Store.UpsertLocation(
                Ruin,
                10,
                Error));

        FOGSharedWorldStateService WorldMode(
            Store);

        FOGWorldPresenceRecord Presence;
        Presence.EntityId =
            RulerId;
        Presence.LocationId =
            RuinLocationId;
        Presence.LocalPosition =
            FVector3d(
                120.5,
                -33.25,
                900.0);
        Presence.MovementContext =
            TEXT("ground");
        Presence.UpdatedWorldTick =
            100;

        TestTrue(
            TEXT("World Mode writes authoritative physical presence"),
            WorldMode.UpdatePhysicalPresence(
                Presence,
                Error));

        TestTrue(
            TEXT("World Mode records located knowledge"),
            WorldMode.RecordLocationDiscovery(
                RulerId,
                RuinLocationId,
                EOGLocationKnowledgeLevel::Located,
                101,
                Error));

        TestTrue(
            TEXT("A weaker later report cannot downgrade knowledge"),
            WorldMode.RecordLocationDiscovery(
                RulerId,
                RuinLocationId,
                EOGLocationKnowledgeLevel::Rumored,
                102,
                Error));

        bool bFactFound = false;
        FOGKnowledgeFactRecord Fact;
        if (!TestTrue(TEXT("A weaker observation cannot retimestamp the prior stronger fact"),
            Store.TryReadKnowledgeFact(RulerId, FOGSharedWorldStateService::LocationKnowledgeFactKey(),
                RuinLocationId, bFactFound, Fact, Error) && bFactFound && Fact.UpdatedWorldTick == 101))
            return false;
        TestFalse(TEXT("A promotion cannot predate the current stronger observation"),
            WorldMode.RecordLocationDiscovery(RulerId, RuinLocationId,
                EOGLocationKnowledgeLevel::Observed, 100, Error));
        TestFalse(TEXT("Unknown is absence of discovery, not a stored level"),
            WorldMode.RecordLocationDiscovery(RulerId, RuinLocationId,
                EOGLocationKnowledgeLevel::Unknown, 102, Error));

        TestTrue(
            TEXT("Direct observation upgrades knowledge"),
            WorldMode.RecordLocationDiscovery(
                RulerId,
                RuinLocationId,
                EOGLocationKnowledgeLevel::Observed,
                103,
                Error));
        const FName Alias(TEXT("WORLD.LOCATION_KNOWLEDGE"));
        if (!TestTrue(TEXT("A compatible native name reads the original evidence"),
            Store.TryReadKnowledgeFact(RulerId,Alias,RuinLocationId,bFactFound,Fact,Error) &&
            bFactFound && Fact.LearnedWorldTick==101 && Fact.UpdatedWorldTick==103)) return false;
        Fact.FactKey=Alias;
        if (!TestTrue(TEXT("Writing a compatible native name preserves one witness/subject fact"),
            Store.UpsertKnowledgeFact(Fact,Error))) return false;
        TArray<FOGKnowledgeFactRecord> OwnerFacts;
        if (!Store.ListKnowledgeFactsByOwner(RulerId,OwnerFacts,Error)) return false;
        TestEqual(TEXT("The owner list contains one logical fact, not two aliases"),
            OwnerFacts.FilterByPredicate([&](const auto& Row)
            { return Row.FactKey==Alias && Row.SubjectEntityId==RuinLocationId; }).Num(),1);
    }

    {
        FOGSQLiteWorldStore Store;
        FString Error;

        TestTrue(
            TEXT("Reopen database"),
            Store.Open(
                DatabasePath,
                Error));

        FOGSharedWorldStateService RulerMode(
            Store);

        bool bPresenceFound = false;
        FOGWorldPresenceRecord Presence;

        TestTrue(
            TEXT("Ruler Mode reads shared physical presence"),
            RulerMode.TryReadPhysicalPresence(
                RulerId,
                bPresenceFound,
                Presence,
                Error));

        TestTrue(
            TEXT("Physical presence survives restart"),
            bPresenceFound);

        TestTrue(
            TEXT("Ruler Mode reads the same physical location"),
            Presence.LocationId ==
                RuinLocationId);

        TestEqual(
            TEXT("Local X persists"),
            Presence.LocalPosition.X,
            120.5);

        TestEqual(
            TEXT("Local Y persists"),
            Presence.LocalPosition.Y,
            -33.25);

        TestEqual(
            TEXT("Local Z persists"),
            Presence.LocalPosition.Z,
            900.0);

        TestEqual(
            TEXT("Movement context persists"),
            Presence.MovementContext,
            FName(TEXT("ground")));

        bool bKnown = false;
        EOGLocationKnowledgeLevel Knowledge =
            EOGLocationKnowledgeLevel::Rumored;

        TestTrue(
            TEXT("Ruler Mode reads World Mode discovery"),
            RulerMode.TryReadLocationKnowledge(
                RulerId,
                RuinLocationId,
                bKnown,
                Knowledge,
                Error));

        TestTrue(
            TEXT("Ruler knows the discovered ruin"),
            bKnown);

        bool bFactFound = false;
        FOGKnowledgeFactRecord Fact;
        if (!Store.TryReadKnowledgeFact(RulerId, FOGSharedWorldStateService::LocationKnowledgeFactKey(),
            RuinLocationId, bFactFound, Fact, Error) || !bFactFound) return false;
        TestTrue(TEXT("First acquisition and actual later promotion survive reopen"),
            Fact.LearnedWorldTick == 101 && Fact.UpdatedWorldTick == 103);
        const FOGKnowledgeFactRecord Original = Fact;
        Fact.ValueJson = TEXT("{\"level\":2.5}");
        if (!Store.UpsertKnowledgeFact(Fact, Error)) return false;
        bool bMalformedKnown = false;
        EOGLocationKnowledgeLevel MalformedLevel = EOGLocationKnowledgeLevel::Unknown;
        TestFalse(TEXT("A fractional stored level is never promoted into approved knowledge"),
            RulerMode.TryReadLocationKnowledge(RulerId, RuinLocationId, bMalformedKnown, MalformedLevel, Error));
        if (!Store.UpsertKnowledgeFact(Original, Error)) return false;

        FOGWorldEvent Unrelated;
        Unrelated.EventId=FOGEntityId::NewId(); Unrelated.EventType=TEXT("test.unrelated_receipt");
        Unrelated.PrimaryEntity=RulerId; Unrelated.WorldTick=Original.UpdatedWorldTick;
        Unrelated.RelatedEntities.Add(RuinLocationId); Unrelated.PayloadJson=TEXT("{}");
        Fact=Original; Fact.SourceEventId=Unrelated.EventId;
        Fact.bHasEvidenceWorldTick=true; Fact.EvidenceWorldTick=Original.UpdatedWorldTick;
        if (!Store.AppendWorldEvent(Unrelated, Error) || !Store.UpsertKnowledgeFact(Fact, Error)) return false;
        TestFalse(TEXT("An unrelated event cannot act as the retained Dispatch report"),
            RulerMode.TryReadLocationKnowledge(RulerId,RuinLocationId,bMalformedKnown,MalformedLevel,Error));
        TestFalse(TEXT("Invalid report cannot mark the location known"), bMalformedKnown);
        if (!Store.UpsertKnowledgeFact(Original, Error)) return false;

        TestEqual(
            TEXT("Highest acquired knowledge is retained"),
            Knowledge,
            EOGLocationKnowledgeLevel::Observed);

        bool bOtherKnows = true;
        EOGLocationKnowledgeLevel OtherKnowledge =
            EOGLocationKnowledgeLevel::Rumored;

        TestTrue(
            TEXT("Other observer knowledge lookup succeeds"),
            RulerMode.TryReadLocationKnowledge(
                OtherObserverId,
                RuinLocationId,
                bOtherKnows,
                OtherKnowledge,
                Error));

        TestFalse(
            TEXT("Physical truth does not imply omniscient knowledge"),
            bOtherKnows);

        bool bLocationFound = false;
        FOGLocationRecord StoredLocation;

        TestTrue(
            TEXT("Read canonical physical location"),
            Store.TryReadLocation(
                RuinLocationId,
                bLocationFound,
                StoredLocation,
                Error));

        TestTrue(
            TEXT("Ruin remains physically real even for observers who do not know it"),
            bLocationFound);

        TestEqual(
            TEXT("Location kind persists"),
            StoredLocation.Kind,
            FName(TEXT("ruin")));
    }

    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);

    return true;
}

#endif
