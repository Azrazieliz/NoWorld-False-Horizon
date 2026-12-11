#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGFactionWarService.h"
#include "Runtime/OGFoundationStrategicRuntime.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

namespace
{
FString MakeAuthorityTestDirectory()
{
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCanonicalSovereigntyHistoryTest,
    "OfflineGame.Persistence.Authority.SovereigntyAndPermanentGachaHistory",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCanonicalSovereigntyHistoryTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeAuthorityTestDirectory();
    const FString Path = FPaths::Combine(Directory, TEXT("history.db"));
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory, false, true); };
    FString Error;
    const FOGEntityId Ruler = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Open a World and persist its Ruler"), Store.Open(Path, Error) &&
        Store.UpsertEntity(Ruler, TEXT("ruler"), 0, TEXT("{}"), Error)))
    {
        return false;
    }

    FOGRulerGachaAccessRecord Access;
    Access.RulerId = Ruler;
    Access.bHasQualificationStart = true;
    Access.bPermanentlyUnlocked = true;
    Access.bHasUnlockedWorldTick = true;
    Access.UnlockedWorldTick = 21;
    Access.UpdatedWorldTick = 21;
    TestTrue(TEXT("Persist first permanent unlock"), Store.UpsertRulerGachaAccess(Access, Error));
    Access.bHasQualificationStart = false;
    Access.bPermanentlyUnlocked = false;
    Access.bHasUnlockedWorldTick = false;
    Access.UpdatedWorldTick = 22;
    TestTrue(TEXT("Project later Territory loss"), Store.UpsertRulerGachaAccess(Access, Error));
    Access.bPermanentlyUnlocked = true;
    Access.bHasUnlockedWorldTick = true;
    Access.UnlockedWorldTick = 23;
    Access.UpdatedWorldTick = 23;
    TestTrue(TEXT("Refresh an already permanent grant"), Store.UpsertRulerGachaAccess(Access, Error));
    Access.UpdatedWorldTick = 22;
    Access.UnlockedWorldTick = 21;
    TestFalse(TEXT("Reject a stale access projection"), Store.UpsertRulerGachaAccess(Access, Error));

    FOGRulerSovereigntyStateRecord State;
    State.RulerId = Ruler;
    State.CurrentTitle = TEXT("overlord");
    State.HistoricalPeakTitle = TEXT("ruler");
    State.bHasLastEffectiveControlTick = true;
    State.LastEffectiveControlWorldTick = 25;
    State.UpdatedWorldTick = 25;
    TestTrue(TEXT("Record active Overlord and its observed highest title"),
        Store.UpsertRulerSovereigntyState(State, Error));
    State.CurrentTitle = NAME_None;
    State.HistoricalPeakTitle = NAME_None;
    State.bHasLastEffectiveControlTick = false;
    State.UpdatedWorldTick = 26;
    TestTrue(TEXT("Project real sovereignty loss"), Store.UpsertRulerSovereigntyState(State, Error));
    State.CurrentTitle = TEXT("ruler");
    State.UpdatedWorldTick = 25;
    TestFalse(TEXT("Reject a stale current-title projection"), Store.UpsertRulerSovereigntyState(State, Error));

    Store.Close();
    if (!TestTrue(TEXT("Reopen committed authority history"), Store.Open(Path, Error)))
    {
        return false;
    }
    bool bFound = false;
    TestTrue(TEXT("First unlock and qualification origin survive loss and attempted replacement"),
        Store.TryReadRulerGachaAccess(Ruler, bFound, Access, Error) && bFound &&
        Access.bPermanentlyUnlocked && Access.bHasUnlockedWorldTick && Access.UnlockedWorldTick == 21 &&
        Access.bHasQualificationStart && Access.QualificationStartWorldTick == 0 && Access.UpdatedWorldTick == 23);
    TestTrue(TEXT("Current title can fall while highest title and prior effective control remain"),
        Store.TryReadRulerSovereigntyState(Ruler, bFound, State, Error) && bFound &&
        State.CurrentTitle.IsNone() && State.HistoricalPeakTitle == FName(TEXT("overlord")) &&
        State.bHasLastEffectiveControlTick && State.LastEffectiveControlWorldTick == 25 && State.UpdatedWorldTick == 26);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCanonicalWarHistoryTest,
    "OfflineGame.Persistence.Authority.WarOwnershipAndAtomicHistory",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCanonicalWarHistoryTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeAuthorityTestDirectory();
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory, false, true); };
    FString Error;
    FOGFactionRecord Attacker;
    Attacker.FactionId = FOGEntityId::NewId();
    Attacker.Kind = TEXT("faction");
    FOGFactionRecord Defender = Attacker;
    Defender.FactionId = FOGEntityId::NewId();
    FOGLocationRecord Location;
    Location.LocationId = FOGEntityId::NewId();
    Location.Kind = TEXT("region");
    if (!TestTrue(TEXT("Seed the authoritative War fixtures"),
        Store.Open(FPaths::Combine(Directory, TEXT("war.db")), Error) &&
        Store.UpsertFaction(Attacker, 0, Error) && Store.UpsertFaction(Defender, 0, Error) &&
        Store.UpsertLocation(Location, 0, Error)))
    {
        return false;
    }

    FOGFactionWarService Wars(Store);
    auto DeclarationIssuer = Attacker, DeclarationTarget = Defender;
    DeclarationIssuer.FactionId = FOGEntityId::NewId();
    DeclarationTarget.FactionId = FOGEntityId::NewId();
    if (!Store.UpsertFaction(DeclarationIssuer, 0, Error) || !Store.UpsertFaction(DeclarationTarget, 0, Error)) return false;
    auto LaterFaction = DeclarationTarget;
    LaterFaction.FactionId = FOGEntityId::NewId();
    if (!Store.UpsertFaction(LaterFaction, 21, Error)) return false;
    FOGEntityId Unfounded;
    TestFalse(TEXT("A faction cannot found a War before its canonical birth"),
        Wars.DeclareWar(DeclarationIssuer.FactionId, LaterFaction.FactionId, TEXT("contain"), Location.LocationId, 20, Unfounded, Error));
    if (!Wars.BreakAlliance(DeclarationIssuer.FactionId, DeclarationTarget.FactionId, 20, Error)) return false;
    TestFalse(TEXT("Later inactive Alliance does not prove a prior declaration's diplomatic state"),
        Wars.DeclareWar(DeclarationIssuer.FactionId, DeclarationTarget.FactionId, TEXT("contain"), Location.LocationId, 19, Unfounded, Error));
    TestTrue(TEXT("A neutral known present relation requires no artificial war prerequisite"),
        Wars.DeclareWar(DeclarationIssuer.FactionId, DeclarationTarget.FactionId, TEXT("contain"), FOGEntityId(), 20, Unfounded, Error));

    FOGEntityId WarA;
    FOGEntityId WarB;
    FOGEntityId FrontId;
    if (!TestTrue(TEXT("Create separate Wars and a front owned by the first War"),
        Wars.DeclareWar(Attacker.FactionId, Defender.FactionId, TEXT("control"), Location.LocationId, 10, WarA, Error) &&
        Wars.DeclareWar(Attacker.FactionId, Defender.FactionId, TEXT("contain"), Location.LocationId, 11, WarB, Error) &&
        Wars.CreateWarFront(WarA, Location.LocationId, FOGEntityId(), 12, TEXT("{}"), FrontId, Error)))
    {
        return false;
    }

    auto LaterPlace = Location;
    LaterPlace.LocationId = FOGEntityId::NewId();
    if (!Store.UpsertLocation(LaterPlace, 14, Error)) return false;
    FOGEntityId LaterFrontId;
    TestFalse(TEXT("Future Location cannot host an earlier front"),
        Wars.CreateWarFront(WarA, LaterPlace.LocationId, FOGEntityId(), 13, TEXT("{}"), LaterFrontId, Error));
    if (!TestTrue(TEXT("Open when the exact Location actually exists"),
        Wars.CreateWarFront(WarA, LaterPlace.LocationId, FOGEntityId(), 14, TEXT("{}"), LaterFrontId, Error))) return false;
    TArray<FOGWorldEvent> Openings;
    TestTrue(TEXT("Actual front opening retains exact owner and causal geography"),
        Store.ListWorldEvents(LaterFrontId, TEXT("war.front_opened"), true, 2, Openings, Error) &&
        Openings.Num() == 1 && Openings[0].WorldTick == 14 && Openings[0].PrimaryEntity == LaterFrontId &&
        Openings[0].RelatedEntities.Contains(WarA) && Openings[0].RelatedEntities.Contains(LaterPlace.LocationId));
    FOGWarFrontRecord Ended;
    bool bEndedFound = false;
    if (!Store.TryReadWarFront(LaterFrontId, bEndedFound, Ended, Error) || !bEndedFound) return false;
    Ended.bHasEndWorldTick = true;
    Ended.EndWorldTick = 16;
    if (!Store.UpsertWarFront(Ended, 14, Error)) return false;
    FOGEntityId NewOrder;
    TestFalse(TEXT("An ended front cannot receive a new live order"),
        Wars.IssueWarOrder(WarA, LaterFrontId, Attacker.FactionId, Defender.FactionId,
            FOGContentId(TEXT("test:war_intent.hold")), TEXT("{}"), 16, NewOrder, Error));

    FOGWarObjectiveRecord Objective;
    Objective.WarId = WarB;
    Objective.FrontId = FrontId;
    Objective.ObjectiveId = FOGContentId(TEXT("test:war_objective.control"));
    Objective.Status = TEXT("active");
    TestFalse(TEXT("Reject a front owned by another War even at the low-level writer"),
        Store.UpsertWarObjective(Objective, Error));
    Objective.FrontId = FOGEntityId::NewId();
    TestFalse(TEXT("Reject an unknown nonempty front"), Store.UpsertWarObjective(Objective, Error));
    Objective.FrontId = FOGEntityId();
    TestTrue(TEXT("Accept a War-wide objective"), Store.UpsertWarObjective(Objective, Error));
    Objective.FrontId = FrontId;
    Objective.WarId = WarA;
    TestTrue(TEXT("Accept the current War's own front"), Store.UpsertWarObjective(Objective, Error));

    const FOGEntityId LaterLeader = FOGEntityId::NewId();
    auto JoinedLater = Attacker;
    JoinedLater.FactionId = FOGEntityId::NewId();
    JoinedLater.LeaderRulerId = LaterLeader;
    if (!Store.UpsertEntity(LaterLeader, TEXT("ruler"), 0, TEXT("{}"), Error) ||
        !Store.UpsertFaction(JoinedLater, 0, Error) ||
        !Wars.JoinWar(WarA, JoinedLater.FactionId, 0, false, 16, Error)) return false;
    FOGFoundationStrategicRuntime Strategy(Store);
    FOGFoundationStrategicContext Context;
    Context.OwnerId = LaterLeader;
    Context.FactionId = JoinedLater.FactionId;
    Context.WarId = WarA;
    Context.LocationId = Location.LocationId;
    FOGFoundationStrategicCommand Command;
    Command.Action = EOGFoundationStrategicAction::CreateWarFront;
    Command.PayloadJson = TEXT("{}");
    Command.WorldTick = 15;
    FOGFoundationStrategicCommandResult Result;
    TestFalse(TEXT("Later participant cannot act in an earlier front"),
        Strategy.Execute(Context, Command, Result, Error));
    Command.WorldTick = 16;
    TestTrue(TEXT("The actual joined faction can open a front at its lawful tick"),
        Strategy.Execute(Context, Command, Result, Error));

    FOGWarFrontRecord Front;
    bool bFound = false;
    if (!TestTrue(TEXT("Read the persisted front"), Store.TryReadWarFront(FrontId, bFound, Front, Error) && bFound) ||
        !TestTrue(TEXT("Open a caller transaction"), Store.BeginTransaction(Error)))
    {
        return false;
    }
    FName Kind;
    FString StateJson;
    int64 RevisionBefore = 0;
    TestTrue(TEXT("Read original front entity revision"),
        Store.TryReadEntity(FrontId, bFound, Kind, StateJson, RevisionBefore, Error) && bFound);
    Front.WarId = WarB;
    TestFalse(TEXT("An existing front cannot be reparented"), Store.UpsertWarFront(Front, 12, Error));
    int64 RevisionAfter = 0;
    TestTrue(TEXT("Failed nested front write leaves no entity mutation"),
        Store.TryReadEntity(FrontId, bFound, Kind, StateJson, RevisionAfter, Error) && bFound &&
        RevisionBefore == RevisionAfter);
    TestTrue(TEXT("Caller transaction still commits"), Store.CommitTransaction(Error));

    FOGWarOrderRecord Order;
    Order.OrderId = FOGEntityId::NewId();
    Order.WarId = WarB;
    Order.FrontId = FrontId;
    Order.IssuerEntityId = Attacker.FactionId;
    Order.RecipientEntityId = Defender.FactionId;
    Order.IntentId = FOGContentId(TEXT("test:war_intent.hold"));
    Order.IssuedWorldTick = 13;
    TestFalse(TEXT("Wrong-War front invalidates the order"), Store.UpsertWarOrder(Order, 13, Error));
    Order.WarId = WarA;
    TestTrue(TEXT("Persist the owning War's order"), Store.UpsertWarOrder(Order, 13, Error));
    Order.IntentId = FOGContentId(TEXT("test:war_intent.changed"));
    TestFalse(TEXT("An issued order's intent cannot be rewritten"), Store.UpsertWarOrder(Order, 13, Error));
    auto FutureOrder = Order;
    FutureOrder.OrderId = FOGEntityId::NewId();
    FutureOrder.RecipientEntityId = FOGEntityId::NewId();
    if (!Store.UpsertEntity(FutureOrder.RecipientEntityId, TEXT("army"), 14, TEXT("{}"), Error)) return false;
    TestFalse(TEXT("Later Army cannot receive a backdated War order"), Store.UpsertWarOrder(FutureOrder, 13, Error));
    FutureOrder.IssuedWorldTick = 14;
    TestTrue(TEXT("Joined recipient is valid at its real issue tick"), Store.UpsertWarOrder(FutureOrder, 14, Error));
    return true;
}

#endif
