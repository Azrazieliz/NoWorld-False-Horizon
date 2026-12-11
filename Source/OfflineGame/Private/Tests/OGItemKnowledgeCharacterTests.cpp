#include "Content/OGContentManifest.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGInventoryEquipmentService.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
FString MakeCharacterStateTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
}

bool PersistTestEntity(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& Id,
    FName Kind,
    FString& Error)
{
    return Store.UpsertEntity(
        Id,
        Kind,
        0,
        TEXT("{}"),
        Error);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGItemAffinityProficiencyPresentationTest,
    "OfflineGame.Items.AffinityProficiencyTransferAndPresentationRemainDistinct",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGItemAffinityProficiencyPresentationTest::RunTest(
    const FString& Parameters)
{
    const FString Directory = MakeCharacterStateTestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("items.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(TEXT("Open schema-14 database"), Store.Open(DatabasePath, Error));
    TestEqual(TEXT("Schema version is current"), Store.GetSchemaVersion(Error), FOGSQLiteWorldStore::LatestSchemaVersion());

    const FOGEntityId OwnerA = FOGEntityId::NewId();
    const FOGEntityId OwnerB = FOGEntityId::NewId();
    const FOGEntityId RulerId = FOGEntityId::NewId();
    TestTrue(TEXT("Persist owner A"), PersistTestEntity(Store, OwnerA, FName(TEXT("character")), Error));
    TestTrue(TEXT("Persist owner B"), PersistTestEntity(Store, OwnerB, FName(TEXT("character")), Error));
    TestTrue(TEXT("Persist Ruler"), PersistTestEntity(Store, RulerId, FName(TEXT("ruler")), Error));

    FOGInventoryEquipmentService Items(Store);

    FOGEntityId ItemId;
    TestTrue(
        TEXT("Create persistent item"),
        Items.CreateItem(
            OwnerA,
            FOGContentId(TEXT("test:item.ancestral_blade")),
            FOGContentId(TEXT("test:rank.sr")),
            FOGContentId(TEXT("test:quality.ancient")),
            10,
            ItemId,
            Error));

    FOGItemOwnerAffinityRecord AffinityA;
    AffinityA.ItemId = ItemId;
    AffinityA.OwnerEntityId = OwnerA;
    AffinityA.AffinityValue = 850;
    AffinityA.MilestoneId = FOGContentId(TEXT("test:affinity.bonded"));
    AffinityA.UpdatedWorldTick = 11;
    AffinityA.StateJson = TEXT("{\"memory\":\"first_wielder\"}");
    TestTrue(TEXT("Persist owner-specific item affinity"), Store.UpsertItemOwnerAffinity(AffinityA, Error));

    FOGEquipmentProficiencyRecord ProficiencyA;
    ProficiencyA.OwnerEntityId = OwnerA;
    ProficiencyA.ProficiencyId = FOGContentId(TEXT("test:proficiency.swordsmanship"));
    ProficiencyA.ProficiencyValue = 4200;
    ProficiencyA.GradeId = FOGContentId(TEXT("test:proficiency_grade.adept"));
    ProficiencyA.UpdatedWorldTick = 11;
    TestTrue(TEXT("Persist independent equipment proficiency"), Items.SetProficiency(ProficiencyA, Error));
    FOGEquipmentProficiencyRecord Backdated = ProficiencyA;
    Backdated.UpdatedWorldTick = 10;
    Backdated.ProficiencyValue = 4700;
    TestFalse(TEXT("Reject backdated equipment practice without losing the saved grade"), Items.SetProficiency(Backdated, Error));

    TestTrue(
        TEXT("Equip item before ownership transfer"),
        Items.EquipItem(
            OwnerA,
            FOGContentId(TEXT("test:slot.main_hand")),
            ItemId,
            [](
                const FOGEntityId&,
                const FOGContentId&,
                const FOGItemInstanceRecord&,
                FString& OutError)
            {
                OutError.Reset();
                return true;
            },
            Error));

    FOGInventoryContainerRecord Container;
    Container.ContainerId = FOGEntityId::NewId();
    Container.OwnerEntityId = OwnerA;
    Container.ContainerTypeId =
        FOGContentId(TEXT("test:container.personal"));
    TestTrue(
        TEXT("Persist former-owner inventory container"),
        Store.UpsertInventoryContainer(
            Container,
            12,
            Error));

    FOGContainerContentRecord Contained;
    Contained.ContainerId = Container.ContainerId;
    Contained.ItemId = ItemId;
    Contained.Amount = 1;
    TestTrue(
        TEXT("Place item in former-owner inventory container"),
        Store.UpsertContainerContent(
            Contained,
            Error));

    TestTrue(
        TEXT("Transfer applies item-authored affinity behavior"),
        Items.TransferItem(
            ItemId,
            OwnerB,
            20,
            [](
                const FOGItemInstanceRecord& ItemBefore,
                const FOGEntityId& NewOwner,
                const FOGItemOwnerAffinityRecord* Existing,
                int64 WorldTick,
                FOGItemOwnerAffinityRecord& OutAffinity,
                FString& OutError)
            {
                OutError.Reset();
                OutAffinity.ItemId = ItemBefore.ItemId;
                OutAffinity.OwnerEntityId = NewOwner;
                OutAffinity.AffinityValue = Existing ? Existing->AffinityValue : 75;
                OutAffinity.MilestoneId = FOGContentId(TEXT("test:affinity.new_wielder"));
                OutAffinity.UpdatedWorldTick = WorldTick;
                OutAffinity.StateJson = TEXT("{\"transfer_rule\":\"definition_authored\"}");
                return true;
            },
            Error));

    bool bFound = false;
    FOGItemInstanceRecord ItemAfter;
    TestTrue(TEXT("Read transferred item"), Store.TryReadItemInstance(ItemId, bFound, ItemAfter, Error));
    TestTrue(TEXT("Transferred item survives"), bFound);
    TestTrue(TEXT("Item owner changed"), ItemAfter.OwnerEntityId == OwnerB);
    TestTrue(TEXT("Item history was preserved"), ItemAfter.HistoryStateJson.Contains(TEXT("created")));

    FOGItemOwnerAffinityRecord OldAffinity;
    bFound = false;
    TestTrue(TEXT("Read former-owner affinity history"), Store.TryReadItemOwnerAffinity(ItemId, OwnerA, bFound, OldAffinity, Error));
    TestTrue(TEXT("Former-owner affinity remains historical state"), bFound);
    TestEqual(TEXT("Former-owner affinity is unchanged"), OldAffinity.AffinityValue, static_cast<int64>(850));

    FOGItemOwnerAffinityRecord NewAffinity;
    bFound = false;
    TestTrue(TEXT("Read new-owner affinity"), Store.TryReadItemOwnerAffinity(ItemId, OwnerB, bFound, NewAffinity, Error));
    TestTrue(TEXT("New-owner affinity exists"), bFound);
    TestEqual(TEXT("Authored transfer rule controls new affinity"), NewAffinity.AffinityValue, static_cast<int64>(75));

    TArray<FOGEquipmentBindingRecord> FormerBindings;
    TestTrue(
        TEXT("Read former wearer equipment after transfer"),
        Store.ListEquipmentBindings(
            OwnerA,
            FormerBindings,
            Error));
    TestTrue(
        TEXT("Ownership transfer clears stale equipment bindings"),
        FormerBindings.IsEmpty());

    TArray<FOGContainerContentRecord> FormerContainerContents;
    TestTrue(
        TEXT("Read former-owner container contents after transfer"),
        Store.ListContainerContents(
            Container.ContainerId,
            FormerContainerContents,
            Error));
    TestTrue(
        TEXT("Ownership transfer clears stale container membership"),
        FormerContainerContents.IsEmpty());

    FOGEquipmentProficiencyRecord PersistedProficiency;
    bFound = false;
    TestTrue(
        TEXT("Read proficiency by authored identity"),
        Store.TryReadEquipmentProficiency(
            OwnerA,
            FOGContentId(TEXT("test:proficiency.swordsmanship")),
            bFound,
            PersistedProficiency,
            Error));
    TestTrue(TEXT("Proficiency remains independent from item transfer"), bFound);
    TestEqual(TEXT("Proficiency value persists"), PersistedProficiency.ProficiencyValue, static_cast<int64>(4200));

    FOGCharacterManifestationRecord Manifestation;
    Manifestation.ManifestationId = FOGEntityId::NewId();
    Manifestation.OwningRulerId = RulerId;
    Manifestation.IdentityId = FOGContentId(TEXT("test:identity.adult_heroine"));
    Manifestation.ActiveVersionId = FOGContentId(TEXT("test:version.base"));
    Manifestation.Level = 1;
    Manifestation.AcquisitionWorldTick = 30;
    Manifestation.LifecycleState = FName(TEXT("active"));
    TestTrue(TEXT("Persist Manifestation"), Store.UpsertCharacterManifestation(Manifestation, 30, Error));

    FOGManifestationPresentationStateRecord Presentation;
    Presentation.ManifestationId = Manifestation.ManifestationId;
    Presentation.SelectedSkinId = FOGContentId(TEXT("test:skin.ceremonial"));
    Presentation.OutfitStateJson = TEXT("{\"outfit\":\"ceremonial\"}");
    Presentation.UpdatedWorldTick = 31;
    TestTrue(TEXT("Persist presentation-only skin state"), Items.SetPresentationState(Presentation, Error));

    FOGCharacterManifestationRecord ManifestationAfterSkin;
    bFound = false;
    TestTrue(TEXT("Read Manifestation after Skin selection"), Store.TryReadCharacterManifestation(Manifestation.ManifestationId, bFound, ManifestationAfterSkin, Error));
    TestTrue(TEXT("Manifestation still exists"), bFound);
    TestTrue(
        TEXT("Presentation skin did not fabricate a gameplay Version"),
        ManifestationAfterSkin.ActiveVersionId == Manifestation.ActiveVersionId);

    Store.Close();

    FOGSQLiteWorldStore Reopened;
    TestTrue(TEXT("Reopen item-state database"), Reopened.Open(DatabasePath, Error));
    FOGManifestationPresentationStateRecord PersistedPresentation;
    bFound = false;
    TestTrue(TEXT("Read Skin after restart"), Reopened.TryReadManifestationPresentationState(Manifestation.ManifestationId, bFound, PersistedPresentation, Error));
    TestTrue(TEXT("Skin state survives restart"), bFound);
    TestTrue(TEXT("Selected Skin survives restart"), PersistedPresentation.SelectedSkinId == Presentation.SelectedSkinId);

    Reopened.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGKnowledgePromotionAdultHeroicStateTest,
    "OfflineGame.Characters.KnowledgePromotionAdultRuntimeAndHeroicRecords",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGKnowledgePromotionAdultHeroicStateTest::RunTest(
    const FString& Parameters)
{
    const FString Directory = MakeCharacterStateTestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("character_world.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));

    const FOGEntityId NpcId = FOGEntityId::NewId();
    const FOGEntityId ObserverId = FOGEntityId::NewId();
    TestTrue(TEXT("Persist NPC"), PersistTestEntity(Store, NpcId, FName(TEXT("npc")), Error));
    TestTrue(TEXT("Persist observer"), PersistTestEntity(Store, ObserverId, FName(TEXT("character")), Error));

    FOGWorldEvent RumorEvent;
    RumorEvent.EventId = FOGEntityId::NewId();
    RumorEvent.EventType = FName(TEXT("rumor.heard"));
    RumorEvent.WorldTick = 10;
    RumorEvent.PrimaryEntity = NpcId;
    RumorEvent.PayloadJson = TEXT("{\"claim\":\"hidden_gate\"}");
    TestTrue(TEXT("Persist rumor source event"), Store.AppendWorldEvent(RumorEvent, Error));

    FOGWorldEvent DeathEvent;
    DeathEvent.EventId = FOGEntityId::NewId();
    DeathEvent.EventType = FName(TEXT("character.death"));
    DeathEvent.WorldTick = 40;
    DeathEvent.PrimaryEntity = NpcId;
    DeathEvent.PayloadJson = TEXT("{\"canonical\":true}");
    DeathEvent.bChronicleEligible = true;
    TestTrue(TEXT("Persist canonical death event"), Store.AppendWorldEvent(DeathEvent, Error));

    FOGCharacterWorldStateService Service(Store);

    FOGKnowledgeFactRecord Fact;
    Fact.OwnerEntityId = ObserverId;
    Fact.FactKey = FName(TEXT("hidden_gate_location"));
    Fact.SubjectEntityId = NpcId;
    Fact.ValueJson = TEXT("{\"region\":\"north\"}");
    Fact.LearnedWorldTick = 11;
    Fact.UpdatedWorldTick = 12;
    Fact.BeliefState = FName(TEXT("suspected"));
    Fact.ConfidenceBps = 3500;
    Fact.SourceEntityId = NpcId;
    Fact.SourceEventId = RumorEvent.EventId;
    Fact.bHasEvidenceWorldTick = true;
    Fact.EvidenceWorldTick = 10;
    Fact.LanguageContextId = FOGContentId(TEXT("test:language.old_imperial"));
    TestTrue(TEXT("Persist subjective knowledge fact"), Service.RecordKnowledge(Fact, Error));

    FOGEntityLanguageRecord Language;
    Language.EntityId = ObserverId;
    Language.LanguageId = FOGContentId(TEXT("test:language.old_imperial"));
    Language.SpokenProficiencyBps = 2500;
    Language.WrittenProficiencyBps = 7000;
    TestTrue(TEXT("Persist separate spoken/written language ability"), Service.RecordLanguage(Language, Error));

    FOGSemanticMemoryRecord Memory;
    Memory.MemoryId = FOGEntityId::NewId();
    Memory.OwnerEntityId = ObserverId;
    Memory.SubjectEntityId = NpcId;
    Memory.SourceEventId = RumorEvent.EventId;
    Memory.MemoryTypeId = FOGContentId(TEXT("test:memory.rumor"));
    Memory.SalienceBps = 6000;
    Memory.StateJson = TEXT("{\"semantic_summary\":\"npc mentioned hidden northern gate\"}");
    TestTrue(TEXT("Persist bounded semantic memory"), Service.RecordSemanticMemory(Memory, 12, Error));

    TestTrue(
        TEXT("Promote NPC without replacing canonical entity"),
        Service.PromoteNpc(
            NpcId,
            FOGContentId(TEXT("test:simulation_tier.named")),
            20,
            RumorEvent.EventId,
            TEXT("{\"portrait_package\":\"test:npc.named\"}"),
            Error));

    bool bFound = false;
    FName Kind = NAME_None;
    FString EntityState;
    int64 Revision = -1;
    TestTrue(TEXT("Read promoted canonical entity"), Store.TryReadEntity(NpcId, bFound, Kind, EntityState, Revision, Error));
    TestTrue(TEXT("Promoted NPC retains original entity ID"), bFound);
    TestEqual(TEXT("Promotion does not replace entity kind/history"), Kind, FName(TEXT("npc")));

    FOGNpcPromotionStateRecord Promotion;
    bFound = false;
    TestTrue(TEXT("Read promotion metadata"), Store.TryReadNpcPromotionState(NpcId, bFound, Promotion, Error));
    TestTrue(TEXT("Promotion state exists"), bFound);
    TestTrue(TEXT("Promotion is attached to same entity"), Promotion.EntityId == NpcId);

    FOGCharacterAdultRuntimeStateRecord AdultRuntime;
    AdultRuntime.CharacterEntityId = NpcId;
    AdultRuntime.CurrentProfileVariantId = FOGContentId(TEXT("test:adult_profile.contextual"));
    AdultRuntime.MutableContextStateJson = TEXT("{\"expression\":\"reserved\",\"preference_context\":\"private\"}");
    AdultRuntime.UpdatedWorldTick = 25;
    TestTrue(TEXT("Persist mutable adult context without maturity gate"), Service.SetAdultRuntimeContext(AdultRuntime, Error));

    FOGEntityId RejectedRecord;
    const FOGContentId HeroicIdentity(TEXT("test:identity.heroic_npc"));
    const FOGContentId HeroicPattern(TEXT("test:heroic_pattern.last_stand"));
    TestFalse(TEXT("A rumor cannot authorize Heroification"),
        Service.CreateHeroicRecord(NpcId, HeroicIdentity, RumorEvent.EventId,
            HeroicPattern, 41, RejectedRecord, Error));
    TestFalse(TEXT("Another character's death cannot authorize Heroification"),
        Service.CreateHeroicRecord(ObserverId, HeroicIdentity, DeathEvent.EventId,
            HeroicPattern, 41, RejectedRecord, Error));
    TestFalse(TEXT("Heroification cannot precede death"),
        Service.CreateHeroicRecord(NpcId, HeroicIdentity, DeathEvent.EventId,
            HeroicPattern, 39, RejectedRecord, Error));

    FOGEntityId HeroicRecordId;
    TestTrue(
        TEXT("Create Heroic Record from canonical death"),
        Service.CreateHeroicRecord(
            NpcId,
            FOGContentId(TEXT("test:identity.heroic_npc")),
            DeathEvent.EventId,
            FOGContentId(TEXT("test:heroic_pattern.last_stand")),
            41,
            HeroicRecordId,
            Error));

    FOGHeroicRecord Heroic;
    bFound = false;
    TestTrue(TEXT("Read Heroic Record"), Store.TryReadHeroicRecord(HeroicRecordId, bFound, Heroic, Error));
    TestTrue(TEXT("Heroic Record persists"), bFound);
    TestTrue(TEXT("Heroic Record points to canonical source death"), Heroic.DeathEventId == DeathEvent.EventId);
    TestTrue(TEXT("Heroic creation preserves source entity identity"), Heroic.SourceWorldEntityId == NpcId);
    FOGHeroicRecord Colliding = Heroic;
    Colliding.RecordId = ObserverId;
    TestFalse(TEXT("Valid death evidence cannot replace an unrelated canonical entity"),
        Store.UpsertHeroicRecord(Colliding, Colliding.CreatedWorldTick, Error));
    FName ObserverKind;
    FString ObserverState;
    int64 ObserverRevision = 0;
    TestTrue(TEXT("Observer entity survives a colliding Heroic Record request"),
        Store.TryReadEntity(ObserverId, bFound, ObserverKind, ObserverState, ObserverRevision, Error) && bFound);
    TestEqual(TEXT("Observer keeps its original entity kind"), ObserverKind, FName(TEXT("character")));
    FOGHeroicRecord Retargeted = Heroic;
    Retargeted.IdentityId = FOGContentId(TEXT("test:identity.unrelated"));
    TestFalse(TEXT("Heroic origin cannot be rewritten"),
        Store.UpsertHeroicRecord(Retargeted, Retargeted.CreatedWorldTick, Error));
    TestTrue(TEXT("Read retained Heroic origin"), Store.TryReadHeroicRecord(HeroicRecordId, bFound, Heroic, Error));
    TestTrue(TEXT("Rejected rewrite preserves Identity"), Heroic.IdentityId == HeroicIdentity);

    FOGKnowledgeFactRecord PersistedFact;
    bFound = false;
    TestTrue(
        TEXT("Read knowledge fact with epistemic provenance"),
        Store.TryReadKnowledgeFact(
            ObserverId,
            FName(TEXT("hidden_gate_location")),
            NpcId,
            bFound,
            PersistedFact,
            Error));
    TestTrue(TEXT("Knowledge fact survives"), bFound);
    TestEqual(TEXT("Belief state survives"), PersistedFact.BeliefState, FName(TEXT("suspected")));
    TestEqual(TEXT("Confidence survives"), PersistedFact.ConfidenceBps, 3500);
    TestTrue(TEXT("Source event provenance survives"), PersistedFact.SourceEventId == RumorEvent.EventId);
    TestTrue(TEXT("Language context survives"), PersistedFact.LanguageContextId == Fact.LanguageContextId);

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGItemRealOwnershipAndUniqueClaimRegression,
    "OfflineGame.Items.D09OwnerEntitlementAndUniquePhysicalEquipment",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)
bool FOGItemRealOwnershipAndUniqueClaimRegression::RunTest(const FString&)
{
    const FString Directory=MakeCharacterStateTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open isolated economy DB"),
        Store.Open(FPaths::Combine(Directory,TEXT("unique_item.db")),Error)))
        return false;
    const FOGEntityId RulerA=FOGEntityId::NewId();
    const FOGEntityId RulerB=FOGEntityId::NewId();
    TestTrue(TEXT("RulerA"),PersistTestEntity(Store,RulerA,TEXT("ruler"),Error));
    TestTrue(TEXT("RulerB"),PersistTestEntity(Store,RulerB,TEXT("ruler"),Error));
    FOGInventoryEquipmentService Equipment(Store);
    FOGEntityId Item;
    TestTrue(TEXT("Create A-owned physical equipment"),
        Equipment.CreateItem(RulerA,FOGContentId(TEXT("test:item.unique_physical")),
        FOGContentId(),FOGContentId(),3,Item,Error));
    const FOGContentId MainHand(TEXT("test:slot.hand"));
    const FOGContentId BackSlot(TEXT("test:slot.back"));
    auto AnatomyAccepts=[](const FOGEntityId&,const FOGContentId&,
            const FOGItemInstanceRecord&,FString&)->bool {return true;};
    TestFalse(TEXT("B cannot equip A's unique item"),
        Equipment.EquipItem(RulerB,MainHand,Item,AnatomyAccepts,Error));
    TestTrue(TEXT("Explicit owner mismatch error"),
        Error.Contains(TEXT("owner mismatch")));
    TestTrue(TEXT("Actual owner can equip physical item"),
        Equipment.EquipItem(RulerA,MainHand,Item,AnatomyAccepts,Error));
    TestFalse(TEXT("Same item cannot appear in second equipment slot"),
        Equipment.EquipItem(RulerA,BackSlot,Item,AnatomyAccepts,Error));
    TestTrue(TEXT("Unique item claim collision reported"),
        Error.Contains(TEXT("already bound")));
    bool bFound=false;
    FOGEquipmentBindingRecord Existing;
    TestTrue(TEXT("Original equipment binding intact"),
        Store.TryReadEquipmentBinding(RulerA,MainHand,bFound,Existing,Error));
    TestTrue(TEXT("Original unique physical item still equipped"),
        bFound && Existing.ItemId==Item);
    IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

#endif
