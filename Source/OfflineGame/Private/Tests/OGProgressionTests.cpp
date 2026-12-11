#include "Persistence/OGSQLiteWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGClassRecognitionService.h"
#include "Progression/OGFactorService.h"
#include "Progression/OGGrandConvergenceService.h"
#include "World/OGInventoryEquipmentService.h"
#include "Progression/OGGrandConvergenceDefinition.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGCharacterConstitution.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "UObject/Package.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "Combat/OGTurnFormationPresets.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Progression/OGHigherOrderProgressionService.h"
#include "Progression/OGRankService.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
FString MakeProgressionTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(
            EGuidFormats::Digits));
}

bool PersistProgressionEntity(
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

bool PersistManifestation(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& ManifestationId,
    const FOGEntityId& RulerId,
    const FOGContentId& IdentityId,
    const FOGContentId& VersionId,
    int32 AcquisitionOrdinal,
    FName CurrentRarity,
    FString& Error)
{
    FOGCharacterManifestationRecord Manifestation;
    Manifestation.ManifestationId =
        ManifestationId;
    Manifestation.OwningRulerId =
        RulerId;
    Manifestation.IdentityId =
        IdentityId;
    Manifestation.ActiveVersionId =
        VersionId;
    Manifestation.Level = 1;
    Manifestation.CurrentRarity =
        CurrentRarity;
    Manifestation.AcquisitionWorldTick =
        10 + AcquisitionOrdinal;
    Manifestation.AcquisitionOrdinal =
        AcquisitionOrdinal;
    Manifestation.LifecycleState =
        FName(TEXT("active"));

    return Store.UpsertCharacterManifestation(
        Manifestation,
        Manifestation.AcquisitionWorldTick,
        Error);
}

bool SetMaxReinforced(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& ManifestationId,
    int64 WorldTick,
    FString& Error)
{
    FOGManifestationReinforcementRecord State;
    State.ManifestationId =
        ManifestationId;
    State.ReinforcementState =
        FName(TEXT("max_reinforced"));
    State.bMaxReinforced = true;
    State.UpdatedWorldTick =
        WorldTick;
    State.StateJson =
        TEXT("{\"validated\":true}");

    return Store.UpsertManifestationReinforcement(
        State,
        Error);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGRulerAuthoredTechniqueObservationTest,
    "OfflineGame.Progression.RulerCommand.ExactTechniqueObservation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOGRulerAuthoredTechniqueObservationTest::RunTest(const FString&)
{
    const FString Root=MakeProgressionTestDirectory();
    IFileManager::Get().MakeDirectory(*Root,true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Root,false,true); };
    FString Error;
    const FOGEntityId Owner=FOGEntityId::NewId(), Other=FOGEntityId::NewId();
    if (!Store.Open(Root/TEXT("world.sqlite"),Error) || !PersistProgressionEntity(Store,Owner,TEXT("ruler"),Error) ||
        !PersistProgressionEntity(Store,Other,TEXT("ruler"),Error)) return false;
    FOGEntitySkillRecord Skill; Skill.OwnerEntityId=Owner;
    Skill.SkillId=FOGContentId(TEXT("test:skill.ruler_command")); Skill.LearnedWorldTick=10;
    FOGSkillProvenanceRecord Proof; Proof.OwnerEntityId=Owner; Proof.SkillId=Skill.SkillId;
    Proof.SourceKind=TEXT("authored_lesson"); Proof.SourceContentOrEntityId=TEXT("test:lesson.ruler_command");
    Proof.SourceWorldTick=10;
    FOGCharacterProgressionService Progression(Store);
    if (!Progression.LearnSkill(Skill,{Proof},Error)) return false;
    Skill.CurrentState=TEXT("sealed"); Proof.SourceContentOrEntityId=TEXT("test:lesson.ruler_command_seal"); Proof.SourceWorldTick=11;
    if (!Progression.LearnSkill(Skill,{Proof},Error)) return false;
    Skill.CurrentState=TEXT("learned"); Proof.SourceContentOrEntityId=TEXT("test:lesson.ruler_command_restore"); Proof.SourceWorldTick=12;
    if (!Progression.LearnSkill(Skill,{Proof},Error)) return false;
    TStrongObjectPtr<UOGRulerTurnCommand> Command(NewObject<UOGRulerTurnCommand>());
    Command->RequiredRulerSkill=Skill.SkillId; Command->RequiredSkillState=TEXT("learned");
    bool Known=false;
    TestFalse(TEXT("Current restored state cannot pass an earlier command deadline"),
        Command->IsKnownTo(Store,Owner,11,Known,Error));
    TestFalse(TEXT("Earlier command did not obtain knowledge"),Known);
    TestTrue(TEXT("Exact restoration tick admits this command for its real Ruler"),
        Command->IsKnownTo(Store,Owner,12,Known,Error) && Known);
    TestTrue(TEXT("Another Ruler cannot borrow the observed technique"),
        Command->IsKnownTo(Store,Other,12,Known,Error) && !Known);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGRankAndFactorPersistenceTest,
    "OfflineGame.Progression.RankAndFactors.DataDrivenAndAllFactorsRemainCausal",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGRankAndFactorPersistenceTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeProgressionTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("rank_factor.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open schema-14 database"),
        Store.Open(
            DatabasePath,
            Error));
    TestEqual(
        TEXT("Schema version is current"),
        Store.GetSchemaVersion(
            Error),
        FOGSQLiteWorldStore::LatestSchemaVersion());

    const FOGEntityId OwnerId =
        FOGEntityId::NewId();
    TestTrue(
        TEXT("Persist progression owner"),
        PersistProgressionEntity(
            Store,
            OwnerId,
            FName(TEXT("protagonist")),
            Error));

    FOGRankService RankService(
        Store);

    FOGEntityRankStateRecord Rank;
    Rank.EntityId =
        OwnerId;
    Rank.AttainedRankId =
        FOGContentId(
            TEXT("core:rank.saint"));
    Rank.AttainedLevel = 72;
    Rank.EffectiveRankId =
        FOGContentId(
            TEXT("core:rank.sage"));
    Rank.EffectiveLevel = 88;
    Rank.PeakRankId =
        FOGContentId(
            TEXT("core:rank.saint"));
    Rank.PeakLevel = 72;
    Rank.UpdatedWorldTick = 100;

    TestTrue(
        TEXT("Persist data-driven attained/effective Rank"),
        RankService.SetRankState(
            Rank,
            Error));

    bool bRankFound = false;
    FOGResolvedRankProjection ResolvedRank;
    TestTrue(
        TEXT("Resolve current effective Rank"),
        RankService.ResolveEffectiveRank(
            OwnerId,
            bRankFound,
            ResolvedRank,
            Error));
    TestTrue(
        TEXT("Rank state exists"),
        bRankFound);
    TestTrue(
        TEXT("Effective override is used"),
        ResolvedRank.bUsingEffectiveOverride);
    TestTrue(
        TEXT("Rank identity remains a content ID"),
        ResolvedRank.RankId ==
            FOGContentId(
                TEXT("core:rank.sage")));
    TestEqual(
        TEXT("Effective Level is preserved"),
        ResolvedRank.Level,
        88);

    FOGFactorService FactorService(
        Store);

    FOGFactorInstanceRecord Dragon;
    Dragon.FactorInstanceId =
        FOGEntityId::NewId();
    Dragon.OwnerEntityId =
        OwnerId;
    Dragon.FactorId =
        FOGContentId(
            TEXT("test:factor.dragon"));
    Dragon.AcquiredWorldTick = 110;
    Dragon.PurityBps = 8000;
    Dragon.MaturityBps = 3500;
    Dragon.CompletenessBps = 10000;
    Dragon.ExpressionWeightBps = 9000;

    FOGFactorInstanceRecord Collision = Dragon;
    Collision.FactorInstanceId = OwnerId;
    TestFalse(TEXT("Factor acquisition cannot replace its own canonical owner entity"),
        FactorService.AcquireFactor(Collision,{},Error));
    TestTrue(TEXT("A typed collision reports the unrelated entity"),
        Error.Contains(TEXT("unrelated canonical entity")));

    TestTrue(
        TEXT("Acquire first Factor"),
        FactorService.AcquireFactor(
            Dragon,
            {},
            Error));

    FOGFactorInstanceRecord Spatial;
    Spatial.FactorInstanceId =
        FOGEntityId::NewId();
    Spatial.OwnerEntityId =
        OwnerId;
    Spatial.FactorId =
        FOGContentId(
            TEXT("test:factor.spatial"));
    Spatial.AcquiredWorldTick = 120;
    Spatial.PurityBps = 6000;
    Spatial.MaturityBps = 2000;
    Spatial.CompletenessBps = 7500;
    Spatial.ExpressionWeightBps = 1000;

    TestTrue(
        TEXT("Acquire second Factor"),
        FactorService.AcquireFactor(
            Spatial,
            {},
            Error));

    FOGFactorInstanceRecord Hybrid;
    Hybrid.FactorInstanceId =
        FOGEntityId::NewId();
    Hybrid.OwnerEntityId =
        OwnerId;
    Hybrid.SourceEntityId = OwnerId;
    Hybrid.FactorId =
        FOGContentId(
            TEXT("test:factor.draconic_spatial"));
    Hybrid.AcquiredWorldTick = 130;
    Hybrid.PurityBps = 7000;
    Hybrid.MaturityBps = 1000;
    Hybrid.CompletenessBps = 9000;
    Hybrid.ExpressionWeightBps = 5000;

    FOGFactorLineageRecord ParentA;
    ParentA.ParentFactorInstanceId =
        Dragon.FactorInstanceId;
    ParentA.RelationKind =
        FName(TEXT("synthesis_parent"));
    ParentA.Ordinal = 0;

    FOGFactorLineageRecord ParentB;
    ParentB.ParentFactorInstanceId =
        Spatial.FactorInstanceId;
    ParentB.RelationKind =
        FName(TEXT("synthesis_parent"));
    ParentB.Ordinal = 1;

    TestTrue(
        TEXT("Acquire synthesized Factor with parent provenance"),
        FactorService.AcquireFactor(
            Hybrid,
            {ParentA, ParentB},
            Error));

    TArray<FOGWorldEvent> AcquisitionReceipts;
    TestTrue(TEXT("Read exact acquired Factor's canonical receipt"),
        Store.ListWorldEvents(Hybrid.FactorInstanceId, FName(TEXT("factor.acquired")),
            true, 10, AcquisitionReceipts, Error));
    TestEqual(TEXT("Exactly one original acquisition receipt"), AcquisitionReceipts.Num(), 1);
    if (!AcquisitionReceipts.IsEmpty())
    {
        TSharedPtr<FJsonObject> Receipt;
        if (TestTrue(TEXT("Receipt is a structured object"), FJsonSerializer::Deserialize(
            TJsonReaderFactory<>::Create(AcquisitionReceipts[0].PayloadJson), Receipt) && Receipt.IsValid()))
        {
            FString SourceId;
            TestTrue(TEXT("Receipt retains the source entity"),
                Receipt->TryGetStringField(TEXT("source_entity_id"), SourceId) &&
                SourceId == Hybrid.SourceEntityId.ToString());
            const TSharedPtr<FJsonObject>* Quality = nullptr;
            double Purity = 0;
            TestTrue(TEXT("Receipt retains exact initial potency"),
                Receipt->TryGetObjectField(TEXT("initial_quality"), Quality) && Quality && Quality->IsValid() &&
                (*Quality)->TryGetNumberField(TEXT("purity_bps"), Purity) &&
                Purity == Hybrid.PurityBps);
            const TArray<TSharedPtr<FJsonValue>>* Parents = nullptr;
            const bool bHasParents = Receipt->TryGetArrayField(TEXT("parents"), Parents) && Parents && Parents->Num() == 2;
            auto CapturesParent = [&](int32 Index, const FOGEntityId& Id)
            {
                if (!bHasParents || !(*Parents)[Index] || (*Parents)[Index]->Type != EJson::Object) return false;
                const auto Parent = (*Parents)[Index]->AsObject();
                FString Recorded;
                return Parent.IsValid() && Parent->TryGetStringField(TEXT("parent_factor_instance_id"), Recorded) &&
                    Recorded == Id.ToString();
            };
            TestTrue(TEXT("Receipt retains exact acquisition ancestry"),
                CapturesParent(0, Dragon.FactorInstanceId) && CapturesParent(1, Spatial.FactorInstanceId));
        }
    }

    FOGFactorInstanceRecord SelfDerived = Dragon;
    SelfDerived.FactorInstanceId = FOGEntityId::NewId();
    FOGFactorLineageRecord CyclicEdge;
    CyclicEdge.ChildFactorInstanceId = SelfDerived.FactorInstanceId;
    CyclicEdge.ParentFactorInstanceId = SelfDerived.FactorInstanceId;
    CyclicEdge.RelationKind = FName(TEXT("synthesis_parent"));
    TestFalse(TEXT("Acquisition refuses a self-ancestry cycle"),
        FactorService.AcquireFactor(SelfDerived, {CyclicEdge}, Error));
    bool bSelfDerivedFound = false;
    FOGFactorInstanceRecord RejectedFactor;
    TestTrue(TEXT("Failed lineage rolls back the newly staged Factor itself"),
        Store.TryReadFactorInstance(SelfDerived.FactorInstanceId,bSelfDerivedFound,RejectedFactor,Error) &&
        !bSelfDerivedFound);
    TestFalse(TEXT("Reject replay of existing Factor acquisition"),
        FactorService.AcquireFactor(Hybrid, {ParentA, ParentB}, Error));

    TestTrue(
        TEXT("Expression emphasis may be reduced to zero"),
        FactorService.SetExpressionWeight(
            Spatial.FactorInstanceId,
            0,
            140,
            Error));

    TestFalse(TEXT("Reject a stale expression update after the committed change"),
        FactorService.SetExpressionWeight(Spatial.FactorInstanceId, 7000, 139, Error));
    TestFalse(TEXT("Reject expression changes before acquisition"),
        FactorService.SetExpressionWeight(Dragon.FactorInstanceId, 7000, 109, Error));
    TArray<FOGWorldEvent> ExpressionEvents;
    TestTrue(TEXT("Read canonical expression receipt"),
        Store.ListWorldEvents(Spatial.FactorInstanceId, FName(TEXT("factor.expression_changed")),
            false, 10, ExpressionEvents, Error));
    TestEqual(TEXT("Only committed expression changes create receipts"), ExpressionEvents.Num(), 1);
    if (!ExpressionEvents.IsEmpty())
        TestEqual(TEXT("Expression receipt uses actual causal tick"), ExpressionEvents[0].WorldTick, int64(140));

    FOGFactorInstanceRecord Rewritten = Dragon;
    Rewritten.AcquiredWorldTick = 111;
    TestFalse(TEXT("Reject rewriting acquisition tick"),
        FactorService.AcquireFactor(Rewritten, {}, Error));

    TArray<FOGFactorInstanceRecord> OwnedFactors;
    TestTrue(
        TEXT("List all owned Factors"),
        FactorService.ListOwnedFactors(
            OwnerId,
            OwnedFactors,
            Error));
    TestEqual(
        TEXT("Zero expression does not unequip or delete a Factor"),
        OwnedFactors.Num(),
        3);

    bool bSpatialStillPresent = false;
    for (const FOGFactorInstanceRecord& Factor :
         OwnedFactors)
    {
        if (Factor.FactorInstanceId ==
            Spatial.FactorInstanceId)
        {
            bSpatialStillPresent = true;
            TestEqual(
                TEXT("Spatial Factor keeps zero emphasis only"),
                Factor.ExpressionWeightBps,
                0);
        }
    }
    TestTrue(
        TEXT("Spatial Factor remains causal/persistent"),
        bSpatialStillPresent);

    TArray<FOGFactorLineageRecord> Lineage;
    TestTrue(
        TEXT("Read synthesized Factor lineage"),
        Store.ListFactorLineageForChild(
            Hybrid.FactorInstanceId,
            Lineage,
            Error));
    TestEqual(
        TEXT("Both parent Factors remain in lineage"),
        Lineage.Num(),
        2);

    const FOGEntityId CopyId = FOGEntityId::NewId();
    TestTrue(TEXT("Persist owned Factor lifecycle fixture"), PersistManifestation(
        Store, CopyId, OwnerId, FOGContentId(TEXT("test:identity.factor_owner")),
        FOGContentId(TEXT("test:version.factor_owner")), 1, FName(TEXT("MR")), Error));
    FOGFactorInstanceRecord CopyFactor = Dragon;
    CopyFactor.FactorInstanceId = FOGEntityId::NewId();
    CopyFactor.OwnerEntityId = CopyId;
    CopyFactor.AcquiredWorldTick = 10;
    TestFalse(TEXT("Reject acquiring a Factor for a not-yet-acquired Manifestation"),
        FactorService.AcquireFactor(CopyFactor, {}, Error));
    CopyFactor.AcquiredWorldTick = 11;
    TestTrue(TEXT("A live Manifestation may acquire a Factor at its acquisition tick"),
        FactorService.AcquireFactor(CopyFactor, {}, Error));
    TestTrue(TEXT("Retire the source Manifestation without removing its Factor history"),
        Store.SetManifestationLifecycle(CopyId, FName(TEXT("archived")), Error));
    TestFalse(TEXT("A retired source cannot change historical Factor expression"),
        FactorService.SetExpressionWeight(CopyFactor.FactorInstanceId, 1000, 20, Error));
    FOGFactorInstanceRecord LaterCopyFactor = CopyFactor;
    LaterCopyFactor.FactorInstanceId = FOGEntityId::NewId();
    LaterCopyFactor.AcquiredWorldTick = 20;
    TestFalse(TEXT("A retired source cannot acquire another Factor"),
        FactorService.AcquireFactor(LaterCopyFactor, {}, Error));
    TArray<FOGFactorInstanceRecord> RetainedFactors;
    TestTrue(TEXT("Retired source retains historical Factors"),
        FactorService.ListOwnedFactors(CopyId, RetainedFactors, Error));
    TestEqual(TEXT("No new Factor written to retired source"), RetainedFactors.Num(), 1);
    if (!RetainedFactors.IsEmpty())
        TestEqual(TEXT("Retired source keeps previous expression"),
            RetainedFactors[0].ExpressionWeightBps, CopyFactor.ExpressionWeightBps);

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGClassCrownGrandSeatTest,
    "OfflineGame.Progression.Classes.CrownIsNonUniqueGrandSeatIsUnique",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGClassCrownGrandSeatTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeProgressionTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("classes.db"));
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

    const FOGEntityId FirstBearer =
        FOGEntityId::NewId();
    const FOGEntityId SecondBearer =
        FOGEntityId::NewId();
    const FOGContentId SwordClass(
        TEXT("test:class.swordmaster"));

    TestTrue(
        TEXT("Persist first candidate"),
        PersistProgressionEntity(
            Store,
            FirstBearer,
            FName(TEXT("character")),
            Error));
    TestTrue(
        TEXT("Persist second candidate"),
        PersistProgressionEntity(
            Store,
            SecondBearer,
            FName(TEXT("character")),
            Error));

    FOGClassRecognitionService Service(
        Store);

    FOGEntityClassRecord FirstCrown;
    FirstCrown.OwnerEntityId =
        FirstBearer;
    FirstCrown.ClassId =
        SwordClass;
    FirstCrown.AttainedTier =
        FName(TEXT("crown"));
    FirstCrown.CurrentExpressionState =
        FName(TEXT("expressible"));
    FirstCrown.RecognizedWorldTick = 10;
    FirstCrown.UpdatedWorldTick = 10;

    FOGEntityClassRecord SecondCrown =
        FirstCrown;
    SecondCrown.OwnerEntityId =
        SecondBearer;
    SecondCrown.RecognizedWorldTick = 20;
    SecondCrown.UpdatedWorldTick = 20;

    TestTrue(
        TEXT("First Crown bearer is recognized"),
        Service.RecognizeClass(
            FirstCrown,
            Error));
    TestTrue(
        TEXT("Second Crown bearer of same Class is also recognized"),
        Service.RecognizeClass(
            SecondCrown,
            Error));

    TArray<FOGEntityClassRecord> FirstClasses;
    TArray<FOGEntityClassRecord> SecondClasses;
    TestTrue(
        TEXT("Read first Crown Classes"),
        Store.ListEntityClasses(
            FirstBearer,
            FirstClasses,
            Error));
    TestTrue(
        TEXT("Read second Crown Classes"),
        Store.ListEntityClasses(
            SecondBearer,
            SecondClasses,
            Error));
    TestEqual(
        TEXT("First candidate retains Crown"),
        FirstClasses.Num(),
        1);
    TestEqual(
        TEXT("Second candidate retains Crown"),
        SecondClasses.Num(),
        1);

    TStrongObjectPtr<UOGCharacterConstitutionDefinition> Office(NewObject<UOGCharacterConstitutionDefinition>());
    Office->DefinitionId=FOGContentId(TEXT("test:constitution.grand_mandate"));
    Office->BodyPlanId=FOGContentId(TEXT("test:body.grand_mandate"));
    Office->OriginalSourceReference=TEXT("isolated requirement for one authored mandate capability");
    FOGConstitutionPart Part;
    Part.PartId=FOGContentId(TEXT("test:part.grand_mandate"));
    Office->Parts.Add(Part);
    FOGConstitutionClaim Claim;
    Claim.Priority.SourceRuleId=FOGContentId(TEXT("test:claim.dimensions.office"));
    Claim.Capability=TEXT("Test.GrandMandateCapability");
    FOGConstitutionCondition Condition;
    Condition.Kind=EOGConstitutionConditionKind::GrandMandate; Condition.Id=SwordClass;
    Claim.Conditions.Add(Condition); Office->Claims.Add(Claim);
    const auto ReadCapability=[&](const FOGEntityId& Character,int64 At,bool Expected)
    {
        FOGFoundationCharacterPhysicalProjection Body;
        Body.Context.EntityId=Character; Body.EntityStateJson=TEXT("{}");
        FOGCharacterConstitutionProjection Projection;
        return Office->Evaluate(Body,Projection,Error,nullptr,TOptional<int64>(At),&Store) &&
            Projection.Capabilities.Contains(Claim.Capability)==Expected;
    };
    TestTrue(TEXT("Crown alone never confers authored Grand office power"),ReadCapability(FirstBearer,20,false));

    TestFalse(TEXT("Reject appointment predating attained Crown"),
        Service.AppointGrandSeat(SwordClass, FirstBearer, 9, TEXT("{}"), Error));

    TestTrue(
        TEXT("Appoint first Grand bearer"),
        Service.AppointGrandSeat(
            SwordClass,
            FirstBearer,
            30,
            TEXT("{\"mandate\":\"defensive_order\"}"),
            Error));

    TestTrue(TEXT("Only the exact receipt-backed Grand bearer has the authored capability"),
        ReadCapability(FirstBearer,30,true) && ReadCapability(SecondBearer,30,false));
    TestFalse(
        TEXT("Second bearer cannot occupy the same active Grand seat"),
        Service.AppointGrandSeat(
            SwordClass,
            SecondBearer,
            31,
            TEXT("{}"),
            Error));

    TestFalse(TEXT("Reject mandate revision predating appointment"),
        Service.AppointGrandSeat(SwordClass, FirstBearer, 29, TEXT("{}"), Error));
    TestFalse(TEXT("Reject vacancy predating appointment"),
        Service.VacateGrandSeat(SwordClass, 29, FName(TEXT("succession")), Error));

    TestTrue(TEXT("Update current mandate at a later tick"),
        Service.AppointGrandSeat(SwordClass, FirstBearer, 35, TEXT("{\"mandate\":\"revised\"}"), Error));
    FOGGrandClassSeatRecord Attested; bool bAttested=false;
    if (!Store.TryReadGrandClassSeat(SwordClass,bAttested,Attested,Error) || !bAttested) return false;
    // Corruption injection is confined to this isolated test database. Do not
    // grant the fixture access to the private canonical office writer.
    const FString Inject=FString::Printf(
        TEXT("UPDATE grand_class_seats SET mandate_state_json='{\"mandate\":\"unreceipted\"}' WHERE class_content_id='%s';"),
        *SwordClass.ToString());
    if (!Store.ExecuteSql(Inject,Error)) return false;
    bool bGrant=false;
    TestFalse(TEXT("Unreceipted mandate alteration cannot grant the office"),
        FOGClassRecognitionService::ReadActiveMandateAt(Store,SwordClass,FirstBearer,35,bGrant,Error));
    TestFalse(TEXT("Unreceipted mandate alteration produces no capability"),bGrant);
    TestFalse(TEXT("A later update cannot launder unreceipted office state"),
        Service.AppointGrandSeat(SwordClass,FirstBearer,35,TEXT("{}"),Error));
    const FString Recover=FString::Printf(
        TEXT("UPDATE grand_class_seats SET mandate_state_json='%s' WHERE class_content_id='%s';"),
        *Attested.MandateStateJson,*SwordClass.ToString());
    if (!Store.ExecuteSql(Recover,Error)) return false;
    TestTrue(TEXT("Restored attested office retains its capability"),ReadCapability(FirstBearer,35,true));
    TestTrue(TEXT("Same-tick mandate revision uses exact causal order, not GUID order"),
        Service.AppointGrandSeat(SwordClass,FirstBearer,35,TEXT("{\"mandate\":\"revised_final\"}"),Error));
    TestTrue(TEXT("The actual latest same-tick mandate remains proven"),ReadCapability(FirstBearer,35,true));
    TestFalse(TEXT("Reject vacancy before most recent mandate receipt"),
        Service.VacateGrandSeat(SwordClass, 34, FName(TEXT("succession")), Error));
    TestTrue(
        TEXT("Vacate Grand seat explicitly"),
        Service.VacateGrandSeat(
            SwordClass,
            40,
            FName(TEXT("succession")),
            Error));

    TestTrue(TEXT("Explicit vacancy removes only mandate capability from former bearer"),
        ReadCapability(FirstBearer,40,false));
    TestFalse(TEXT("Reject retroactive successor after vacancy"),
        Service.AppointGrandSeat(SwordClass, SecondBearer, 39, TEXT("{}"), Error));
    TestFalse(TEXT("A canonical vacancy cannot be repeated on an empty seat"),
        Service.VacateGrandSeat(SwordClass, 41, FName(TEXT("succession")), Error));
    TArray<FOGWorldEvent> VacancyReceipts;
    TestTrue(TEXT("Read retained vacancy history before succession"),
        Store.ListWorldEvents(FOGEntityId(), FName(TEXT("class.grand_vacated")),
            false, 10, VacancyReceipts, Error));
    TestEqual(TEXT("Rejected vacancy cannot record a second receipt"), VacancyReceipts.Num(), 1);
    if (!VacancyReceipts.IsEmpty())
    {
        TestEqual(TEXT("Vacancy keeps its actual causal tick"), VacancyReceipts[0].WorldTick, int64(40));
        TestTrue(TEXT("Vacancy retains the final mandate it actually removed"),
            VacancyReceipts[0].PrimaryEntity==FirstBearer &&
            VacancyReceipts[0].PayloadJson.Contains(TEXT("previous_mandate_state_json")) &&
            VacancyReceipts[0].PayloadJson.Contains(TEXT("revised")));
    }
    TArray<FOGWorldEvent> Revisions;
    TestTrue(TEXT("Mandate revision preserves both actual prior and new descriptions"),
        Store.ListWorldEvents(FirstBearer,TEXT("class.grand_mandate_updated"),false,10,Revisions,Error) &&
        Revisions.Num()==2 &&
        Revisions.ContainsByPredicate([](const FOGWorldEvent& Event)
        { return Event.WorldTick==35 && Event.PayloadJson.Contains(TEXT("appointment_world_tick_exact")) &&
            Event.PayloadJson.Contains(TEXT("defensive_order")) && Event.PayloadJson.Contains(TEXT("revised")); }) &&
        Revisions.ContainsByPredicate([](const FOGWorldEvent& Event)
        { return Event.WorldTick==35 && Event.PayloadJson.Contains(TEXT("grand_transition_ordinal_exact")) &&
            Event.PayloadJson.Contains(TEXT("revised_final")); }));
    TestTrue(
        TEXT("Second Crown may then occupy Grand seat"),
        Service.AppointGrandSeat(
            SwordClass,
            SecondBearer,
            50,
            TEXT("{}"),
            Error));

    bool bSeatFound = false;
    FOGGrandClassSeatRecord Seat;
    TestTrue(
        TEXT("Read unique Grand seat"),
        Store.TryReadGrandClassSeat(
            SwordClass,
            bSeatFound,
            Seat,
            Error));
    TestTrue(
        TEXT("Grand seat exists"),
        bSeatFound);
    TestTrue(
        TEXT("Second bearer holds the unique seat"),
        Seat.BearerEntityId ==
            SecondBearer);

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGCharacterRoutesAndHigherOrderProgressionTest,
    "OfflineGame.Progression.Character.RoutesFormsTranscendenceAndWorldExpressions",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGCharacterRoutesAndHigherOrderProgressionTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeProgressionTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("routes_higher_order.db"));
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
    const FOGEntityId ManifestationId =
        FOGEntityId::NewId();
    const FOGEntityId ProtagonistId =
        FOGEntityId::NewId();
    const FOGContentId IdentityId(
        TEXT("test:character.alpha"));

    TestTrue(
        TEXT("Persist Ruler"),
        PersistProgressionEntity(
            Store,
            RulerId,
            FName(TEXT("ruler")),
            Error));
    TestTrue(
        TEXT("Persist protagonist"),
        PersistProgressionEntity(
            Store,
            ProtagonistId,
            FName(TEXT("protagonist")),
            Error));
    TestTrue(
        TEXT("Persist MR Manifestation"),
        PersistManifestation(
            Store,
            ManifestationId,
            RulerId,
            IdentityId,
            FOGContentId(
                TEXT("test:character.alpha.base")),
            0,
            FName(TEXT("MR")),
            Error));

    FOGCharacterProgressionService CharacterService(
        Store);

    FOGEntitySkillRecord Skill;
    Skill.OwnerEntityId =
        ManifestationId;
    Skill.SkillId =
        FOGContentId(
            TEXT("test:skill.void_cut"));
    Skill.LearnedWorldTick = 20;

    FOGSkillProvenanceRecord SkillSource;
    SkillSource.OwnerEntityId =
        ManifestationId;
    SkillSource.SkillId =
        Skill.SkillId;
    SkillSource.SourceKind =
        FName(TEXT("route"));
    SkillSource.SourceContentOrEntityId =
        TEXT("test:route.awakening/node.void_cut");
    SkillSource.SourceWorldTick = 20;

    TestTrue(
        TEXT("Learn skill with explicit provenance"),
        CharacterService.LearnSkill(
            Skill,
            {SkillSource},
            Error));

    FOGManifestationRouteNodeRecord Evolution;
    Evolution.ManifestationId =
        ManifestationId;
    Evolution.RouteId =
        FOGContentId(
            TEXT("test:route.evolution"));
    Evolution.NodeId =
        FOGContentId(
            TEXT("test:route.evolution/node.1"));
    Evolution.State =
        FName(TEXT("completed"));
    Evolution.bHasEnteredWorldTick = true;
    Evolution.EnteredWorldTick = 21;
    Evolution.bHasCompletedWorldTick = true;
    Evolution.CompletedWorldTick = 30;

    FOGManifestationRouteNodeRecord Corruption =
        Evolution;
    Corruption.RouteId =
        FOGContentId(
            TEXT("test:route.corruption"));
    Corruption.NodeId =
        FOGContentId(
            TEXT("test:route.corruption/node.1"));
    Corruption.EnteredWorldTick = 31;
    Corruption.CompletedWorldTick = 40;

    TestTrue(
        TEXT("Evolution route can be completed"),
        CharacterService.SetRouteNode(Evolution,30,Error));
    TestTrue(
        TEXT("Separate Corruption route can coexist"),
        CharacterService.SetRouteNode(Corruption,40,Error));

    TArray<FOGManifestationRouteNodeRecord> Nodes;
    TestTrue(
        TEXT("Read open-ended route nodes"),
        Store.ListManifestationRouteNodes(
            ManifestationId,
            Nodes,
            Error));
    TestEqual(
        TEXT("Route families coexist without enum exclusivity"),
        Nodes.Num(),
        2);
    Evolution.State=TEXT("entered");
    Evolution.bHasCompletedWorldTick=false;
    const int64 ExactRouteObservation=(int64(1)<<53)+9;
    TestTrue(TEXT("Reopened authored node carries its actual observation, not old entry"),
        CharacterService.SetRouteNode(Evolution,ExactRouteObservation,Error));
    TestFalse(TEXT("Older operation cannot replace the later reopened node"),
        CharacterService.SetRouteNode(Evolution,ExactRouteObservation-1,Error));
    if (!Store.ListManifestationRouteNodes(ManifestationId,Nodes,Error)) return false;
    const auto* Reopened=Nodes.FindByPredicate([&](const auto& Row){return Row.NodeId==Evolution.NodeId;});
    if (!TestNotNull(TEXT("Reopened node remains readable"),Reopened)) return false;
    TestFalse(TEXT("The current route state does not establish an earlier capability"),
        FOGCharacterProgressionService::ValidateCurrentRouteAt(*Reopened,ExactRouteObservation-1,Error));
    TestTrue(TEXT("Exact current route observation is valid"),
        FOGCharacterProgressionService::ValidateCurrentRouteAt(*Reopened,ExactRouteObservation,Error));

    FOGManifestationFormRecord Form;
    Form.ManifestationId =
        ManifestationId;
    Form.FormId =
        FOGContentId(
            TEXT("test:form.void_awakened"));
    Form.State =
        FName(TEXT("unlocked"));
    Form.UnlockedWorldTick = 41;

    TestTrue(
        TEXT("Unlock Manifestation form"),
        CharacterService.UnlockOrUpdateForm(Form,41,Error));
    Form.State=TEXT("sealed");
    const int64 ExactObserved=(int64(1)<<53)+1;
    TestTrue(TEXT("Later form state retains an exact observation without redating its unlock"),
        CharacterService.UnlockOrUpdateForm(Form,ExactObserved,Error));
    Form.State=TEXT("unlocked");
    TestFalse(TEXT("An older operation cannot replace the later sealed state"),
        CharacterService.UnlockOrUpdateForm(Form,ExactObserved-1,Error));
    TArray<FOGManifestationFormRecord> ObservedForms;
    if (!Store.ListManifestationForms(ManifestationId,ObservedForms,Error)) return false;
    const auto* Sealed=ObservedForms.FindByPredicate([&](const auto& Row){return Row.FormId==Form.FormId;});
    if (!TestNotNull(TEXT("Canonical form is retained"),Sealed)) return false;
    TestEqual(TEXT("First unlock not rewritten"),Sealed->UnlockedWorldTick,int64(41));
    TestFalse(TEXT("Latest form is unproven an exact tick before observation"),
        FOGCharacterProgressionService::ValidateCurrentFormAt(*Sealed,ExactObserved-1,Error));
    TestTrue(TEXT("Same-tick observed form is usable"),
        FOGCharacterProgressionService::ValidateCurrentFormAt(*Sealed,ExactObserved,Error));

    FOGHigherOrderProgressionService HigherOrder(
        Store);

    FOGManifestationWorldFantasmStateRecord Fantasm;
    Fantasm.ManifestationId =
        ManifestationId;
    Fantasm.GradeId =
        FOGContentId(
            TEXT("core:world_fantasm.world_alteration"));
    Fantasm.UnlockedWorldTick = 50;
    Fantasm.EvolutionStateJson =
        TEXT("{\"scale\":\"initial\"}");
    Fantasm.UpdatedWorldTick = 50;

    TestFalse(TEXT("Unknown published Identity cannot invent a World Fantasm grade"),
        HigherOrder.UnlockOrEvolveWorldFantasm(Fantasm,Error));
    auto* Library=UOGDefinitionLibrary::Get();
    if (!TestNotNull(TEXT("Definition library for canonical grade authority"),Library)) return false;
    Library->EnsureDiscovered();
    const FString Suffix=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto* Package=CreatePackage(*(TEXT("/Game/NoWorldQualification/HigherOrder_")+Suffix));
    auto* Identity=NewObject<UOGCharacterIdentityAsset>(Package,TEXT("Identity"),RF_Public|RF_Standalone);
    Identity->DefinitionId=IdentityId; Identity->Identity.IdentityId=IdentityId;
    Identity->Identity.DisplayNameKey=TEXT("test.identity.alpha");
    Identity->Identity.OriginRarity=TEXT("SSR"); Identity->OriginalSourceReference=TEXT("isolated Origin Rarity fixture");
    auto* Bundle=NewObject<UOGDefinitionBundle>(Package,TEXT("Bundle"),RF_Public|RF_Standalone);
    Bundle->BundleId=FOGContentId(TEXT("test:higher_order.bundle.")+Suffix);
    FOGDefinitionAssetEntry Entry; Entry.System=TEXT("character_identity"); Entry.Id=IdentityId; Entry.Asset=Identity;
    Bundle->Assets={Entry};
    if (!TestTrue(TEXT("Publish actual immutable SSR Origin Rarity"),Library->InstallBundle(Bundle,Error))) return false;
    ON_SCOPE_EXIT { FString Cleanup; Library->RemoveBundle(Bundle->BundleId,Cleanup); };
    auto WrongFantasm=Fantasm; WrongFantasm.GradeId=FOGContentId(TEXT("core:world_fantasm.world_negation"));
    TestFalse(TEXT("Current MR does not grant Origin-MR World Negation to an Origin-SSR Identity"),
        HigherOrder.UnlockOrEvolveWorldFantasm(WrongFantasm,Error));
    FOGWorldEvent MRPromotion;
    MRPromotion.EventId=FOGEntityId::NewId();
    MRPromotion.EventType=TEXT("character.development_applied");
    MRPromotion.PrimaryEntity=ManifestationId;
    MRPromotion.WorldTick=50;
    MRPromotion.PayloadJson=FString::Printf(
        TEXT("{\"ruler_id\":\"%s\",\"previous_rarity\":\"LR\",\"result_rarity\":\"MR\"}"),
        *RulerId.ToString());
    if (!TestTrue(TEXT("Record actual authored MR promotion witness"),Store.AppendWorldEvent(MRPromotion,Error))) return false;
    auto BeforeMR=Fantasm; BeforeMR.UnlockedWorldTick=49;
    TestFalse(TEXT("Current MR cannot qualify World Fantasm before the recorded promotion"),
        HigherOrder.UnlockOrEvolveWorldFantasm(BeforeMR,Error));
    TestTrue(TEXT("Verify this is the MR evidence rejection"),Error.Contains(TEXT("committed promotion")));
    TestTrue(
        TEXT("Current-Rarity MR Manifestation may unlock validated World Fantasm"),
        HigherOrder.UnlockOrEvolveWorldFantasm(
            Fantasm,
            Error));

    Fantasm.EvolutionStateJson =
        TEXT("{\"scale\":\"developed\"}");
    Fantasm.UpdatedWorldTick = 60;
    TestTrue(
        TEXT("Fantasm expression can evolve without changing base grade"),
        HigherOrder.UnlockOrEvolveWorldFantasm(
            Fantasm,
            Error));

    const auto LatestFantasm=Fantasm;
    Fantasm.UpdatedWorldTick=55;
    Fantasm.EvolutionStateJson=TEXT("{\"scale\":\"retroactive\"}");
    TestFalse(TEXT("Reject older World Fantasm evolution"),HigherOrder.UnlockOrEvolveWorldFantasm(Fantasm,Error));
    bool FoundHigher=false; FOGManifestationWorldFantasmStateRecord SavedFantasm;
    TestTrue(TEXT("Prior Fantasm evolution survives rejected write"),Store.TryReadManifestationWorldFantasmState(ManifestationId,FoundHigher,SavedFantasm,Error) && FoundHigher && SavedFantasm.UpdatedWorldTick==LatestFantasm.UpdatedWorldTick && SavedFantasm.EvolutionStateJson==LatestFantasm.EvolutionStateJson);
    FOGEntityTranscendenceStateRecord Transcendence;
    Transcendence.EntityId =
        ManifestationId;
    Transcendence.GradeId =
        FOGContentId(
            TEXT("core:transcendence.unbound"));
    Transcendence.BreakthroughWorldTick = 70;
    Transcendence.QualificationSnapshotJson =
        TEXT("{\"qualified\":true}");
    Transcendence.ProofProvenanceJson =
        TEXT("{\"proofs\":[\"test:proof.alpha\"]}");

    auto BeforeMRBreakthrough=Transcendence; BeforeMRBreakthrough.BreakthroughWorldTick=49;
    TestFalse(TEXT("Transcendence cannot reuse a later canonical MR promotion"),
        HigherOrder.CommitValidatedTranscendence(BeforeMRBreakthrough,Error));
    TestTrue(TEXT("Verify Transcendence is fenced by the same MR evidence"),Error.Contains(TEXT("committed promotion")));
    auto WrongBreakthrough=Transcendence; WrongBreakthrough.GradeId=FOGContentId(TEXT("core:transcendence.absolute"));
    TestFalse(TEXT("Collectible Transcendence grade cannot override Origin Rarity"),HigherOrder.CommitValidatedTranscendence(WrongBreakthrough,Error));
    TestTrue(
        TEXT("Commit validated Transcendence once"),
        HigherOrder.CommitValidatedTranscendence(
            Transcendence,
            Error));

    auto RewrittenProof=Transcendence;
    RewrittenProof.ProofProvenanceJson=TEXT("{\"proofs\":[\"different\"]}");
    TestFalse(TEXT("Qualified service cannot rewrite irreversible breakthrough proofs"),
        HigherOrder.CommitValidatedTranscendence(RewrittenProof,Error));
    FOGEntityTranscendenceStateRecord SavedBreakthrough;
    TestTrue(TEXT("Rejected rewrite preserves original proof"),Store.TryReadEntityTranscendenceState(ManifestationId,FoundHigher,SavedBreakthrough,Error) && FoundHigher && SavedBreakthrough.ProofProvenanceJson==Transcendence.ProofProvenanceJson);
    FOGEntityTranscendenceStateRecord DifferentGrade =
        Transcendence;
    DifferentGrade.GradeId =
        FOGContentId(
            TEXT("core:transcendence.exalted"));
    DifferentGrade.BreakthroughWorldTick = 80;

    TestFalse(
        TEXT("Ordinary progression cannot redo Transcendence at another grade"),
        HigherOrder.CommitValidatedTranscendence(
            DifferentGrade,
            Error));

    FOGProtagonistWorldManifestationStateRecord PersonalWorld;
    PersonalWorld.OwnerEntityId =
        ProtagonistId;
    PersonalWorld.UnlockedWorldTick = 90;
    PersonalWorld.ExpressionProfileId =
        FOGContentId(
            TEXT("test:world_manifestation.emergent_alpha"));
    PersonalWorld.ProvenanceStateJson =
        TEXT("{\"emergent_from_history\":true}");
    PersonalWorld.EvolutionStateJson =
        TEXT("{\"revision\":1}");
    PersonalWorld.UpdatedWorldTick = 90;

    TestTrue(
        TEXT("Protagonist personal World Manifestation uses no collectible rarity"),
        HigherOrder.UnlockOrEvolveProtagonistWorldManifestation(
            PersonalWorld,
            Error));

    PersonalWorld.UpdatedWorldTick=100;
    PersonalWorld.EvolutionStateJson=TEXT("{\"revision\":2}");
    TestTrue(TEXT("Evolve intrinsic World Manifestation"),HigherOrder.UnlockOrEvolveProtagonistWorldManifestation(PersonalWorld,Error));
    TestTrue(TEXT("A repeated exact expression remains idempotent"),
        HigherOrder.UnlockOrEvolveProtagonistWorldManifestation(PersonalWorld,Error));
    TArray<FOGWorldEvent> FantasmHistory,PersonalHistory;
    TestTrue(TEXT("World Fantasm preserves exact material evolution history"),
        Store.ListWorldEvents(ManifestationId,TEXT("progression.world_fantasm_evolved"),true,10,FantasmHistory,Error) &&
        FantasmHistory.Num()==1 && FantasmHistory[0].WorldTick==60 &&
        FantasmHistory[0].PayloadJson.Contains(TEXT("developed")));
    TestTrue(TEXT("Intrinsic World evolution keeps provenance without duplicate chronology"),
        Store.ListWorldEvents(ProtagonistId,TEXT("progression.personal_world_evolved"),true,10,PersonalHistory,Error) &&
        PersonalHistory.Num()==1 && PersonalHistory[0].WorldTick==100 &&
        PersonalHistory[0].PayloadJson.Contains(TEXT("emergent_from_history")));
    auto OldPersonal=PersonalWorld; OldPersonal.UpdatedWorldTick=95; OldPersonal.EvolutionStateJson=TEXT("{\"revision\":0}");
    TestFalse(TEXT("Reject reversed personal Manifestation evolution"),HigherOrder.UnlockOrEvolveProtagonistWorldManifestation(OldPersonal,Error));
    FOGProtagonistWorldManifestationStateRecord SavedPersonal;
    TestTrue(TEXT("Read unchanged evolved personal Manifestation"),Store.TryReadProtagonistWorldManifestationState(ProtagonistId,FoundHigher,SavedPersonal,Error) && FoundHigher && SavedPersonal.UpdatedWorldTick==100 && SavedPersonal.EvolutionStateJson==PersonalWorld.EvolutionStateJson);
    OldPersonal.OwnerEntityId=ManifestationId;
    TestFalse(TEXT("Collectible copy cannot acquire protagonist-only manifestation"),HigherOrder.UnlockOrEvolveProtagonistWorldManifestation(OldPersonal,Error));
    OldPersonal.OwnerEntityId=RulerId;
    TestFalse(TEXT("An unrelated Ruler is not the local protagonist"),HigherOrder.UnlockOrEvolveProtagonistWorldManifestation(OldPersonal,Error));
    FOGEntityId LocalRuler;
    if (!TestTrue(TEXT("Create canonical local player binding"),FOGGate12LocalRulerBootstrap::Create(Store,0,LocalRuler,Error))) return false;
    auto LocalPersonal=PersonalWorld; LocalPersonal.OwnerEntityId=LocalRuler;
    TestTrue(TEXT("Bound local Ruler protagonist may retain a separate intrinsic manifestation"),HigherOrder.UnlockOrEvolveProtagonistWorldManifestation(LocalPersonal,Error));
    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGGrandConvergencePersistenceTest,
    "OfflineGame.Progression.GrandConvergence.PreservesSourcesAndCreatesGrandManifestation",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGGrandConvergencePersistenceTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeProgressionTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("grand_convergence.db"));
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
    const FOGEntityId SourceA =
        FOGEntityId::NewId();
    const FOGEntityId SourceB =
        FOGEntityId::NewId();
    const FOGEntityId GrandResultId =
        FOGEntityId::NewId();
    const FOGContentId IdentityId(
        TEXT("test:character.convergence"));

    TestTrue(
        TEXT("Persist Ruler"),
        PersistProgressionEntity(
            Store,
            RulerId,
            FName(TEXT("ruler")),
            Error));
    TestTrue(
        TEXT("Persist source A"),
        PersistManifestation(
            Store,
            SourceA,
            RulerId,
            IdentityId,
            FOGContentId(
                TEXT("test:character.convergence.awakened")),
            0,
            FName(TEXT("MR")),
            Error));
    TestTrue(
        TEXT("Persist source B"),
        PersistManifestation(
            Store,
            SourceB,
            RulerId,
            IdentityId,
            FOGContentId(
                TEXT("test:character.convergence.corrupted")),
            1,
            FName(TEXT("MR")),
            Error));

    TestTrue(
        TEXT("Source A is max reinforced"),
        SetMaxReinforced(
            Store,
            SourceA,
            100,
            Error));
    TestTrue(
        TEXT("Source B is max reinforced"),
        SetMaxReinforced(
            Store,
            SourceB,
            100,
            Error));

    FOGCharacterManifestationRecord Result;
    Result.ManifestationId =
        GrandResultId;
    Result.OwningRulerId =
        RulerId;
    Result.IdentityId =
        IdentityId;
    Result.ActiveVersionId =
        FOGContentId(
            TEXT("test:character.convergence.grand"));
    Result.Level = 1;
    Result.CurrentRarity =
        FName(TEXT("MR"));
    Result.AcquisitionWorldTick = 120;
    Result.AcquisitionOrdinal = 2;

    FOGGrandConvergenceService Service(
        Store);
    FOGEntityId ConvergenceId;

    const auto InitialRule=FOGContentId(TEXT("test:convergence_rule.alpha"));
    const auto SameLineage=FOGContentId(TEXT("test:lineage.awakening"));
    const auto OtherLineage=FOGContentId(TEXT("test:lineage.corruption"));
    const auto ANode=FOGContentId(TEXT("test:node.a")), BNode=FOGContentId(TEXT("test:node.b"));
    const auto ASkill=FOGContentId(TEXT("test:skill.a")), BSkill=FOGContentId(TEXT("test:skill.b"));
    const auto AForm=FOGContentId(TEXT("test:form.a")), BForm=FOGContentId(TEXT("test:form.b"));
    const auto OutputSkill=FOGContentId(TEXT("test:skill.fused")), OutputForm=FOGContentId(TEXT("test:form.fused"));
    TStrongObjectPtr<UOGGrandConvergenceDefinition> Definition(NewObject<UOGGrandConvergenceDefinition>());
    Definition->DefinitionId=InitialRule; Definition->IdentityId=IdentityId; Definition->ResultVersionId=Result.ActiveVersionId;
    Definition->OriginalSourceReference=TEXT("Isolated authored regression rule"); Definition->ResultLevel=1; Definition->ResultRarity=TEXT("MR");
    auto* GrandLibrary=UOGDefinitionLibrary::Get();
    if (!GrandLibrary) return false;
    GrandLibrary->EnsureDiscovered();
    const FString GrandSuffix=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto* GrandPackage=CreatePackage(*(TEXT("/Game/NoWorldQualification/GrandIdentity_")+GrandSuffix));
    auto* GrandIdentity=NewObject<UOGCharacterIdentityAsset>(GrandPackage,TEXT("Identity"),RF_Public|RF_Standalone);
    GrandIdentity->DefinitionId=IdentityId; GrandIdentity->Identity.IdentityId=IdentityId;
    GrandIdentity->Identity.DisplayNameKey=TEXT("test.identity.grand");
    GrandIdentity->Identity.OriginRarity=TEXT("SSR");
    GrandIdentity->OriginalSourceReference=TEXT("isolated Grand MR provenance fixture");
    auto* GrandBundle=NewObject<UOGDefinitionBundle>(GrandPackage,TEXT("Bundle"),RF_Public|RF_Standalone);
    GrandBundle->BundleId=FOGContentId(TEXT("test:grand.origin.")+GrandSuffix);
    FOGDefinitionAssetEntry GrandEntry;
    GrandEntry.System=TEXT("character_identity"); GrandEntry.Id=IdentityId; GrandEntry.Asset=GrandIdentity;
    GrandBundle->Assets={GrandEntry};
    if (!GrandLibrary->InstallBundle(GrandBundle,Error)) return false;
    ON_SCOPE_EXIT { FString Cleanup; GrandLibrary->RemoveBundle(GrandBundle->BundleId,Cleanup); };

    auto Lineage=[&](const FOGContentId& Id,const FOGContentId& Node,const FOGContentId& Skill,const FOGContentId& Form)
    {
        FOGConvergenceLineageRequirement L; L.LineageId=Id; FOGConvergenceRouteNode N; N.RouteId=Id; N.NodeId=Node;
        L.CompletedNodes.Add(N); L.RequiredReinforcementState=TEXT("max_reinforced");
        L.RequiredSkills.Add(Skill); L.RequiredForms.Add(Form); return L;
    };
    Definition->Lineages={Lineage(SameLineage,ANode,ASkill,AForm),Lineage(OtherLineage,BNode,BSkill,BForm)};
    FOGConvergenceSkillSynthesis SkillRecipe; SkillRecipe.Inputs={ASkill,BSkill}; SkillRecipe.Output=OutputSkill;
    Definition->SkillSynthesis.Add(SkillRecipe);
    FOGConvergenceFormSynthesis FormRecipe; FormRecipe.Inputs={AForm,BForm}; FormRecipe.Output=OutputForm;
    const FOGContentId Alternate(TEXT("test:character.convergence.grand_alternate"));
    FormRecipe.VersionId=Alternate; Definition->FormSynthesis.Add(FormRecipe);
    Definition->ExpressedNodes=Definition->Lineages[0].CompletedNodes;
    if (!TestTrue(TEXT("Register actual result fixture kit"),UOGCharacterGameplayDefinition::RegisterNativeKitProvider(
        IdentityId,Result.ActiveVersionId,[&](FOGResolvedSkillSet& Kit,FString& E)
        { E.Reset(); Kit.CurrentForm=Result.ActiveVersionId; Kit.ActiveSkills={OutputSkill}; return true; }))) return false;
    ON_SCOPE_EXIT { UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(IdentityId,Result.ActiveVersionId); };
    if (!UOGCharacterGameplayDefinition::RegisterNativeKitProvider(IdentityId,Alternate,
        [&](FOGResolvedSkillSet& K,FString& E){E.Reset(); K.CurrentForm=Alternate; K.ActiveSkills={OutputSkill}; return true;},
        [](FOGCombatStats& S,FString& E){E.Reset(); S.MaxHp=FOGLargeNumber::FromInt64(100); return true;})) return false;
    ON_SCOPE_EXIT { UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(IdentityId,Alternate); };
    const FOGContentId OtherVersion(TEXT("test:character.convergence.grand_other"));
    if (!UOGCharacterGameplayDefinition::RegisterNativeKitProvider(IdentityId,OtherVersion,
        [&](FOGResolvedSkillSet& K,FString& E){E.Reset(); K.CurrentForm=OtherVersion; K.ActiveSkills={OutputSkill}; return true;},
        [](FOGCombatStats& S,FString& E){E.Reset(); S.MaxHp=FOGLargeNumber::FromInt64(100); return true;})) return false;
    ON_SCOPE_EXIT { UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(IdentityId,OtherVersion); };
    auto SeedLineage=[&](const FOGEntityId& Copy,const FOGConvergenceLineageRequirement& L)
    {
        FOGManifestationRouteNodeRecord Node; Node.ManifestationId=Copy; Node.RouteId=L.LineageId; Node.NodeId=L.CompletedNodes[0].NodeId;
        Node.State=TEXT("completed"); Node.bHasEnteredWorldTick=Node.bHasCompletedWorldTick=true; Node.EnteredWorldTick=20; Node.CompletedWorldTick=30;
        FOGEntitySkillRecord Skill; Skill.OwnerEntityId=Copy; Skill.SkillId=L.RequiredSkills[0]; Skill.LearnedWorldTick=31;
        FOGSkillProvenanceRecord Proof; Proof.OwnerEntityId=Copy; Proof.SkillId=Skill.SkillId; Proof.SourceKind=TEXT("route");
        Proof.SourceContentOrEntityId=L.LineageId.ToString(); Proof.SourceWorldTick=31;
        FOGManifestationFormRecord Form; Form.ManifestationId=Copy; Form.FormId=L.RequiredForms[0]; Form.UnlockedWorldTick=32;
        Form.StateJson=TEXT("{\"retained_route_expression\":\"authored fixture\"}");
        return Store.UpsertManifestationRouteNode(Node,Error) && FOGCharacterProgressionService(Store).LearnSkill(Skill,{Proof},Error) &&
            Store.UpsertManifestationForm(Form,Error);
    };
    auto Perform=[&](FOGCharacterManifestationRecord Copy,const TArray<FOGEntityId>& Ids,const TArray<FOGContentId>& Labels,
        const UOGGrandConvergenceDefinition& D,int64 Tick,FOGEntityId& Out)
    { return Service.PerformResolved(Copy,Ids,Labels,D,Tick,TEXT("{}"),false,Out,Error); };
    TestFalse(TEXT("Unknown installed rule cannot be supplied by caller"),
        Service.PerformConvergence(Result,{SourceA,SourceB},{SameLineage,OtherLineage},InitialRule,119,TEXT("{}"),ConvergenceId,Error));
    TestFalse(TEXT("Labels without route evidence cannot complete a set"),
        Perform(Result,{SourceA,SourceB},{SameLineage,OtherLineage},*Definition.Get(),119,ConvergenceId));
    if (!SeedLineage(SourceA,Definition->Lineages[0]) || !SeedLineage(SourceB,Definition->Lineages[1])) return false;
    TestFalse(TEXT("Swapping lineage labels does not change actual route history"),
        Perform(Result,{SourceA,SourceB},{OtherLineage,SameLineage},*Definition.Get(),119,ConvergenceId));
    TestFalse(TEXT("One copy cannot create an initial Grand"),
        Perform(Result,{SourceA},{SameLineage},*Definition.Get(),119,ConvergenceId));
    TestFalse(TEXT("Duplicate declared lineages cannot satisfy initial Convergence"),
        Perform(Result,{SourceA,SourceB},{SameLineage,SameLineage},*Definition.Get(),119,ConvergenceId));
    FOGEntitySkillRecord RevisedSourceSkill;
    RevisedSourceSkill.OwnerEntityId=SourceA; RevisedSourceSkill.SkillId=ASkill; RevisedSourceSkill.LearnedWorldTick=31;
    FOGSkillProvenanceRecord SkillStateCause;
    SkillStateCause.OwnerEntityId=SourceA; SkillStateCause.SkillId=ASkill;
    SkillStateCause.SourceKind=TEXT("authored_lesson");
    SkillStateCause.SourceContentOrEntityId=TEXT("test:convergence.source_skill_seal");
    SkillStateCause.SourceWorldTick=118;
    RevisedSourceSkill.CurrentState=TEXT("sealed");
    FOGCharacterProgressionService SkillAuthority(Store);
    if (!SkillAuthority.LearnSkill(RevisedSourceSkill,{SkillStateCause},Error)) return false;
    SkillStateCause.SourceContentOrEntityId=TEXT("test:convergence.source_skill_restore");
    SkillStateCause.SourceWorldTick=120;
    RevisedSourceSkill.CurrentState=TEXT("learned");
    if (!SkillAuthority.LearnSkill(RevisedSourceSkill,{SkillStateCause},Error)) return false;
    TestFalse(TEXT("Current restored source skill cannot qualify an earlier Convergence"),
        Perform(Result,{SourceA,SourceB},{SameLineage,OtherLineage},*Definition.Get(),119,ConvergenceId));
    TestTrue(TEXT("Rejection identifies exact technique observation"),
        Error.Contains(TEXT("later technique state")));
    // Inject the exact committed event kind used by the Version writer.
    // The source is already set to the destination Version in this fixture.
    FOGWorldEvent SourceVersion;
    SourceVersion.EventId=FOGEntityId::NewId();
    SourceVersion.EventType=TEXT("character.version_transition");
    SourceVersion.PrimaryEntity=SourceB;
    SourceVersion.WorldTick=120;
    SourceVersion.PayloadJson=TEXT("{}");
    if (!TestTrue(TEXT("Record later source Version evidence"), Store.AppendWorldEvent(SourceVersion,Error))) return false;
    TestFalse(TEXT("Current source Version cannot qualify a backdated Convergence"),
        Perform(Result,{SourceA,SourceB},{SameLineage,OtherLineage},*Definition.Get(),119,ConvergenceId));
    TestTrue(TEXT("Reject specifically because the source Version is not yet true"),
        Error.Contains(TEXT("committed Version transition")));
    FOGCharacterManifestationRecord Before; bool BeforeFound=false;
    TestTrue(TEXT("Invalid initial synthesis retains the source"),
        Store.TryReadCharacterManifestation(SourceA,BeforeFound,Before,Error)&&BeforeFound&&Before.IsLiveLifecycle());
    FOGEntityId HistoricalItem;
    if (!FOGInventoryEquipmentService(Store).CreateItem(
            RulerId,FOGContentId(TEXT("test:convergence.source_equipment")),{}, {},35,HistoricalItem,Error)) return false;
    FOGEquipmentBindingRecord HistoricalBinding;
    HistoricalBinding.WearerEntityId=SourceA; HistoricalBinding.ItemId=HistoricalItem;
    HistoricalBinding.SlotId=FOGContentId(TEXT("test:convergence.source_slot"));
    if (!Store.UpsertEquipmentBinding(HistoricalBinding,Error)) return false;
    if (!TestTrue(TEXT("Perform authored Grand Convergence"),
        Perform(Result,{SourceA,SourceB},{SameLineage,OtherLineage},*Definition.Get(),120,ConvergenceId))) return false;
    FOGManifestationWorldFantasmStateRecord GrandFantasm;
    bool FoundGrandFantasm=false;
    TestTrue(TEXT("MR Grand acquires direct immutable-Origin grade without invented expression"),
        Store.TryReadManifestationWorldFantasmState(GrandResultId,FoundGrandFantasm,GrandFantasm,Error) &&
        FoundGrandFantasm && GrandFantasm.UnlockedWorldTick==120 &&
        GrandFantasm.GradeId==FOGContentId(TEXT("core:world_fantasm.world_alteration")) &&
        GrandFantasm.ExpressionProfileId.IsEmpty());
    if (!Store.DeleteEquipmentBindingsForItem(HistoricalItem,Error)) return false;
    TArray<FOGCharacterConvergenceRecord> ImmutableHistory;
    if (!Store.ListCharacterConvergencesByIdentity(IdentityId,ImmutableHistory,Error)) return false;
    TestTrue(TEXT("Grand retains exact equipment provenance after source slot cleanup"),
        ImmutableHistory.ContainsByPredicate([&](const auto& Row)
        { return Row.ConvergenceId==ConvergenceId && Row.StateJson.Contains(TEXT("source_equipment_evidence")) &&
            Row.StateJson.Contains(HistoricalItem.ToString()) && Row.StateJson.Contains(HistoricalBinding.SlotId.ToString()); }));
    TArray<FOGEquipmentBindingRecord> GrandBindings;
    TestTrue(TEXT("Historical equipment is not automatically transferred to Grand"),
        Store.ListEquipmentBindings(GrandResultId,GrandBindings,Error) && GrandBindings.IsEmpty());
    TArray<FOGEntitySkillRecord> InheritedSkills; TArray<FOGManifestationFormRecord> InheritedForms;
    TArray<FOGManifestationRouteNodeRecord> ExpressedNodes;
    if (!Store.ListEntitySkills(GrandResultId,InheritedSkills,Error) || !Store.ListManifestationForms(GrandResultId,InheritedForms,Error) ||
        !Store.ListManifestationRouteNodes(GrandResultId,ExpressedNodes,Error)) return false;
    TestTrue(TEXT("Integrated skill is learned and source techniques retained as knowledge"),
        InheritedSkills.ContainsByPredicate([&](const auto& S){return S.SkillId==OutputSkill && S.CurrentState==TEXT("learned");}) &&
        InheritedSkills.ContainsByPredicate([&](const auto& S){return S.SkillId==ASkill && S.CurrentState==TEXT("inherited");}) &&
        InheritedSkills.ContainsByPredicate([&](const auto& S){return S.SkillId==BSkill && S.CurrentState==TEXT("inherited");}));
    TestEqual(TEXT("Both source forms plus synthesized form remain independently unlocked"),InheritedForms.Num(),3);
    TestTrue(TEXT("Inherited form retains source expression metadata"),InheritedForms.ContainsByPredicate([&](const auto& F){
        return F.FormId==AForm && F.StateJson.Contains(TEXT("retained_route_expression")) &&
            F.StateJson.Contains(SourceA.ToString());}));
    const auto* Synthesized = InheritedForms.FindByPredicate([&](const auto& Form){return Form.FormId == OutputForm;});
    if (!TestNotNull(TEXT("Actual synthesized form is retained"), Synthesized)) return false;
    FOGManifestationFormRecord AttemptedOverwrite = *Synthesized;
    AttemptedOverwrite.StateJson = TEXT("{}");
    TestFalse(TEXT("Ordinary updates cannot erase the synthesized Version or Convergence source"),
        Store.UpsertManifestationForm(AttemptedOverwrite, Error));
    TestEqual(TEXT("Only explicitly compatible route node is expressed"),ExpressedNodes.Num(),1);
    FOGResolvedSkillSet ResultKitForTest;
    TestTrue(TEXT("Actual result kit exposes synthesized technique"),UOGCharacterGameplayDefinition::ResolveInstalledKit(
        IdentityId,Result.ActiveVersionId,ResultKitForTest,Error) && ResultKitForTest.ActiveSkills.Contains(OutputSkill));
    TestTrue(
        TEXT("Convergence gets a persistent entity ID"),
        ConvergenceId.IsValid());
    TArray<FOGSkillProvenanceRecord> SynthesisProofs;
    TestTrue(TEXT("Synthesized skill has the exact canonical Convergence cause"),
        Store.ListSkillProvenance(GrandResultId, OutputSkill, SynthesisProofs, Error) &&
        SynthesisProofs.Num() == 1 && SynthesisProofs[0].SourceKind == TEXT("grand_convergence") &&
        SynthesisProofs[0].SourceWorldTick == 120 &&
        SynthesisProofs[0].SourceContentOrEntityId == ConvergenceId.ToString());

    bool bFound = false;
    FOGCharacterManifestationRecord SourceAfterA;
    FOGCharacterManifestationRecord SourceAfterB;
    FOGCharacterManifestationRecord GrandAfter;

    TestTrue(
        TEXT("Read source A after Convergence"),
        Store.TryReadCharacterManifestation(
            SourceA,
            bFound,
            SourceAfterA,
            Error));
    TestTrue(
        TEXT("Source A remains historical"),
        bFound);
    TestEqual(
        TEXT("Source A lifecycle becomes converged"),
        SourceAfterA.LifecycleState,
        FName(TEXT("converged")));

    bFound = false;
    TestTrue(
        TEXT("Read source B after Convergence"),
        Store.TryReadCharacterManifestation(
            SourceB,
            bFound,
            SourceAfterB,
            Error));
    TestTrue(
        TEXT("Source B remains historical"),
        bFound);
    TestEqual(
        TEXT("Source B lifecycle becomes converged"),
        SourceAfterB.LifecycleState,
        FName(TEXT("converged")));

    bFound = false;
    TestTrue(
        TEXT("Read Grand Manifestation"),
        Store.TryReadCharacterManifestation(
            GrandResultId,
            bFound,
            GrandAfter,
            Error));
    TestTrue(
        TEXT("Grand Manifestation exists"),
        bFound);
    TestEqual(
        TEXT("Grand Manifestation has Grand lifecycle"),
        GrandAfter.LifecycleState,
        FName(TEXT("grand")));
    TestTrue(
        TEXT("Grand Manifestation keeps canonical Character Identity"),
        GrandAfter.IdentityId ==
            IdentityId);

    TestTrue(TEXT("Grand lifecycle remains live"),GrandAfter.IsLiveLifecycle());
    TestFalse(TEXT("Converged sources cannot be deployed"),SourceAfterA.IsLiveLifecycle());
    FOGTurnFormationPreset Preset;
    Preset.Name=TEXT("Grand opening");
    Preset.Slots.SetNum(18);
    Preset.Slots[0]=GrandResultId;
    FOGTurnFormationPresets SavedFormation;
    TestTrue(TEXT("Actual formation admission accepts the Grand result"),
        FOGTurnFormationPresets::Save(Store,RulerId,0,&Preset,121,SavedFormation,Error));
    Preset.Slots[0]=SourceA;
    TestFalse(TEXT("Actual formation admission rejects its retired source"),
        FOGTurnFormationPresets::Save(Store,RulerId,SavedFormation.Revision,&Preset,121,SavedFormation,Error));

    const FOGEntityId Later=FOGEntityId::NewId(), Ordinary=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Persist later lineage"),PersistManifestation(Store,Later,RulerId,IdentityId,
        Result.ActiveVersionId,3,TEXT("MR"),Error)) ||
        !TestTrue(TEXT("Persist unrelated existing copy"),PersistManifestation(Store,Ordinary,RulerId,IdentityId,
        Result.ActiveVersionId,4,TEXT("MR"),Error)) ||
        !TestTrue(TEXT("Reinforce later lineage"),SetMaxReinforced(Store,Later,122,Error))) return false;
    TStrongObjectPtr<UOGGrandConvergenceDefinition> Extension(NewObject<UOGGrandConvergenceDefinition>());
    Extension->DefinitionId=FOGContentId(TEXT("test:convergence_rule.extension"));
    Extension->IdentityId=IdentityId; Extension->RequiredGrandVersionId=Result.ActiveVersionId;
    Extension->ResultVersionId=Result.ActiveVersionId; Extension->OriginalSourceReference=TEXT("Isolated extension fixture");
    const auto LaterLineage=FOGContentId(TEXT("test:lineage.later"));
    Extension->Lineages={Lineage(LaterLineage,FOGContentId(TEXT("test:node.later")),ASkill,AForm)};
    if (!SeedLineage(Later,Extension->Lineages[0])) return false;
    auto Attempt=Result; Attempt.ManifestationId=FOGEntityId::NewId(); Attempt.AcquisitionOrdinal=5;
    FOGEntityId LaterConvergence;
    TestFalse(TEXT("Second Grand result is rejected"),
        Perform(Attempt,{Later},{LaterLineage},*Extension.Get(),123,LaterConvergence));
    Attempt.ManifestationId=Ordinary;
    TestFalse(TEXT("Convergence cannot overwrite an unselected ordinary copy"),
        Perform(Attempt,{Later},{LaterLineage},*Extension.Get(),123,LaterConvergence));
    FOGCharacterManifestationRecord StillLater;
    TestTrue(TEXT("Rejected synthesis leaves source intact"),
        Store.TryReadCharacterManifestation(Later,bFound,StillLater,Error) && bFound && StillLater.IsLiveLifecycle());
    // Later content synthesis targets the existing Grand and must preserve acquisition.
    Attempt=GrandAfter; Attempt.AcquisitionOrdinal=99; Attempt.AcquisitionWorldTick=999;
    Extension->ResultRarity=TEXT("SSR");
    TestFalse(TEXT("Extension cannot implicitly regress the Grand's achieved rarity"),
        Perform(Attempt,{Later},{LaterLineage},*Extension.Get(),124,LaterConvergence));
    Extension->ResultRarity=NAME_None;
    TestFalse(TEXT("Extension cannot consume future reinforcement"),
        Perform(Attempt,{Later},{LaterLineage},*Extension.Get(),121,LaterConvergence));
    TestTrue(TEXT("Integrate later lineage into the existing Grand"),
        Perform(Attempt,{Later},{LaterLineage},*Extension.Get(),124,LaterConvergence));
    TestTrue(TEXT("Original Grand identity and acquisition survive extension"),
        Store.TryReadCharacterManifestation(GrandResultId,bFound,GrandAfter,Error) && bFound &&
        GrandAfter.IsLiveLifecycle() && GrandAfter.AcquisitionOrdinal==2 && GrandAfter.AcquisitionWorldTick==120);

    // A fully qualified different copy cannot be integrated before the
    // preceding extension, even when every input proof predates that request.
    TStrongObjectPtr<UOGGrandConvergenceDefinition> Backdated(NewObject<UOGGrandConvergenceDefinition>());
    Backdated->DefinitionId=FOGContentId(TEXT("test:convergence_rule.backdated"));
    Backdated->IdentityId=IdentityId; Backdated->RequiredGrandVersionId=Result.ActiveVersionId;
    Backdated->ResultVersionId=Result.ActiveVersionId; Backdated->OriginalSourceReference=TEXT("isolated chronology fixture");
    const auto ThirdLineage=FOGContentId(TEXT("test:lineage.third"));
    Backdated->Lineages={Lineage(ThirdLineage,FOGContentId(TEXT("test:node.third")),ASkill,AForm)};
    if (!SetMaxReinforced(Store,Ordinary,122,Error) || !SeedLineage(Ordinary,Backdated->Lineages[0])) return false;
    FOGEntityId RejectedConvergence;
    TestFalse(TEXT("Cannot backdate a new extension before a prior committed Convergence"),
        Perform(GrandAfter,{Ordinary},{ThirdLineage},*Backdated.Get(),123,RejectedConvergence));
    TestTrue(TEXT("Backdated extension rejected for actual prior history"),Error.Contains(TEXT("prior Convergence history")));
    TestFalse(TEXT("Rejected backdated extension publishes no ID"),RejectedConvergence.IsValid());
    FOGCharacterManifestationRecord Unconsumed;
    TestTrue(TEXT("Backdated extension leaves its input alive"),
        Store.TryReadCharacterManifestation(Ordinary,bFound,Unconsumed,Error)&&bFound&&Unconsumed.IsLiveLifecycle());

    TArray<FOGCharacterConvergenceSourceRecord> Sources;
    TestTrue(
        TEXT("Read Convergence source lineage"),
        Store.ListCharacterConvergenceSources(
            ConvergenceId,
            Sources,
            Error));
    TestEqual(
        TEXT("Both divergent source histories remain attached"),
        Sources.Num(),
        2);

    // Same Identity is not the same owned body or the same progression history.
    FOGFoundationCharacterContext GrandContext; GrandContext.EntityId=GrandResultId; GrandContext.OwnerEntityId=RulerId;
    FOGFoundationCharacterContext OrdinaryContext=GrandContext; OrdinaryContext.EntityId=Ordinary;
    FOGFoundationCharacterProjection GrandProjection,OrdinaryProjection;
    FOGFoundationCharacterRuntime Runtime(Store);
    if (!Runtime.Project(GrandContext,GrandProjection,Error) || !Runtime.Project(OrdinaryContext,OrdinaryProjection,Error)) return false;
    TestEqual(TEXT("Only actual result sees both its Convergences"),GrandProjection.Convergences.Num(),2);
    TestEqual(TEXT("Unrelated same-Identity copy does not inherit Convergence authority"),OrdinaryProjection.Convergences.Num(),0);
    FOGEntitySkillRecord RetiredSkill; RetiredSkill.OwnerEntityId=SourceA; RetiredSkill.SkillId=ASkill; RetiredSkill.LearnedWorldTick=31;
    TestFalse(TEXT("Retired source cannot be mutated even by replay"),FOGCharacterProgressionService(Store).LearnSkill(RetiredSkill,{},Error));

    // The alternate provider was registered before the synthesis, so its
    // form was validated against an actual installed Version.
    TStrongObjectPtr<UOGCharacterVersionTransitionDefinition> Switch(NewObject<UOGCharacterVersionTransitionDefinition>());
    Switch->DefinitionId=FOGContentId(TEXT("test:transition.grand")); Switch->IdentityId=IdentityId;
    Switch->FromVersionId=Result.ActiveVersionId; Switch->ToVersionId=Alternate; Switch->RequiredFormId=OutputForm;
    Switch->OriginalSourceReference=TEXT("Isolated continuing-state transition fixture");
    FOGCharacterProgressionService Progression(Store);
    TestFalse(TEXT("Unknown published transition cannot be invoked"),Progression.TransitionVersion(RulerId,GrandResultId,Switch->DefinitionId,125,Error));
    TestFalse(TEXT("Another same-Identity copy has no acquired synthesized form"),Progression.TransitionResolved(RulerId,Ordinary,*Switch.Get(),125,Error));
    TestFalse(TEXT("Wrong owner cannot transition the Grand"),Progression.TransitionResolved(FOGEntityId::NewId(),GrandResultId,*Switch.Get(),125,Error));
    Switch->ToVersionId=OtherVersion;
    TestFalse(TEXT("A synthesized form cannot be reinterpreted as another installed Version"),
        Progression.TransitionResolved(RulerId,GrandResultId,*Switch.Get(),125,Error));
    Switch->ToVersionId=Alternate;
    TestFalse(TEXT("Acquired form cannot backdate the continuing Version before actual Grand extension"),
        Progression.TransitionResolved(RulerId,GrandResultId,*Switch.Get(),123,Error));
    TestTrue(TEXT("The actual committed Convergence supplies the causal fence"), Error.Contains(TEXT("prior committed Convergence")));
    FOGItemInstanceRecord TransitionItem;
    TransitionItem.ItemId=FOGEntityId::NewId(); TransitionItem.OwnerEntityId=RulerId;
    TransitionItem.DefinitionId=FOGContentId(TEXT("test:object.transition_custody"));
    if (!TestTrue(TEXT("Persist retained equipment fixture"),Store.UpsertItemInstance(TransitionItem,124,Error))) return false;
    const FString DuplicateCustody=FString::Printf(
        TEXT("INSERT INTO equipment_bindings(wearer_entity_id,slot_content_id,item_entity_id) VALUES('%s','test:slot.transition','%s'),('%s','test:slot.transition','%s');"),
        *GrandResultId.ToString(),*TransitionItem.ItemId.ToString(),
        *Ordinary.ToString(),*TransitionItem.ItemId.ToString());
    if (!TestTrue(TEXT("Inject legacy duplicate physical custody"),Store.ExecuteSql(DuplicateCustody,Error))) return false;
    TestFalse(TEXT("Version cannot carry retained equipment claimed by a second physical body"),
        Progression.TransitionResolved(RulerId,GrandResultId,*Switch.Get(),125,Error));
    TestTrue(TEXT("Rejection identifies physical custody, not missing catalog content"),
        Error.Contains(TEXT("multiple equipment bindings")));
    const FString RecoverCustody=FString::Printf(TEXT("DELETE FROM equipment_bindings WHERE item_entity_id='%s';"),
        *TransitionItem.ItemId.ToString());
    if (!TestTrue(TEXT("Repair legacy fixture custody"),Store.ExecuteSql(RecoverCustody,Error))) return false;
    if (!TestTrue(TEXT("Grand can express its independently acquired form"),Progression.TransitionResolved(RulerId,GrandResultId,*Switch.Get(),125,Error))) return false;
    TestFalse(TEXT("Stale source Version transition cannot replay"),Progression.TransitionResolved(RulerId,GrandResultId,*Switch.Get(),126,Error));
    FOGCharacterManifestationRecord Independent;
    TestTrue(TEXT("Transition preserved original Grand acquisition and lifecycle"),
        Store.TryReadCharacterManifestation(GrandResultId,bFound,GrandAfter,Error)&&bFound&&GrandAfter.ActiveVersionId==Alternate&&
        GrandAfter.AcquisitionOrdinal==2&&GrandAfter.AcquisitionWorldTick==120&&GrandAfter.LifecycleState==TEXT("grand"));
    TestTrue(TEXT("Other owned copy's Version remains unchanged"),
        Store.TryReadCharacterManifestation(Ordinary,bFound,Independent,Error)&&bFound&&Independent.ActiveVersionId==Result.ActiveVersionId);

    FOGManifestationFormRecord ReturnForm; ReturnForm.ManifestationId=GrandResultId;
    ReturnForm.FormId=FOGContentId(TEXT("test:form.next_version")); ReturnForm.State=TEXT("unlocked");
    ReturnForm.UnlockedWorldTick=124;
    if (!Store.UpsertManifestationForm(ReturnForm,Error)) return false;
    Switch->FromVersionId=Alternate; Switch->ToVersionId=OtherVersion;
    Switch->RequiredFormId=ReturnForm.FormId;
    TestFalse(TEXT("Exact current Version cannot authorize a transition before its actual receipt"),
        Progression.TransitionResolved(RulerId,GrandResultId,*Switch.Get(),124,Error));
    TestTrue(TEXT("The ordinary committed transition supplies the causal fence"), Error.Contains(TEXT("prior committed Version")));
    TestTrue(TEXT("A subsequent same-tick valid transition is still allowed"),
        Progression.TransitionResolved(RulerId,GrandResultId,*Switch.Get(),125,Error));

    Store.Close();

    FOGSQLiteWorldStore Reopened;
    TestTrue(
        TEXT("Reopen database"),
        Reopened.Open(
            DatabasePath,
            Error));

    TArray<FOGCharacterConvergenceRecord> Convergences;
    TestTrue(
        TEXT("List persisted identity Convergences after restart"),
        Reopened.ListCharacterConvergencesByIdentity(
            IdentityId,
            Convergences,
            Error));
    TestEqual(
        TEXT("Both original and later Grand Convergence records survive restart"),
        Convergences.Num(),
        2);

    Reopened.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSkillLearningCausalSourceTest,
    "OfflineGame.Progression.SkillLearningRequiresCausalSource",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGSkillLearningCausalSourceTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeProgressionTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    const FString Path = FPaths::Combine(Directory, TEXT("learning.db"));
    FString Error;
    {
        FOGSQLiteWorldStore Store;
        const FOGEntityId Owner = FOGEntityId::NewId();
        if (!TestTrue(TEXT("Open skill store"), Store.Open(Path, Error)) ||
            !TestTrue(TEXT("Persist canonical character"), PersistProgressionEntity(Store, Owner, TEXT("protagonist"), Error))) return false;
        FOGCharacterProgressionService Service(Store);
        FOGEntitySkillRecord Skill;
        Skill.OwnerEntityId = Owner;
        Skill.SkillId = FOGContentId(TEXT("test:skill.learning"));
        Skill.LearnedWorldTick = 10;
        FOGSkillProvenanceRecord Source;
        Source.OwnerEntityId = Owner; Source.SkillId = Skill.SkillId;
        Source.SourceKind = TEXT("observation"); Source.SourceContentOrEntityId = TEXT("test:source.lesson");
        Source.SourceWorldTick = 11;
        TestFalse(TEXT("Reject initial learning with no source"), Service.LearnSkill(Skill, {}, Error));
        TestFalse(TEXT("Reject a future acquisition source"), Service.LearnSkill(Skill, {Source}, Error));
        Source.SourceWorldTick = 8;
        Source.OwnerEntityId = FOGEntityId::NewId();
        TestFalse(TEXT("Reject another character's source"), Service.LearnSkill(Skill, {Source}, Error));
        TArray<FOGEntitySkillRecord> Skills;
        if (!TestTrue(TEXT("Read skills after rejected attempts"), Store.ListEntitySkills(Owner, Skills, Error))) return false;
        TestEqual(TEXT("Failed learning left no skill"), Skills.Num(), 0);
        Source.OwnerEntityId = Owner;
        if (!TestTrue(TEXT("Learn from a prior causal observation"), Service.LearnSkill(Skill, {Source}, Error))) return false;
        TestTrue(TEXT("Identical state replay needs no new source"), Service.LearnSkill(Skill, {}, Error));
        TestTrue(TEXT("Replayed source is idempotent"), Service.LearnSkill(Skill, {Source}, Error));
        FOGEntitySkillRecord Sealed = Skill;
        Sealed.CurrentState = TEXT("sealed");
        TestFalse(TEXT("Reject unsourced state change"), Service.LearnSkill(Sealed, {}, Error));
        Source.SourceKind = TEXT("mechanic"); Source.SourceContentOrEntityId = TEXT("test:effect.seal");
        Source.SourceWorldTick = 20;
        if (!TestTrue(TEXT("Explicit causal state transition"), Service.LearnSkill(Sealed, {Source}, Error)) ||
            !TestTrue(TEXT("Read persisted state"), Store.ListEntitySkills(Owner, Skills, Error))) return false;
        if (!TestEqual(TEXT("One canonical skill"), Skills.Num(), 1)) return false;
        TestEqual(TEXT("Explicit seal recorded"), Skills[0].CurrentState, Sealed.CurrentState);
        TestEqual(TEXT("Acquisition time unchanged"), Skills[0].LearnedWorldTick, Skill.LearnedWorldTick);
        FOGSkillProvenanceRecord OldLesson = Source;
        OldLesson.SourceKind = TEXT("observation");
        OldLesson.SourceContentOrEntityId = TEXT("test:source.lesson");
        OldLesson.SourceWorldTick = 8;
        TestFalse(TEXT("Original lesson replay cannot remove a later seal"), Service.LearnSkill(Skill, {OldLesson}, Error));
        OldLesson.SourceWorldTick = 21;
        TestFalse(TEXT("Retimestamped old source cannot remove a seal"), Service.LearnSkill(Skill, {OldLesson}, Error));
        FOGSkillProvenanceRecord StaleLesson = OldLesson;
        StaleLesson.SourceContentOrEntityId = TEXT("test:source.stale");
        StaleLesson.SourceWorldTick = 19;
        TestFalse(TEXT("Previously unrecorded stale source cannot remove a seal"), Service.LearnSkill(Skill, {StaleLesson}, Error));
        if (!TestTrue(TEXT("Read skill after rejected stale transitions"), Store.ListEntitySkills(Owner, Skills, Error)) ||
            !TestEqual(TEXT("One skill remains"), Skills.Num(), 1)) return false;
        TestEqual(TEXT("Seal survives stale transitions"), Skills[0].CurrentState, Sealed.CurrentState);
        TArray<FOGSkillProvenanceRecord> Sources;
        if (!TestTrue(TEXT("Read original and subsequent source"), Store.ListSkillProvenance(Owner, Skill.SkillId, Sources, Error))) return false;
        TestEqual(TEXT("Two distinct sources retained"), Sources.Num(), 2);
        FOGSkillProvenanceRecord Unseal = Source;
        Unseal.SourceContentOrEntityId = TEXT("test:effect.unseal");
        Unseal.SourceWorldTick = 22;
        if (!TestTrue(TEXT("New causal restoration remains possible"), Service.LearnSkill(Skill, {Unseal}, Error)) ||
            !TestTrue(TEXT("Read explicitly restored skill"), Store.ListEntitySkills(Owner, Skills, Error)) ||
            !TestEqual(TEXT("Still one skill"), Skills.Num(), 1)) return false;
        TestEqual(TEXT("Restored only by a new source"), Skills[0].CurrentState, Skill.CurrentState);
        TestEqual(TEXT("Original acquisition remains"), Skills[0].LearnedWorldTick, Skill.LearnedWorldTick);
    }
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

#endif
