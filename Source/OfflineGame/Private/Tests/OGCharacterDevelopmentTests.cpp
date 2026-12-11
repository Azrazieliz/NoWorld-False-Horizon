#include "Progression/OGCharacterDevelopmentService.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Persistence/OGSQLiteWorldStore.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatVitalityService.h"
#include "Progression/OGGrandConvergenceService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
struct FDevelopmentFixture
{
    FOGSQLiteWorldStore Store;
    FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation/Development"), FGuid::NewGuid().ToString(EGuidFormats::Digits));
    FString Error;
    FOGEntityId Ruler = FOGEntityId::NewId();
    FOGEntityId CopyA = FOGEntityId::NewId();
    FOGEntityId CopyB = FOGEntityId::NewId();
    FOGContentId Identity{TEXT("fixture:character.development.identity")};
    FOGContentId Version{TEXT("fixture:character.development.version")};
    FOGContentId Resource{TEXT("fixture:resource.development")};

    bool Initialize(int64 AcquisitionTick = 0)
    {
        IFileManager::Get().MakeDirectory(*Directory, true);
        if (!Store.Open(FPaths::Combine(Directory, TEXT("world.sqlite")), Error) ||
            !Store.UpsertEntity(Ruler, TEXT("ruler"), 0, TEXT("{}"), Error) ||
            !Store.SetResourceBalance(Ruler, Resource, 500, Error)) return false;
        for (const auto& Id : {CopyA, CopyB})
        {
            FOGCharacterManifestationRecord M;
            M.ManifestationId = Id;
            M.OwningRulerId = Ruler;
            M.IdentityId = Identity;
            M.ActiveVersionId = Version;
            M.CurrentRarity = TEXT("SR");
            M.AcquisitionWorldTick = AcquisitionTick;
            if (!Store.UpsertCharacterManifestation(M, AcquisitionTick, Error)) return false;
        }
        return true;
    }
    FOGCharacterDevelopmentDefinition Definition() const
    {
        FOGCharacterDevelopmentDefinition D;
        D.DevelopmentId = FOGContentId(TEXT("fixture:development.first"));
        D.IdentityId = Identity;
        D.VersionId = Version;
        D.DisplayName = TEXT("Noncanonical development test");
        FOGDevelopmentCost Cost;
        Cost.ResourceId = Resource;
        Cost.DisplayName = TEXT("Test resource");
        Cost.Amount = 100;
        D.Costs.Add(Cost);
        D.ResultLevel = 2;
        D.RequiredRarity = TEXT("SR");
        D.ResultRarity = TEXT("SSR");
        D.ResultReinforcementState = TEXT("reinforced");
        D.StatGrants.Add(TEXT("attack"), FOGLargeNumber::FromInt64(50));
        D.StatGrants.Add(TEXT("max_hp"), FOGLargeNumber::FromInt64(200));
        return D;
    }
    ~FDevelopmentFixture()
    {
        Store.Close();
        IFileManager::Get().DeleteDirectory(*Directory, false, true);
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCharacterDevelopmentLearnedProofClockTest,
    "OfflineGame.Progression.Development.RequiredLearnedProofChronology",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCharacterDevelopmentLearnedProofClockTest::RunTest(const FString& Parameters)
{
    FDevelopmentFixture F;
    if (!TestTrue(TEXT("Canonical development fixture"), F.Initialize())) return false;
    auto Definition = F.Definition();
    FOGEntitySkillRecord Skill;
    Skill.OwnerEntityId = F.CopyA;
    Skill.SkillId = FOGContentId(TEXT("fixture:skill.development_prerequisite"));
    Skill.CurrentState = TEXT("learned");
    Skill.LearnedWorldTick = 21;
    FOGSkillProvenanceRecord Proof;
    Proof.OwnerEntityId = F.CopyA;
    Proof.SkillId = Skill.SkillId;
    Proof.SourceKind = TEXT("authored_lesson");
    Proof.SourceContentOrEntityId = TEXT("fixture:lesson.development_prerequisite");
    Proof.SourceWorldTick = Skill.LearnedWorldTick;
    if (!TestTrue(TEXT("Commit exact learned prerequisite"),
        FOGCharacterProgressionService(F.Store).LearnSkill(Skill, {Proof}, F.Error))) return false;
    Definition.RequiredSkills.Add({Skill.SkillId, Skill.CurrentState, TEXT("Learn the prerequisite technique")});

    FOGCharacterDevelopmentService Service(F.Store);
    FOGCharacterDevelopmentPreview Quote;
    if (!TestTrue(TEXT("Preview canonical skill prerequisite"), Service.Preview(F.Ruler, F.CopyA, Definition, Quote, F.Error)))
        return false;
    TestEqual(TEXT("The learned tick is the earliest eligible action"), Quote.EarliestWorldTick, int64(21));
    const FOGEntityId Request = FOGEntityId::NewId();
    bool Already = false;
    TestFalse(TEXT("Reject development before the exact technique was learned"),
        Service.Apply(F.Ruler, F.CopyA, Definition, Quote.ConfirmationToken, Request, 20, Already, F.Error));
    Skill.CurrentState=TEXT("sealed");
    Proof.SourceContentOrEntityId=TEXT("fixture:lesson.development_prerequisite_seal");
    Proof.SourceWorldTick=22;
    if (!FOGCharacterProgressionService(F.Store).LearnSkill(Skill,{Proof},F.Error)) return false;
    Skill.CurrentState=TEXT("learned");
    Proof.SourceContentOrEntityId=TEXT("fixture:lesson.development_prerequisite_restore");
    Proof.SourceWorldTick=23;
    if (!FOGCharacterProgressionService(F.Store).LearnSkill(Skill,{Proof},F.Error)) return false;
    FOGCharacterDevelopmentPreview Restored;
    if (!TestTrue(TEXT("Review the exact restored skill"),Service.Preview(F.Ruler,F.CopyA,Definition,Restored,F.Error)))
        return false;
    TestEqual(TEXT("Restored technique cannot qualify before its exact state observation"),Restored.EarliestWorldTick,int64(23));
    TestTrue(TEXT("Earlier confirmation did not review the new technique observation"),
        Restored.ConfirmationToken != Quote.ConfirmationToken);
    TestFalse(TEXT("Reject current learned state at the earlier sealed tick"),
        Service.Apply(F.Ruler,F.CopyA,Definition,Restored.ConfirmationToken,Request,22,Already,F.Error));
    TestTrue(TEXT("Existing same-tick eligibility is preserved"),
        Service.Apply(F.Ruler,F.CopyA,Definition,Restored.ConfirmationToken,Request,23,Already,F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCharacterDevelopmentRouteProofTest,
    "OfflineGame.Progression.Development.RequiredRouteChronology",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCharacterDevelopmentRouteProofTest::RunTest(const FString& Parameters)
{
    FDevelopmentFixture F;
    if (!TestTrue(TEXT("Canonical development fixture"), F.Initialize())) return false;
    auto Definition = F.Definition();
    FOGManifestationRouteNodeRecord Node;
    Node.ManifestationId = F.CopyA;
    Node.RouteId = FOGContentId(TEXT("fixture:route.training"));
    Node.NodeId = FOGContentId(TEXT("fixture:node.training"));
    Node.State = TEXT("completed");
    Node.bHasEnteredWorldTick = Node.bHasCompletedWorldTick = true;
    Node.EnteredWorldTick = 10;
    Node.CompletedWorldTick = 20;
    Node.StateJson = TEXT("{}");
    Definition.RequiredRoutes.Add({Node.RouteId, Node.NodeId, Node.State});
    if (!TestTrue(TEXT("Persist exact prerequisite"), F.Store.UpsertManifestationRouteNode(Node, F.Error))) return false;
    FOGCharacterDevelopmentService Service(F.Store);
    FOGCharacterDevelopmentPreview Quote;
    if (!TestTrue(TEXT("Preview canonical route requirement"), Service.Preview(F.Ruler, F.CopyA, Definition, Quote, F.Error)))
        return false;
    TestEqual(TEXT("Completion witnesses the earliest eligible action"), Quote.EarliestWorldTick, int64(20));
    const FOGEntityId Request = FOGEntityId::NewId();
    bool Already = false;
    TestFalse(TEXT("Current persisted state cannot authorize development before the prerequisite completes"),
        Service.Apply(F.Ruler, F.CopyA, Definition, Quote.ConfirmationToken, Request, 19, Already, F.Error));
    TestTrue(TEXT("Completion at the exact same tick qualifies without a new delay"),
        Service.Apply(F.Ruler, F.CopyA, Definition, Quote.ConfirmationToken, Request, 20, Already, F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCharacterDevelopmentTransactionTest,
    "OfflineGame.Progression.Development.OwnedAtomicIdempotentAndPersistent",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCharacterDevelopmentTransactionTest::RunTest(const FString& Parameters)
{
    FDevelopmentFixture F;
    if (!TestTrue(TEXT("Canonical development fixture"), F.Initialize())) return false;
    FOGCharacterDevelopmentService Service(F.Store);
    const auto D = F.Definition();
    FOGCharacterDevelopmentPreview Quote;
    if (!TestTrue(TEXT("Preview owned upgrade"), Service.Preview(F.Ruler, F.CopyA, D, Quote, F.Error))) return false;
    TestTrue(TEXT("Resources satisfy authored cost"), Quote.bCanApply);
    TestEqual(TEXT("Exact cost preview"), Quote.Costs[0].Balance, int64(500));
    if (!TestTrue(TEXT("Retag stored body to emulate a legacy mismatch"),
        F.Store.UpsertEntity(F.CopyA, TEXT("character"), 0, TEXT("{}"), F.Error))) return false;
    FOGCharacterDevelopmentPreview Mismatched;
    TestFalse(TEXT("Retained ownership alone cannot preview another physical entity kind"),
        Service.Preview(F.Ruler, F.CopyA, D, Mismatched, F.Error));
    bool InvalidApplied = false;
    TestFalse(TEXT("An older confirmation cannot spend resources on a mismatched physical entity"),
        Service.Apply(F.Ruler, F.CopyA, D, Quote.ConfirmationToken, FOGEntityId::NewId(), 1, InvalidApplied, F.Error));
    FOGCombatUnitState MismatchedCombat;
    MismatchedCombat.UnitEntityId = F.CopyA;
    MismatchedCombat.IdentityId = F.Identity;
    MismatchedCombat.SkillSet.CurrentForm = F.Version;
    TestFalse(TEXT("Retained development cannot contribute to a mismatched combat entity"),
        Service.ProjectCombatUnit(MismatchedCombat, F.Error));
    if (!TestTrue(TEXT("Restore actual canonical Manifestation kind"),
        F.Store.UpsertEntity(F.CopyA, TEXT("character_manifestation"), 0, TEXT("{}"), F.Error)) ||
        !TestTrue(TEXT("Review the restored exact body"), Service.Preview(F.Ruler, F.CopyA, D, Quote, F.Error)))
        return false;
    const FOGEntityId Request = FOGEntityId::NewId();
    bool Already = false;
    TestFalse(TEXT("Another ruler cannot spend the owner's resources"),
        Service.Apply(FOGEntityId::NewId(), F.CopyA, D, Quote.ConfirmationToken, Request, 1, Already, F.Error));
    TestTrue(TEXT("Confirm commits development"), Service.Apply(F.Ruler, F.CopyA, D, Quote.ConfirmationToken, Request, 1, Already, F.Error));
    TestFalse(TEXT("First application is new"), Already);
    TestTrue(TEXT("Same request is idempotent"), Service.Apply(F.Ruler, F.CopyA, D, Quote.ConfirmationToken, Request, 1, Already, F.Error));
    TestTrue(TEXT("Retry returns existing receipt"), Already);
    bool Found = false;
    int64 Balance = 0;
    F.Store.TryReadResourceBalance(F.Ruler, F.Resource, Found, Balance, F.Error);
    TestEqual(TEXT("Resource charged exactly once"), Balance, int64(400));
    FOGCharacterManifestationRecord M;
    F.Store.TryReadCharacterManifestation(F.CopyA, Found, M, F.Error);
    TestEqual(TEXT("Level actually advances"), M.Level, 2);
    TestEqual(TEXT("Rarity actually advances"), M.CurrentRarity, FName(TEXT("SSR")));
    F.Store.TryReadCharacterManifestation(F.CopyB, Found, M, F.Error);
    TestEqual(TEXT("Independent duplicate keeps its level"), M.Level, 1);
    TestEqual(TEXT("Independent duplicate keeps its rarity"), M.CurrentRarity, FName(TEXT("SR")));
    FOGCombatUnitState Unit;
    Unit.UnitEntityId = F.CopyA;
    Unit.IdentityId = F.Identity;
    Unit.SkillSet.CurrentForm = F.Version;
    Unit.Stats.Attack = FOGLargeNumber::FromInt64(100);
    Unit.Stats.MaxHp = FOGLargeNumber::FromInt64(1000);
    Unit.CurrentHp = FOGLargeNumber::FromInt64(600);
    TestTrue(TEXT("World/turn stat projection"), Service.ProjectCombatUnit(Unit, F.Error));
    TestTrue(TEXT("Earned attack affects actual combat stats"), Unit.Stats.Attack == FOGLargeNumber::FromInt64(150));
    TestTrue(TEXT("Earned Max HP affects actual combat capacity"), Unit.Stats.MaxHp == FOGLargeNumber::FromInt64(1200));
    TestTrue(TEXT("Upgrade projection does not heal wounds"), Unit.CurrentHp == FOGLargeNumber::FromInt64(600));
    TestTrue(TEXT("Refresh is valid"), Service.ProjectCombatUnit(Unit, F.Error));
    TestTrue(TEXT("Refresh does not stack bonuses"), Unit.Stats.Attack == FOGLargeNumber::FromInt64(150));
    Unit.CurrentHp = FOGLargeNumber::FromInt64(1400);
    TestTrue(TEXT("Refresh authored overflow HP"), Service.ProjectCombatUnit(Unit, F.Error));
    TestTrue(TEXT("Development preserves overflow HP"), Unit.CurrentHp == FOGLargeNumber::FromInt64(1400));
    Unit.Stats.Attack = FOGLargeNumber::FromInt64(300);
    Unit.bHasDevelopmentStatProjection = false; // fresh content/equipment result
    TestTrue(TEXT("Project fresh equipment build"), Service.ProjectCombatUnit(Unit, F.Error));
    TestTrue(TEXT("Fresh equipment is retained with earned grants"), Unit.Stats.Attack == FOGLargeNumber::FromInt64(350));
    F.Store.Close();
    if (!TestTrue(TEXT("Reopen real canonical save"), F.Store.Open(FPaths::Combine(F.Directory, TEXT("world.sqlite")), F.Error))) return false;
    FOGCombatStats Reloaded;
    Reloaded.Attack = FOGLargeNumber::FromInt64(100);
    TestTrue(TEXT("Persisted grants restore after restart"), FOGCharacterDevelopmentService(F.Store).ApplyEarnedStats(F.CopyA, Reloaded, F.Error));
    TestTrue(TEXT("Restored strength is identical"), Reloaded.Attack == FOGLargeNumber::FromInt64(150));
    // Earn a large grant and then a separately authored small grant; the
    // display projection may coincide but the actual earned state must differ.
    auto Large=F.Definition(); Large.DevelopmentId=FOGContentId(TEXT("fixture:development.large"));
    Large.StatGrants.Reset(); Large.StatGrants.Add(TEXT("attack"),FOGLargeNumber(1,40));
    Large.Costs.Reset(); Large.RequiredRarity=TEXT("SSR"); Large.ResultRarity=TEXT("SSR");
    Large.ResultLevel=3;
    if (!Service.Preview(F.Ruler,F.CopyA,Large,Quote,F.Error) || !Quote.bCanApply ||
        !Service.Apply(F.Ruler,F.CopyA,Large,Quote.ConfirmationToken,FOGEntityId::NewId(),2,Already,F.Error))
    { AddError(F.Error); return false; }
    auto Small=Large; Small.DevelopmentId=FOGContentId(TEXT("fixture:development.small"));
    Small.StatGrants[TEXT("attack")]=FOGLargeNumber::FromInt64(1); Small.ResultLevel=4;
    if (!Service.Preview(F.Ruler,F.CopyA,Small,Quote,F.Error) || !Quote.bCanApply ||
        !Service.Apply(F.Ruler,F.CopyA,Small,Quote.ConfirmationToken,FOGEntityId::NewId(),3,Already,F.Error))
    { AddError(F.Error); return false; }
    F.Store.Close();
    if (!F.Store.Open(FPaths::Combine(F.Directory,TEXT("world.sqlite")),F.Error)) return false;
    TMap<FName,FOGLargeNumber> Exact;
    if (!Service.ReadEarnedStats(F.CopyA,Exact,F.Error)) return false;
    FOGLargeNumber Difference;
    TestTrue(TEXT("Earned state retains every grant below display resolution across cold reload"),
        FOGLargeNumber::TrySubtract(Exact.FindRef(TEXT("attack")),FOGLargeNumber(1,40),Difference) &&
        Difference==FOGLargeNumber::FromInt64(51));
    FOGLargeNumber Whole;
    int32 Integer=0;
    if (!FOGLargeNumber::TryAccumulate(FOGLargeNumber::FromInt64(1000000000),FOGLargeNumber::FromInt64(1),Whole)) return false;
    TestTrue(TEXT("Integral stat conversion retains the exact low digit"),Whole.TryToInt32Exact(Integer) && Integer==1000000001);
    TestFalse(TEXT("Fractional value cannot become an integer stat"),FOGLargeNumber(1,-1).TryToInt32Exact(Integer));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCharacterDevelopmentStaleAndProofTest,
    "OfflineGame.Progression.Development.StaleQuotesAndCanonicalProofs",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCharacterDevelopmentStaleAndProofTest::RunTest(const FString& Parameters)
{
    FDevelopmentFixture F;
    if (!TestTrue(TEXT("Canonical fixture"), F.Initialize())) return false;
    auto D = F.Definition();
    FOGCharacterDevelopmentService Service(F.Store);
    FOGCharacterDevelopmentPreview Quote;
    TestTrue(TEXT("Preview before wallet change"), Service.Preview(F.Ruler, F.CopyA, D, Quote, F.Error));
    F.Store.SetResourceBalance(F.Ruler, F.Resource, 450, F.Error);
    bool Already = false;
    TestFalse(TEXT("Changed balance requires renewed confirmation"), Service.Apply(F.Ruler, F.CopyA, D,
        Quote.ConfirmationToken, FOGEntityId::NewId(), 1, Already, F.Error));
    bool Found = false;
    int64 Balance = 0;
    F.Store.TryReadResourceBalance(F.Ruler, F.Resource, Found, Balance, F.Error);
    TestEqual(TEXT("Rejected quote consumes nothing"), Balance, int64(450));
    FOGDevelopmentFactRequirement Proof;
    Proof.FactKey = TEXT("fixture.victory_recorded");
    Proof.DisplayName = TEXT("Recorded victory required");
    D.RequiredFacts.Add(Proof);
    TestTrue(TEXT("Project unmet proof"), Service.Preview(F.Ruler, F.CopyA, D, Quote, F.Error));
    TestFalse(TEXT("No invented feat from UI"), Quote.bCanApply);
    FOGKnowledgeFactRecord Rumor;
    Rumor.OwnerEntityId = F.Ruler;
    Rumor.SubjectEntityId = F.CopyA;
    Rumor.FactKey = Proof.FactKey;
    Rumor.ValueJson = TEXT("{\"victory\":true}");
    F.Store.UpsertKnowledgeFact(Rumor, F.Error);
    Service.Preview(F.Ruler, F.CopyA, D, Quote, F.Error);
    TestFalse(TEXT("Belief cannot substitute for physical proof"), Quote.bCanApply);
    FOGWorldEvent Victory;
    Victory.EventId = FOGEntityId::NewId();
    Victory.PrimaryEntity = F.CopyA;
    Victory.EventType = Proof.FactKey;
    Victory.WorldTick = 1;
    Victory.PayloadJson = TEXT("{}");
    F.Store.AppendWorldEvent(Victory, F.Error);
    TestTrue(TEXT("Read real proof"), Service.Preview(F.Ruler, F.CopyA, D, Quote, F.Error));
    TestTrue(TEXT("Canonical victory unlocks authored choice"), Quote.bCanApply);
    auto Changed = D;
    Changed.StatGrants[TEXT("attack")] = FOGLargeNumber::FromInt64(90);
    TestFalse(TEXT("Content changed after review is rejected"), Service.Apply(F.Ruler, F.CopyA, Changed,
        Quote.ConfirmationToken, FOGEntityId::NewId(), 2, Already, F.Error));
    FOGEntityRankStateRecord Rank;
    Rank.EntityId = F.CopyA;
    Rank.AttainedRankId = FOGContentId(TEXT("fixture:rank.test"));
    Rank.PeakRankId = Rank.AttainedRankId;
    TestTrue(TEXT("Record created after quote"), F.Store.UpsertEntityRankState(Rank, F.Error));
    TestFalse(TEXT("New rank record invalidates quote"), Service.Apply(F.Ruler, F.CopyA, D,
        Quote.ConfirmationToken, FOGEntityId::NewId(), 2, Already, F.Error));
    Service.Preview(F.Ruler, F.CopyA, D, Quote, F.Error);
    Rank.AttainedLevel = 3;
    Rank.PeakLevel = 3;
    Rank.UpdatedWorldTick = 2;
    F.Store.UpsertEntityRankState(Rank, F.Error);
    TestFalse(TEXT("Changed rank state invalidates quote"), Service.Apply(F.Ruler, F.CopyA, D,
        Quote.ConfirmationToken, FOGEntityId::NewId(), 3, Already, F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDevelopmentAcquisitionAndProofChronologyTest,
    "OfflineGame.Progression.Development.AcquisitionAndProofChronology",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDevelopmentAcquisitionAndProofChronologyTest::RunTest(const FString&)
{
    FDevelopmentFixture F;
    if (!TestTrue(TEXT("Persist owned copies at their actual acquisition tick"), F.Initialize(10)))
    { AddError(F.Error); return false; }
    FOGCharacterDevelopmentService Service(F.Store);
    auto Definition = F.Definition();
    FOGCharacterDevelopmentPreview Quote;
    if (!Service.Preview(F.Ruler, F.CopyA, Definition, Quote, F.Error) || !Quote.bCanApply)
    { AddError(F.Error); return false; }

    bool Already = false;
    TestFalse(TEXT("Reject a first development predating the copy"),
        Service.Apply(F.Ruler, F.CopyA, Definition, Quote.ConfirmationToken,
            FOGEntityId::NewId(), 9, Already, F.Error));
    FOGDevelopmentFactRequirement Required;
    Required.FactKey = TEXT("fixture.development_chronology.proof");
    Required.DisplayName = TEXT("Proof with independent chronology");
    Definition.RequiredFacts.Add(Required);
    FOGWorldEvent Proof;
    Proof.EventId = FOGEntityId::NewId();
    Proof.PrimaryEntity = F.CopyA;
    Proof.EventType = Required.FactKey;
    Proof.WorldTick = 15;
    Proof.PayloadJson = TEXT("{}");
    if (!F.Store.AppendWorldEvent(Proof, F.Error) ||
        !Service.Preview(F.Ruler, F.CopyA, Definition, Quote, F.Error) || !Quote.bCanApply)
    { AddError(F.Error); return false; }
    const FOGEntityId Request = FOGEntityId::NewId();
    TestFalse(TEXT("A real proof still cannot authorize an earlier action"),
        Service.Apply(F.Ruler, F.CopyA, Definition, Quote.ConfirmationToken,
            Request, 14, Already, F.Error));

    bool Found = false;
    int64 Balance = 0;
    TestTrue(TEXT("Read retained balance after rejected actions"),
        F.Store.TryReadResourceBalance(F.Ruler, F.Resource, Found, Balance, F.Error) && Found);
    TestEqual(TEXT("Rejected chronology leaves resources untouched"), Balance, int64(500));
    TestTrue(TEXT("Commit at the exact proof tick"),
        Service.Apply(F.Ruler, F.CopyA, Definition, Quote.ConfirmationToken,
            Request, 15, Already, F.Error));
    TestFalse(TEXT("A rejected earlier tick did not create an action receipt"), Already);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDevelopmentVitalityTransactionTest,
    "OfflineGame.Progression.Development.DurableCapacityWithoutHealing",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDevelopmentVitalityTransactionTest::RunTest(const FString&)
{
    FDevelopmentFixture F; if (!F.Initialize()) { AddError(F.Error); return false; }
    const auto Identity=F.Identity,Version=F.Version;
    if (!TestTrue(TEXT("Register exact disposable authored base"),
        UOGCharacterGameplayDefinition::RegisterNativeKitProvider(Identity,Version,
            [Version](FOGResolvedSkillSet& Kit,FString&){Kit.CurrentForm=Version; return true;},
            [](FOGCombatStats& Stats,FString&){Stats.MaxHp=FOGLargeNumber::FromInt64(1000); Stats.Speed=10; return true;}))) return false;
    struct FGuard
    {
        FOGContentId I,V;
        ~FGuard(){UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(I,V);}
    } Guard{Identity,Version};
    FOGTurnBattleState State; State.BattleId=FOGEntityId::NewId(); State.Status=EOGTurnBattleStatus::Running;
    FOGCombatUnitState Unit; Unit.UnitEntityId=F.CopyA; Unit.IdentityId=Identity; Unit.SkillSet.CurrentForm=Version;
    Unit.Stats.MaxHp=FOGLargeNumber::FromInt64(1000); Unit.CurrentHp=FOGLargeNumber::FromInt64(600);
    Unit.Presence=EOGCombatPresence::Active; State.Units.Add(Unit);
    FOGWorldEvent Opening;
    if (!FOGCombatActionJournal::BuildEncounterStartedEvent(State,State,{},F.Ruler,1,Opening,F.Error) ||
        !F.Store.BeginTransaction(F.Error)) { AddError(F.Error); return false; }
    FOGCombatVitalityService Vitality(F.Store);
    if (!F.Store.AppendWorldEvent(Opening,F.Error) || !Vitality.Commit(State,State,F.Ruler,Opening,F.Error) ||
        !F.Store.CommitTransaction(F.Error))
    { FString R; F.Store.RollbackTransaction(R); AddError(F.Error); return false; }
    FOGCharacterDevelopmentService Development(F.Store);
    FOGCharacterDevelopmentPreview Quote; const auto Definition=F.Definition(); bool Already=false;
    if (!Development.Preview(F.Ruler,F.CopyA,Definition,Quote,F.Error)) { AddError(F.Error); return false; }
    const auto Id=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Commit progression and normal-health capacity together"),
        Development.Apply(F.Ruler,F.CopyA,Definition,Quote.ConfirmationToken,Id,2,Already,F.Error))) return false;
    bool Found=false; FOGStoredCombatVitality Saved;
    TestTrue(TEXT("New durable capacity is exact and wounds are not healed"),
        Vitality.Read(F.CopyA,Found,Saved,F.Error)&&Found&&Saved.CurrentHp==FOGLargeNumber::FromInt64(600)&&
        Saved.MaximumHpAtCommit==FOGLargeNumber::FromInt64(1200)&&Saved.ReceiptId==Id);
    TestTrue(TEXT("Receipt replay acknowledges same atomic result"),
        Development.Apply(F.Ruler,F.CopyA,Definition,Quote.ConfirmationToken,Id,2,Already,F.Error)&&Already);

    // Extend an existing Grand through the actual Convergence transaction.
    // The test fixture marks this already-existing body as Grand; the earlier
    // progression regression covers creation and historical source retirement.
    if (!F.Store.SetManifestationLifecycle(F.CopyA,TEXT("grand"),F.Error)) return false;
    FOGManifestationReinforcementRecord Source;
    Source.ManifestationId=F.CopyB; Source.ReinforcementState=TEXT("max_reinforced");
    Source.bMaxReinforced=true; Source.UpdatedWorldTick=3;
    if (!F.Store.UpsertManifestationReinforcement(Source,F.Error)) return false;
    FOGCharacterManifestationRecord Grand;
    if (!F.Store.TryReadCharacterManifestation(F.CopyA,Found,Grand,F.Error)||!Found) return false;
    const auto NextVersion=FOGContentId(TEXT("fixture:character.development.grand_version"));
    Grand.ActiveVersionId=NextVersion;
    FOGGrandConvergenceService Convergence(F.Store);
    FOGEntityId ConvergenceId;
    const auto Rule=FOGContentId(TEXT("fixture:convergence.rule"));
    TestFalse(TEXT("Unknown synthesized Version rolls back the entire Grand extension"),
        Convergence.PerformConvergence(Grand,{F.CopyB},{},Rule,3,TEXT("{}"),ConvergenceId,F.Error));
    FOGCharacterManifestationRecord Before;
    TestTrue(TEXT("Source remains live after failed synthesis"),
        F.Store.TryReadCharacterManifestation(F.CopyB,Found,Before,F.Error)&&Found&&Before.IsLiveLifecycle());
    TestTrue(TEXT("Old health and Version remain after failed synthesis"),
        Vitality.Read(F.CopyA,Found,Saved,F.Error)&&Found&&Saved.VersionId==Version&&Saved.ReceiptId==Id);
    if (!TestTrue(TEXT("Publish exact synthesized base"),
        UOGCharacterGameplayDefinition::RegisterNativeKitProvider(Identity,NextVersion,
            [NextVersion](FOGResolvedSkillSet& Kit,FString&){Kit.CurrentForm=NextVersion; return true;},
            [](FOGCombatStats& Stats,FString&){Stats.MaxHp=FOGLargeNumber::FromInt64(300); Stats.Speed=10; return true;}))) return false;
    FGuard NextGuard{Identity,NextVersion};
    if (!TestTrue(TEXT("Grand extension commits with exact new Version and ordinary HP"),
        Convergence.PerformConvergence(Grand,{F.CopyB},{},Rule,3,TEXT("{}"),ConvergenceId,F.Error))) return false;
    TestTrue(TEXT("Grand extension preserves wounds and clamps to the actual new capacity"),
        Vitality.Read(F.CopyA,Found,Saved,F.Error)&&Found&&Saved.VersionId==NextVersion&&
        Saved.CurrentHp==FOGLargeNumber::FromInt64(500)&&Saved.MaximumHpAtCommit==FOGLargeNumber::FromInt64(500));
    TestTrue(TEXT("Retired source remains historical"),
        F.Store.TryReadCharacterManifestation(F.CopyB,Found,Before,F.Error)&&Found&&!Before.IsLiveLifecycle());
    return true;
}

#endif
