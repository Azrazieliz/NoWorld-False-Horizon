#include "Runtime/OGFoundationCharacterRuntime.h"
#include "World/OGItemDurabilityState.h"
#include "Persistence/OGSQLiteWorldStore.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
struct FCharacterRuntimeFixture
{
    FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
    FOGSQLiteWorldStore Store;
    FOGEntityId Character = FOGEntityId::NewId();
    FOGEntityId Source = FOGEntityId::NewId();
    FOGFoundationCharacterContext Context;
    FString Error;
    bool Open()
    {
        Context.EntityId = Character;
        return Store.Open(FPaths::Combine(Directory, TEXT("character.db")), Error) &&
            Store.UpsertEntity(Character, FName(TEXT("ruler")), 0, TEXT("{\"custom_history\":\"preserved\"}"), Error) &&
            Store.UpsertEntity(Source, FName(TEXT("witness")), 0, TEXT("{}"), Error);
    }
    ~FCharacterRuntimeFixture()
    {
        Store.Close();
        IFileManager::Get().DeleteDirectory(*Directory, false, true);
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGFoundationPhysicalSubjectLifetimeTest,
    "OfflineGame.Foundation.Character.PhysicalMutationRequiresLiveOwnedBody",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGFoundationPhysicalSubjectLifetimeTest::RunTest(const FString&)
{
    FCharacterRuntimeFixture F;
    if (!F.Open()) { AddError(F.Error); return false; }
    FOGFoundationCharacterRuntime Runtime(F.Store);
    FOGCharacterManifestationRecord Copy;
    Copy.ManifestationId = FOGEntityId::NewId(); Copy.OwningRulerId = F.Character;
    Copy.IdentityId = FOGContentId(TEXT("test:identity.physical"));
    Copy.ActiveVersionId = FOGContentId(TEXT("test:version.physical"));
    Copy.CurrentRarity = TEXT("MR"); Copy.AcquisitionWorldTick = 8;
    FOGFoundationCharacterContext Context;
    Context.EntityId = Copy.ManifestationId;
    if (!F.Store.UpsertEntity(Copy.ManifestationId, TEXT("character_manifestation"), 0, TEXT("{}"), F.Error))
    { AddError(F.Error); return false; }
    TestFalse(TEXT("An untyped shell cannot be controlled as an independent NPC"),
        Runtime.SetInjury(Context, TEXT("wounded"), 5000, F.Source, 0, F.Error));
    if (!F.Store.UpsertCharacterManifestation(Copy, 0, F.Error)) { AddError(F.Error); return false; }
    Context.OwnerEntityId = F.Character;
    TestFalse(TEXT("Future acquisition cannot authorize injury"),
        Runtime.SetInjury(Context, TEXT("wounded"), 5000, F.Source, 7, F.Error));
    if (!TestTrue(TEXT("Live body accepts physical injury at acquisition"),
        Runtime.SetInjury(Context, TEXT("wounded"), 5000, F.Source, 8, F.Error))) return false;
    if (!F.Store.SetManifestationLifecycle(Copy.ManifestationId, TEXT("converged"), F.Error))
    { AddError(F.Error); return false; }
    TestFalse(TEXT("Retired body cannot be physically restored"),
        Runtime.RestoreInjury(Context, F.Source, 9, F.Error));
    FOGFoundationCharacterPhysicalProjection History;
    if (!TestTrue(TEXT("Retained physical history remains readable"),
        Runtime.ProjectPhysicalState(Context, History, F.Error))) return false;
    TestTrue(TEXT("Retained injury was not rewritten"), History.EntityStateJson.Contains(TEXT("wounded")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGFoundationCharacterDialogueTest,
    "OfflineGame.Foundation.Character.LocalDialogueUsesBeliefAndCannotRewriteFacts",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGFoundationCharacterDialogueTest::RunTest(const FString& Parameters)
{
    FCharacterRuntimeFixture F;
    if (!TestTrue(TEXT("Open canonical fixture"), F.Open())) return false;
    FOGFoundationCharacterRuntime Runtime(F.Store);
    FOGKnowledgeFactRecord Fact;
    Fact.FactKey = FName(TEXT("local_report"));
    Fact.SubjectEntityId = F.Source;
    Fact.SourceEntityId = F.Source;
    Fact.ConfidenceBps = 3500;
    Fact.BeliefState = FName(TEXT("rumored"));
    Fact.ValueJson = TEXT("{\"claim\":\"witness_report\"}");
    TestTrue(TEXT("Record sourced subjective knowledge"), Runtime.RecordKnowledge(F.Context, Fact, 10, F.Error));
    FOGSemanticMemoryRecord Memory;
    Memory.MemoryTypeId = FOGContentId(TEXT("test:memory.report"));
    Memory.SubjectEntityId = F.Source; Memory.SalienceBps = 7000;
    Memory.StateJson = TEXT("{\"summary\":\"received_report\"}");
    TestTrue(TEXT("Store structured memory"), Runtime.RecordMemory(F.Context, Memory, 10, F.Error));
    const FOGContentId Tier(TEXT("test:tier.named"));
    TestTrue(TEXT("Promote existing canonical individual"), Runtime.PromoteNpc(F.Context,
        Tier, FOGEntityId(), TEXT("{}"), 11, F.Error));
    FOGFoundationDialogueLine Rumor;
    Rumor.LineId = FOGContentId(TEXT("test:dialogue.rumor"));
    Rumor.Text = TEXT("I have heard a report.");
    Rumor.RequiredKnowledgeKey = Fact.FactKey;
    Rumor.RequiredBeliefState = Fact.BeliefState;
    Rumor.KnowledgeSubjectId = F.Source;
    Rumor.MinimumConfidenceBps = 3000;
    Rumor.RequiredSimulationTier = Tier;
    Rumor.RequiredMemoryTypeId = Memory.MemoryTypeId;
    Rumor.MinimumMemorySalienceBps = 5000;
    FOGFoundationDialogueLine Certain = Rumor;
    Certain.LineId = FOGContentId(TEXT("test:dialogue.certain"));
    Certain.Text = TEXT("The report is certain.");
    Certain.MinimumConfidenceBps = 9000;
    TArray<FOGFoundationDialogueLine> Pool = { Certain, Rumor };
    FOGFoundationDialogueProjection Dialogue;
    TestTrue(TEXT("Invalid generated selection falls back locally"),
        Runtime.SelectGeneratedDialogueLine(F.Context, Pool, Certain.LineId, 7, Dialogue, F.Error));
    TestEqual(TEXT("Only knowledge-compatible authored line selected"), Dialogue.LineId.ToString(), Rumor.LineId.ToString());
    TestTrue(TEXT("Fallback reports local selection"), Dialogue.bUsedLocalFallback);
    TestEqual(TEXT("Relevant structured memory retrieved"), Dialogue.RetrievedMemories.Num(), 1);
    FOGFoundationCharacterProjection Character;
    TestTrue(TEXT("Promoted entity retains canonical identity"), Runtime.Project(F.Context, Character, F.Error));
    TestEqual(TEXT("Promotion uses same individual"), Character.Context.EntityId.ToString(), F.Character.ToString());
    TestTrue(TEXT("Promotion retains meaningful history"), Character.EntityStateJson.Contains(TEXT("custom_history")));
    FOGKnowledgeFactRecord Stored;
    bool Found = false;
    TestTrue(TEXT("Read retained subjective fact"),
        F.Store.TryReadKnowledgeFact(F.Character, Fact.FactKey, F.Source, Found, Stored, F.Error));
    TestEqual(TEXT("Generated candidate cannot change confidence"), Stored.ConfidenceBps, 3500);
    TestEqual(TEXT("Generated candidate cannot change facts"), Stored.ValueJson, Fact.ValueJson);
    TestEqual(TEXT("Knowledge retains source"), Stored.SourceEntityId.ToString(), F.Source.ToString());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGFoundationCharacterEquipmentTest,
    "OfflineGame.Foundation.Character.BreakRestoreAndPresentationPreserveCanonicalHistory",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGFoundationCharacterEquipmentTest::RunTest(const FString& Parameters)
{
    FCharacterRuntimeFixture F;
    if (!TestTrue(TEXT("Open canonical fixture"), F.Open())) return false;
    FOGFoundationCharacterRuntime Runtime(F.Store);
    FOGEntityId Item;
    TestTrue(TEXT("Acquire item in canonical inventory"), Runtime.AcquireItem(F.Context,
        FOGContentId(TEXT("test:item.neutral_tool")), FOGContentId(), FOGContentId(), 1, Item, F.Error));
    FOGEquipmentSlotValidator Compatible = [](const FOGEntityId&, const FOGContentId&,
        const FOGItemInstanceRecord&, FString& Error) { Error.Reset(); return true; };
    const FOGContentId Slot(TEXT("test:slot.hand"));
    TestTrue(TEXT("Equip with authored compatibility"), Runtime.Equip(F.Context, Slot, Item, Compatible, F.Error));
    bool Found=false; FOGItemInstanceRecord Stored;
    if (!F.Store.TryReadItemInstance(Item,Found,Stored,F.Error) || !Found) return false;
    const auto Original=Stored;
    Stored.DurabilityStateJson=TEXT("{\"condition_bps\":9999.5}");
    if (!F.Store.UpsertItemInstance(Stored,1,F.Error)) return false;
    FOGFoundationCharacterPhysicalProjection Physical;
    TestFalse(TEXT("Malformed bound durability cannot provide physical capabilities"),
        Runtime.ProjectPhysicalState(F.Context,Physical,F.Error));
    TestFalse(TEXT("Malformed durability cannot be silently rounded by damage"),
        Runtime.DamageEquipment(F.Context,Item,1,F.Source,1,F.Error));
    TestFalse(TEXT("Binding service rejects malformed durability even with a permissive slot callback"),
        FOGInventoryEquipmentService(F.Store).EquipItem(F.Character,Slot,Item,Compatible,F.Error));
    Stored=Original; Stored.DurabilityStateJson=TEXT("{\"condition_bps\":5000,\"broken\":true,\"retained\":71}");
    if (!F.Store.UpsertItemInstance(Stored,1,F.Error) ||
        !Runtime.DamageEquipment(F.Context,Item,100,F.Source,1,F.Error) ||
        !F.Store.TryReadItemInstance(Item,Found,Stored,F.Error) || !Found) return false;
    FOGItemDurabilityState State;
    TestTrue(TEXT("Damage cannot repair a structurally broken item or erase unrelated state"),
        FOGItemDurabilityState::Read(Stored.DurabilityStateJson,State,F.Error) &&
        State.bBroken && State.ConditionBps==4900 && Stored.DurabilityStateJson.Contains(TEXT("retained")));
    TestFalse(TEXT("Broken item cannot bypass the common binding service"),
        FOGInventoryEquipmentService(F.Store).EquipItem(F.Character,Slot,Item,Compatible,F.Error));
    if (!F.Store.UpsertItemInstance(Original,1,F.Error) ||
        !Runtime.Equip(F.Context,Slot,Item,Compatible,F.Error)) return false;
    TestTrue(TEXT("Break item without deleting its identity"), Runtime.DamageEquipment(F.Context,
        Item, 10000, F.Source, 2, F.Error));
    FOGFoundationCharacterProjection P;
    TestTrue(TEXT("Project canonical broken inventory"), Runtime.Project(F.Context, P, F.Error));
    TestEqual(TEXT("Broken item removed from functional equipment"), P.Equipment.Num(), 0);
    TestEqual(TEXT("Persistent inventory still contains item"), P.Inventory.Num(), 1);
    TestFalse(TEXT("Broken item cannot be equipped"), Runtime.Equip(F.Context, Slot, Item, Compatible, F.Error));
    TestTrue(TEXT("Restore condition while retaining item"), Runtime.RestoreEquipment(F.Context,
        Item, 5000, F.Source, 3, F.Error));
    TestTrue(TEXT("Restored item can be equipped"), Runtime.Equip(F.Context, Slot, Item, Compatible, F.Error));
    FOGManifestationPresentationStateRecord Presentation;
    Presentation.OutfitStateJson = TEXT("{\"layers\":[{\"id\":\"test:layer.outer\",\"condition_bps\":8500}]}");
    Presentation.PresentationVariantStateJson = TEXT("{\"hairstyle\":\"test:hair.neutral\"}");
    constexpr int64 WardrobeTick = 9007199254740993LL;
    TestTrue(TEXT("Protagonist uses canonical entity presentation"),
        Runtime.SetPresentation(F.Context, Presentation, WardrobeTick, F.Error));
    auto StalePresentation = Presentation;
    StalePresentation.OutfitStateJson = TEXT("{\"stale\":true}");
    TestFalse(TEXT("Direct protagonist outfit cannot overwrite at a stale exact tick"),
        Runtime.SetPresentation(F.Context, StalePresentation, WardrobeTick - 1, F.Error));
    constexpr int64 InjuryTick = 9007199254740993LL;
    TestTrue(TEXT("Injury uses existing canonical entity"), Runtime.SetInjury(F.Context,
        FName(TEXT("wounded")), 2500, F.Source, InjuryTick, F.Error));
    TestFalse(TEXT("Restore cannot precede exact retained injury date"),
        Runtime.RestoreInjury(F.Context, F.Source, InjuryTick - 1, F.Error));
    TestTrue(TEXT("Another valid same-tick injury is not suppressed"), Runtime.SetInjury(F.Context,
        FName(TEXT("wounded")), 5000, F.Source, InjuryTick, F.Error));
    TestTrue(TEXT("Project retained presentation and injury"), Runtime.Project(F.Context, P, F.Error));
    TestTrue(TEXT("Existing entity history survives"), P.EntityStateJson.Contains(TEXT("custom_history")));
    TestTrue(TEXT("Existing presentation survives injury"), P.bHasPresentation);
    TestEqual(TEXT("Layer data retained"), P.Presentation.OutfitStateJson, Presentation.OutfitStateJson);
    TestTrue(TEXT("Item provenance survives break and restore"), P.Inventory.Num() == 1 &&
        P.Inventory[0].HistoryStateJson.Contains(TEXT("damaged")) && P.Inventory[0].HistoryStateJson.Contains(TEXT("restored")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGFoundationCharacterCraftTest,
    "OfflineGame.Foundation.Character.KnownCraftCostsAreAtomicAndKnowledgeGated",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGFoundationCharacterCraftTest::RunTest(const FString& Parameters)
{
    FCharacterRuntimeFixture F;
    if (!TestTrue(TEXT("Open canonical fixture"), F.Open())) return false;
    FOGFoundationCharacterRuntime Runtime(F.Store);
    FOGKnowledgeFactRecord Fact;
    Fact.FactKey = FName(TEXT("knows_recipe")); Fact.SourceEntityId = F.Source;
    TestTrue(TEXT("Record recipe knowledge"), Runtime.RecordKnowledge(F.Context, Fact, 1, F.Error));
    const FOGContentId Material(TEXT("test:resource.material"));
    TestTrue(TEXT("Set actual material stock"), F.Store.SetResourceBalance(F.Character, Material, 4, F.Error));
    FOGFoundationKnownRecipe Recipe;
    Recipe.RecipeId = FOGContentId(TEXT("test:recipe.neutral_tool"));
    Recipe.RequiredKnowledgeKey = Fact.FactKey;
    Recipe.OutputDefinitionId = FOGContentId(TEXT("test:item.neutral_tool"));
    FOGFoundationCraftCost Cost; Cost.ResourceId = Material; Cost.Amount = 5;
    Recipe.Costs.Add(Cost);
    FOGEntityId Item;
    TestFalse(TEXT("Insufficient stock refuses crafting"), Runtime.CraftKnown(F.Context, Recipe, 2, Item, F.Error));
    int64 Balance = 0; bool Found = false;
    F.Store.TryReadResourceBalance(F.Character, Material, Found, Balance, F.Error);
    TestEqual(TEXT("Failed craft leaves all materials intact"), Balance, static_cast<int64>(4));
    Recipe.Costs[0].Amount = 3;
    TestTrue(TEXT("Known craft succeeds from actual stock"), Runtime.CraftKnown(F.Context, Recipe, 3, Item, F.Error));
    F.Store.TryReadResourceBalance(F.Character, Material, Found, Balance, F.Error);
    TestEqual(TEXT("Known craft consumes authored cost"), Balance, static_cast<int64>(1));
    FOGFoundationCharacterProjection P;
    TestTrue(TEXT("Project persisted crafted item"), Runtime.Project(F.Context, P, F.Error));
    TestEqual(TEXT("Exactly one output item"), P.Inventory.Num(), 1);
    TestTrue(TEXT("Output retains recipe provenance"), P.Inventory.Num() == 1 && P.Inventory[0].HistoryStateJson.Contains(TEXT("recipe_id")));
    return true;
}
#endif
