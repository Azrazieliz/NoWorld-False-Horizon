#include "UObject/Package.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Objects/OGObjectActionService.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Narrative/OGNarrativeKnowledge.h"
#include "Narrative/OGNarrativeJson.h"
#include "Objects/OGObjectOfferDefinition.h"
#include "Combat/OGCombatRewardDefinition.h"
#include "Combat/OGCombatActionJournal.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGInventoryEquipmentService.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"

namespace
{
FOGContentId ObjectTestId(const TCHAR* S) { return FOGContentId(FString(TEXT("test:object_actions."))+S); }
struct FObjectActionFixture
{
    FString Directory=FPaths::ProjectSavedDir()/TEXT("Automation")/FGuid::NewGuid().ToString(EGuidFormats::Digits);
    FString Database=Directory/TEXT("object-actions.db"),Error;
    FOGSQLiteWorldStore Store;
    FOGEntityId Ruler=FOGEntityId::NewId(),Merchant=FOGEntityId::NewId(),Ingredient,Stock;
    UOGDefinitionLibrary* Library=nullptr;
    UOGDefinitionBundle* Bundle=nullptr;
    UOGObjectDefinition* Material=nullptr;
    UOGObjectDefinition* Product=nullptr;
    UOGObjectActionDefinition* Craft=nullptr;
    UOGObjectActionDefinition* Trade=nullptr;
    bool Open()
    {
        IFileManager::Get().MakeDirectory(*Directory,true); Library=UOGDefinitionLibrary::Get(); if (!Library) return false;
        const FString Tag=FGuid::NewGuid().ToString(EGuidFormats::Digits);
        UPackage* Package=CreatePackage(*(TEXT("/Game/NoWorld/Definitions/Automation/ObjectActions_")+Tag));
        Material=NewObject<UOGObjectDefinition>(Package,TEXT("Material"),RF_Public|RF_Standalone);
        Product=NewObject<UOGObjectDefinition>(Package,TEXT("Product"),RF_Public|RF_Standalone);
        Material->DefinitionId=ObjectTestId(TEXT("material")); Product->DefinitionId=ObjectTestId(TEXT("product"));
        Material->DisplayName=FText::FromString(TEXT("Fixture material")); Product->DisplayName=FText::FromString(TEXT("Fixture product"));
        Material->OriginalSourceReference=Product->OriginalSourceReference=TEXT("isolated native transaction fixture");
        Craft=NewObject<UOGObjectActionDefinition>(Package,TEXT("Craft"),RF_Public|RF_Standalone);
        Craft->DefinitionId=ObjectTestId(TEXT("craft")); Craft->Kind=EOGObjectActionKind::Craft;
        Craft->DisplayName=FText::FromString(TEXT("Fixture crafting")); Craft->OriginalSourceReference=TEXT("native crafting fixture");
        FOGObjectActionInput Input; Input.ObjectId=Material->DefinitionId; Craft->Inputs={Input};
        FOGObjectActionOutput Output; Output.ObjectId=Product->DefinitionId; Craft->Outputs={Output};
        FOGObjectActionResourceChange Cost; Cost.ResourceId=ObjectTestId(TEXT("currency")); Cost.DisplayName=FText::FromString(TEXT("Fixture currency")); Cost.Amount=-7; Craft->Resources={Cost};
        Trade=NewObject<UOGObjectActionDefinition>(Package,TEXT("Trade"),RF_Public|RF_Standalone);
        Trade->DefinitionId=ObjectTestId(TEXT("trade")); Trade->Kind=EOGObjectActionKind::Exchange;
        Trade->DisplayName=FText::FromString(TEXT("Fixture stocked exchange")); Trade->OriginalSourceReference=TEXT("native exchange fixture");
        Trade->CounterpartyEntityKind=TEXT("npc");
        FOGObjectActionInput Give; Give.ObjectId=Material->DefinitionId; Give.Disposition=EOGObjectInputDisposition::Transfer;
        FOGObjectActionInput Receive; Receive.ObjectId=Product->DefinitionId; Receive.From=EOGObjectActionParty::Counterparty;
        Receive.Disposition=EOGObjectInputDisposition::Transfer; Trade->Inputs={Give,Receive};
        Cost.Amount=-3; FOGObjectActionResourceChange Credit=Cost; Credit.Amount=3; Credit.Account=EOGObjectActionParty::Counterparty;
        Trade->Resources={Cost,Credit};
        Bundle=NewObject<UOGDefinitionBundle>(Package,TEXT("Bundle"),RF_Public|RF_Standalone);
        Bundle->BundleId=FOGContentId(TEXT("test:object_actions.bundle_")+Tag);
        for (auto* D:TArray<UOGReusableDefinition*>{Material,Product,Craft,Trade})
        { FOGDefinitionAssetEntry E; E.System=D->System; E.Id=D->DefinitionId; E.Asset=D; Bundle->Assets.Add(E); }
        return Library->InstallBundle(Bundle,Error) && Store.Open(Database,Error) &&
            Store.UpsertEntity(Ruler,TEXT("ruler"),0,TEXT("{}"),Error) &&
            Store.UpsertEntity(Merchant,TEXT("npc"),0,TEXT("{}"),Error) &&
            Store.SetResourceBalance(Ruler,ObjectTestId(TEXT("currency")),20,Error) &&
            Store.SetResourceBalance(Merchant,ObjectTestId(TEXT("currency")),10,Error) &&
            FOGInventoryEquipmentService(Store).CreateItem(Ruler,Material->DefinitionId,FOGContentId(),FOGContentId(),0,Ingredient,Error) &&
            FOGInventoryEquipmentService(Store).CreateItem(Merchant,Product->DefinitionId,FOGContentId(),FOGContentId(),0,Stock,Error);
    }
    int64 Balance(const FOGEntityId& Owner)
    { bool Found=false; int64 Value=0; Store.TryReadResourceBalance(Owner,ObjectTestId(TEXT("currency")),Found,Value,Error); return Value; }
    ~FObjectActionFixture()
    {
        if (Library && Bundle) { FString Ignored; Library->RemoveBundle(Bundle->BundleId,Ignored); }
        Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true);
    }
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionCraftTest,
    "OfflineGame.Objects.Crafting.DurableInstancesStaleQuotesAndRetry",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionCraftTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!TestTrue(TEXT("Open isolated object system"),F.Open())) return false;
    FOGObjectActionService Service(F.Store); FOGObjectActionContext Context; Context.RulerId=F.Ruler;
    FOGObjectActionPreview Review;
    if (!TestTrue(TEXT("Review actual ingredients and currency"),Service.Preview(*F.Craft,Context,1,Review,F.Error))) return false;
    TestTrue(TEXT("Recipe is executable"),Review.bCanApply);
    if (!F.Store.SetResourceBalance(F.Ruler,ObjectTestId(TEXT("currency")),19,F.Error)) return false;
    bool Already=false; TArray<FOGEntityId> Created; const auto Request=FOGEntityId::NewId();
    TestFalse(TEXT("Changed wallet rejects stale review"),Service.Apply(*F.Craft,Review,Request,2,Already,Created,F.Error));
    TestEqual(TEXT("Rejected action does not spend currency"),F.Balance(F.Ruler),static_cast<int64>(19));
    if (!Service.Preview(*F.Craft,Context,2,Review,F.Error) ||
        !TestTrue(TEXT("Apply reviewed recipe"),Service.Apply(*F.Craft,Review,Request,2,Already,Created,F.Error))) return false;
    if (!TestEqual(TEXT("Creates one real output instance"),Created.Num(),1)) return false;
    const auto CreatedId=Created[0];
    TestEqual(TEXT("Spends exact authored cost"),F.Balance(F.Ruler),static_cast<int64>(12));
    TestTrue(TEXT("Retry acknowledges same durable result"),Service.Apply(*F.Craft,Review,Request,2,Already,Created,F.Error) && Already);
    TestTrue(TEXT("Retry preserves original created ID"),Created.Num()==1 && Created[0]==CreatedId);
    TestEqual(TEXT("Retry does not pay twice"),F.Balance(F.Ruler),static_cast<int64>(12));
    F.Store.Close(); if (!F.Store.Open(F.Database,F.Error)) return false;
    bool Found=false; FOGItemInstanceRecord Input,Output;
    if (!F.Store.TryReadItemInstance(F.Ingredient,Found,Input,F.Error) || !Found ||
        !F.Store.TryReadItemInstance(CreatedId,Found,Output,F.Error) || !Found) return false;
    TestFalse(TEXT("Consumed instance no longer belongs to inventory"),Input.OwnerEntityId.IsValid());
    TestTrue(TEXT("Consumed provenance is retained"),Input.HistoryStateJson.Contains(TEXT("consumed_by_object_action_event")));
    TestTrue(TEXT("Cold reopen retains genuine output ownership"),Output.OwnerEntityId==F.Ruler && Output.DefinitionId==F.Product->DefinitionId);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionConfirmedRecipeTest,
    "OfflineGame.Objects.Crafting.CanonicalKnowledgeEnablesExactKnownRecipe",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionConfirmedRecipeTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGNarrativeDiscovery Discovery;
    Discovery.EntryId=FOGContentId(TEXT("noworld:recipe.test_preparation"));
    Discovery.Category=TEXT("items");
    Discovery.DisplayName=TEXT("Fixture preparation");
    Discovery.Summary=TEXT("Fixture instruction");
    Discovery.BeliefState=TEXT("confirmed");
    Discovery.ConfidenceBps=10000;
    F.Craft->RequiredRecipeDiscoveryId=Discovery.EntryId;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionContext Context; Context.RulerId=F.Ruler;
    FOGObjectActionPreview Review;
    if (!TestTrue(TEXT("Catalog installation does not confer recipe knowledge"),
        Service.Preview(*F.Craft,Context,1,Review,F.Error) && !Review.bCanApply)) return false;
    FOGWorldEvent Evidence;
    Evidence.EventId=FOGEntityId::NewId(); Evidence.EventType=OGNarrative::NarrativeReceiptType;
    Evidence.WorldTick=2; Evidence.PrimaryEntity=F.Ruler;
    auto Proof=MakeShared<FJsonObject>();
    Proof->SetStringField(TEXT("schema"),OGNarrative::NarrativeCommandReceiptSchema);
    Proof->SetStringField(TEXT("command_hash"),TEXT("fixture"));
    Proof->SetStringField(TEXT("confirmation_token"),TEXT("fixture"));
    OGNarrative::FArray Fingerprints;
    Fingerprints.Add(MakeShared<FJsonValueString>(OGNarrative::DiscoveryFingerprint(Discovery,F.Ruler)));
    Proof->SetArrayField(TEXT("discovery_fingerprints"),Fingerprints);
    Evidence.PayloadJson=OGNarrative::Write(Proof);
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.AppendWorldEvent(Evidence,F.Error) ||
        !OGNarrative::RecordDiscoveries(F.Store,TArray<FOGNarrativeDiscovery>{Discovery},F.Ruler,F.Ruler,Evidence.EventId,2,F.Error) ||
        !F.Store.CommitTransaction(F.Error)) return false;
    if (!TestTrue(TEXT("Future teaching is not available before its receipt"),
        Service.Preview(*F.Craft,Context,1,Review,F.Error) && !Review.bCanApply)) return false;
    if (!TestTrue(TEXT("Real confirmed knowledge enables the same shared recipe"),
        Service.Preview(*F.Craft,Context,2,Review,F.Error) && Review.bCanApply &&
        Review.RecipeKnowledgeSourceEventId==Evidence.EventId)) return false;
    TArray<FOGEntityId> Outputs;
    bool Replayed=false;
    const auto Request=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Confirmed recipe commits physical product"),
        Service.Apply(*F.Craft,Review,Request,2,Replayed,Outputs,F.Error) && Outputs.Num()==1)) return false;
    FOGWorldEvent Outcome; bool Found=false;
    return TestTrue(TEXT("Craft outcome retains exact learned source"),
        F.Store.TryReadWorldEvent(Request,Found,Outcome,F.Error) && Found &&
        Outcome.PayloadJson.Contains(Evidence.EventId.ToString()));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionCraftToolConditionTest,
    "OfflineGame.Objects.Crafting.OperableRetainedToolRequiredAtCommit",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionCraftToolConditionTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    F.Craft->Inputs[0].Disposition=EOGObjectInputDisposition::Retain;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionContext Context; Context.RulerId=F.Ruler;
    FOGObjectActionPreview Review;
    if (!TestTrue(TEXT("Afford crafting with real usable retained tool"),
        Service.Preview(*F.Craft,Context,1,Review,F.Error) && Review.bCanApply)) return false;
    FOGItemInstanceRecord Tool;
    bool Found=false;
    if (!F.Store.TryReadItemInstance(F.Ingredient,Found,Tool,F.Error) || !Found) return false;
    Tool.DurabilityStateJson=TEXT("{\"condition_bps\":0,\"broken\":true}");
    if (!F.Store.UpsertItemInstance(Tool,2,F.Error)) return false;
    FOGObjectActionPreview BrokenReview;
    TestTrue(TEXT("Broken retained tool supplies no qualifying units"),
        Service.Preview(*F.Craft,Context,2,BrokenReview,F.Error) && !BrokenReview.bCanApply);
    bool Already=false; TArray<FOGEntityId> Created;
    TestFalse(TEXT("Tool becoming broken invalidates the earlier quote"),
        Service.Apply(*F.Craft,Review,FOGEntityId::NewId(),2,Already,Created,F.Error));
    return TestTrue(TEXT("Rejected craft neither creates output nor pays"),
        Created.IsEmpty() && F.Balance(F.Ruler)==20);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionOutputArchetypeQuoteTest,
    "OfflineGame.Objects.Crafting.ReviewBindsInstalledOutputArchetype",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionOutputArchetypeQuoteTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionContext Context; Context.RulerId=F.Ruler;
    FOGObjectActionPreview Review;
    if (!Service.Preview(*F.Craft,Context,1,Review,F.Error) || !Review.bCanApply) return false;
    F.Product->InitialRankId=ObjectTestId(TEXT("revised_product_rank"));
    F.Product->InitialQualityId=ObjectTestId(TEXT("revised_product_quality"));
    const auto Request=FOGEntityId::NewId();
    bool Already=false; TArray<FOGEntityId> Created;
    TestFalse(TEXT("Unchanged recipe ID cannot sell a different installed output under the earlier quote"),
        Service.Apply(*F.Craft,Review,Request,2,Already,Created,F.Error));
    TestTrue(TEXT("Stale quoted output never spends inputs or wallet"),Created.IsEmpty() && F.Balance(F.Ruler)==20);
    if (!Service.Preview(*F.Craft,Context,2,Review,F.Error) || !Review.bCanApply ||
        !Service.Apply(*F.Craft,Review,Request,2,Already,Created,F.Error) || Created.Num()!=1) return false;
    bool Found=false; FOGItemInstanceRecord Item;
    return TestTrue(TEXT("Fresh quote materializes the exact approved output"),
        F.Store.TryReadItemInstance(Created[0],Found,Item,F.Error) && Found &&
        Item.CurrentRankId==F.Product->InitialRankId && Item.QualityId==F.Product->InitialQualityId &&
        Item.OwnerEntityId==F.Ruler);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionExactFacilityTest,
    "OfflineGame.Objects.Crafting.CanonicalFacilityPresenceQualifiesAuthoredRecipe",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionExactFacilityTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGLocationRecord Site;
    Site.LocationId=FOGEntityId::NewId(); Site.Kind=TEXT("region");
    if (!F.Store.UpsertLocation(Site,0,F.Error)) return false;
    F.Craft->CounterpartyEntityKind=TEXT("npc");
    F.Craft->RequiredCraftFacilityLocationId=Site.LocationId;
    FOGObjectActionService Service(F.Store);
    if (!Service.PublishOffer(*F.Craft,F.Merchant,F.Ruler,1,0,-1,FOGEntityId::NewId(),1,F.Error)) return false;
    FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.CounterpartyId=F.Merchant;
    FOGObjectActionPreview Review;
    if (!TestTrue(TEXT("A canonical offer alone does not stand in for the physical facility"),
        Service.Preview(*F.Craft,Context,1,Review,F.Error) && !Review.bCanApply)) return false;
    FOGWorldPresenceRecord Presence;
    Presence.EntityId=F.Merchant; Presence.LocationId=Site.LocationId;
    Presence.MovementContext=TEXT("ground"); Presence.UpdatedWorldTick=2;
    if (!F.Store.UpsertWorldPresence(Presence,F.Error)) return false;
    if (!TestTrue(TEXT("Site and valid offer now qualify"),
        Service.Preview(*F.Craft,Context,2,Review,F.Error) &&
        Review.bCanApply && Review.CraftFacilityLocationId==Site.LocationId)) return false;
    F.Craft->RequiredOperationalFacilityId=FOGEntityId::NewId();
    FOGObjectActionPreview MissingFacility;
    TestTrue(TEXT("Merchant presence cannot replace an explicitly required commissioned facility"),
        Service.Preview(*F.Craft,Context,2,MissingFacility,F.Error) && !MissingFacility.bCanApply &&
        !MissingFacility.OperationalFacilityReceiptId.IsValid());
    F.Craft->RequiredOperationalFacilityId=FOGEntityId();
    Site.bPhysicallyAccessible=false;
    if (!F.Store.UpsertLocation(Site,3,F.Error)) return false;
    bool Already=false; TArray<FOGEntityId> Created;
    TestFalse(TEXT("New closure prevents payment under an old station quote"),
        Service.Apply(*F.Craft,Review,FOGEntityId::NewId(),3,Already,Created,F.Error));
    return TestTrue(TEXT("Closing the site leaves materials and wallet untouched"),
        Created.IsEmpty() && F.Balance(F.Ruler)==20);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionExchangeTest,
    "OfflineGame.Objects.Exchange.RealStockCurrencyConservationAndOfferRetry",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionExchangeTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGObjectActionService Service(F.Store); FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.CounterpartyId=F.Merchant;
    FOGObjectActionPreview Review;
    if (!Service.Preview(*F.Trade,Context,1,Review,F.Error)) return false;
    TestFalse(TEXT("Merely knowing a counterparty never creates an offer"),Review.bCanApply);
    const auto OfferRequest=FOGEntityId::NewId();
    if (!Service.PublishOffer(*F.Trade,F.Merchant,F.Ruler,1,0,-1,OfferRequest,1,F.Error)) return false;
    FOGObjectActionPreview Premature;
    if (!TestTrue(TEXT("An open window cannot authorize trade before the allocation is published"),
        Service.Preview(*F.Trade,Context,0,Premature,F.Error) && !Premature.bCanApply &&
        Premature.OfferStateJson.IsEmpty()) || !Service.Preview(*F.Trade,Context,1,Review,F.Error)) return false;
    bool Already=false; TArray<FOGEntityId> Created;
    if (!TestTrue(TEXT("Execute real stocked exchange"),Service.Apply(*F.Trade,Review,FOGEntityId::NewId(),1,Already,Created,F.Error))) return false;
    TestTrue(TEXT("Trade creates no replacement stock"),Created.IsEmpty());
    TestEqual(TEXT("Currency remains conserved"),F.Balance(F.Ruler)+F.Balance(F.Merchant),static_cast<int64>(30));
    bool Found=false; FOGItemInstanceRecord Given,Received;
    if (!F.Store.TryReadItemInstance(F.Ingredient,Found,Given,F.Error) || !Found ||
        !F.Store.TryReadItemInstance(F.Stock,Found,Received,F.Error) || !Found) return false;
    TestTrue(TEXT("Transfers actual original item identities"),Given.OwnerEntityId==F.Merchant && Received.OwnerEntityId==F.Ruler);
    if (!Service.PublishOffer(*F.Trade,F.Merchant,F.Ruler,1,0,-1,OfferRequest,1,F.Error) ||
        !Service.Preview(*F.Trade,Context,1,Review,F.Error)) return false;
    TestFalse(TEXT("Publication retry does not reopen exhausted offer"),Review.bCanApply);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectTradeWalletReplayTest,
    "OfflineGame.Objects.Exchange.ReplayProvesReviewedWalletChanges",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectTradeWalletReplayTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.CounterpartyId=F.Merchant;
    if (!Service.PublishOffer(*F.Trade,F.Merchant,F.Ruler,1,0,-1,FOGEntityId::NewId(),1,F.Error)) return false;
    FOGObjectActionPreview Review;
    if (!Service.Preview(*F.Trade,Context,1,Review,F.Error) || !Review.bCanApply) return false;
    const auto Request=FOGEntityId::NewId();
    bool Already=false; TArray<FOGEntityId> Created;
    if (!Service.Apply(*F.Trade,Review,Request,1,Already,Created,F.Error) ||
        !F.Store.SetResourceBalance(F.Ruler,ObjectTestId(TEXT("currency")),16,F.Error,2)) return false;
    if (!TestTrue(TEXT("Prior trade remains provable after legitimate later spending"),
        Service.Apply(*F.Trade,Review,Request,2,Already,Created,F.Error) && Already)) return false;
    FOGWorldEvent Forged; bool Found=false;
    if (!F.Store.TryReadWorldEvent(Request,Found,Forged,F.Error) || !Found) return false;
    Forged.EventId=FOGEntityId::NewId();
    if (Forged.PayloadJson.ReplaceInline(TEXT("\"after_exact\":\"17\""),TEXT("\"after_exact\":\"18\"")) != 1 ||
        !F.Store.AppendWorldEvent(Forged,F.Error)) return false;
    TestFalse(TEXT("Same roles and quote cannot prove a different wallet outcome"),
        Service.Apply(*F.Trade,Review,Forged.EventId,2,Already,Created,F.Error));
    return TestEqual(TEXT("Rejected replay never changes the current balance"),F.Balance(F.Ruler),static_cast<int64>(16));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectTradeSplitProofTest,
    "OfflineGame.Objects.Exchange.ReplayProvesTheExactSplitSource",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectTradeSplitProofTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGInventoryContainerRecord Container;
    Container.ContainerId=FOGEntityId::NewId(); Container.OwnerEntityId=F.Merchant;
    Container.ContainerTypeId=ObjectTestId(TEXT("trade_stock"));
    FOGContainerContentRecord Placement;
    Placement.ContainerId=Container.ContainerId; Placement.ItemId=F.Stock; Placement.Amount=2;
    if (!F.Store.UpsertInventoryContainer(Container,0,F.Error) ||
        !F.Store.UpsertContainerContent(Placement,F.Error)) return false;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.CounterpartyId=F.Merchant;
    if (!Service.PublishOffer(*F.Trade,F.Merchant,F.Ruler,1,0,-1,FOGEntityId::NewId(),1,F.Error)) return false;
    FOGObjectActionPreview Review;
    if (!Service.Preview(*F.Trade,Context,1,Review,F.Error) || !Review.bCanApply) return false;
    const auto Request=FOGEntityId::NewId();
    bool Already=false; TArray<FOGEntityId> Created;
    if (!Service.Apply(*F.Trade,Review,Request,1,Already,Created,F.Error)) return false;
    if (!TestTrue(TEXT("Real split delivery replays without another payment"),
        Service.Apply(*F.Trade,Review,Request,2,Already,Created,F.Error) && Already)) return false;
    TArray<FOGItemInstanceRecord> Received;
    if (!F.Store.ListItemInstancesByOwner(F.Ruler,Received,F.Error)) return false;
    auto* Split=Received.FindByPredicate([&](const auto& Item)
        {return Item.DefinitionId==F.Product->DefinitionId && Item.ItemId!=F.Stock;});
    if (!Split) return false;
    // Simulate recovery with a split bound to a different source. An ID in
    // the receipt's related rows cannot by itself prove actual delivery.
    Split->HistoryStateJson.ReplaceInline(*F.Stock.ToString(),*F.Ingredient.ToString());
    if (!F.Store.UpsertItemInstance(*Split,2,F.Error)) return false;
    TestFalse(TEXT("Replay refuses a retained unit whose original source does not match"),
        Service.Apply(*F.Trade,Review,Request,2,Already,Created,F.Error));
    return TestEqual(TEXT("Rejected replay never charges again"),F.Balance(F.Ruler),static_cast<int64>(17));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGLegacyMerchantExactAllocationTest,
    "OfflineGame.Objects.Exchange.UntypedOfferRequiresUnambiguousInstalledAllocation",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGLegacyMerchantExactAllocationTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGObjectOfferSpecification Spec;
    Spec.ActionId=F.Trade->DefinitionId; Spec.PublicationId=ObjectTestId(TEXT("native_legacy_allocation"));
    Spec.AllowedRulerId=F.Ruler; Spec.RemainingUses=3;
    FOGObjectActionService Service(F.Store);
    const auto SourceId=FOGObjectActionService::AuthoredPublicationId(F.Merchant,Spec.PublicationId,Spec.ActionId);
    if (!Service.PublishOffer(*F.Trade,F.Merchant,F.Ruler,3,0,-1,SourceId,1,F.Error)) return false;
    FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.CounterpartyId=F.Merchant;
    FOGObjectActionPreview Offer;
    if (!Service.Preview(*F.Trade,Context,1,Offer,F.Error)) return false;
    // Keep this fixture's original untyped balance, where one of three uses
    // has already been consumed and no field points at its publication.
    auto Legacy=MakeShared<FJsonObject>();
    Legacy->SetStringField(TEXT("action_id"),Spec.ActionId.ToString());
    Legacy->SetStringField(TEXT("counterparty_id"),F.Merchant.ToString());
    Legacy->SetStringField(TEXT("allowed_ruler_id"),F.Ruler.ToString());
    Legacy->SetStringField(TEXT("opens_tick_exact"),TEXT("0"));
    Legacy->SetStringField(TEXT("closes_tick_exact"),TEXT("-1"));
    Legacy->SetStringField(TEXT("remaining_uses_exact"),TEXT("2"));
    const auto State=OGNarrative::Write(Legacy);
    if (!F.Store.UpsertEntity(Offer.OfferId,TEXT("object_action_offer"),1,State,F.Error)) return false;
    TestTrue(TEXT("A uniquely provable reduced legacy allocation is still usable"),
        Service.MatchesLegacyAuthoredOfferQuote(F.Merchant,Spec,State,1));
    const auto AlternateId=FOGEntityId::NewId();
    if (!Service.PublishOffer(*F.Trade,F.Merchant,F.Ruler,4,0,-1,AlternateId,2,F.Error) ||
        !F.Store.UpsertEntity(Offer.OfferId,TEXT("object_action_offer"),2,State,F.Error)) return false;
    return TestFalse(TEXT("Two plausible source allocations cannot lend their balances to one native profile"),
        Service.MatchesLegacyAuthoredOfferQuote(F.Merchant,Spec,State,2));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGMerchantRestockPhysicalUnitsTest,
    "OfflineGame.Objects.MerchantRestock.PhysicalUnitCapacityAndConservation",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGMerchantRestockPhysicalUnitsTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    const auto Supplier=FOGEntityId::NewId();
    FOGEntityId Supply;
    if (!F.Store.UpsertEntity(Supplier,TEXT("npc"),0,TEXT("{}"),F.Error) ||
        !FOGInventoryEquipmentService(F.Store).CreateItem(Supplier,F.Product->DefinitionId,
            FOGContentId(),FOGContentId(),0,Supply,F.Error)) return false;
    auto StoreStack=[&](const FOGEntityId& Owner,const FOGEntityId& Id,int64 Amount,FOGContainerContentRecord& Placement)
    {
        FOGInventoryContainerRecord Container;
        Container.ContainerId=FOGEntityId::NewId();
        Container.OwnerEntityId=Owner;
        Container.ContainerTypeId=ObjectTestId(TEXT("box"));
        Placement.ContainerId=Container.ContainerId;
        Placement.ItemId=Id;
        Placement.Amount=Amount;
        return F.Store.UpsertInventoryContainer(Container,0,F.Error) &&
            F.Store.UpsertContainerContent(Placement,F.Error);
    };
    FOGContainerContentRecord MerchantStack, SupplierStack;
    if (!StoreStack(F.Merchant,F.Stock,3,MerchantStack)) return false;
    FOGLogisticsRouteRecord Route;
    Route.RouteId=FOGEntityId::NewId();
    Route.OwnerEntityId=Supplier;
    FOGLocationRecord Origin,Destination;
    Origin.LocationId=FOGEntityId::NewId(); Origin.Kind=TEXT("region");
    Destination.LocationId=FOGEntityId::NewId(); Destination.Kind=TEXT("region");
    if (!F.Store.UpsertLocation(Origin,0,F.Error) || !F.Store.UpsertLocation(Destination,0,F.Error)) return false;
    FOGWorldPresenceRecord SupplierPresence,MerchantPresence;
    SupplierPresence.EntityId=Supplier; SupplierPresence.LocationId=Origin.LocationId;
    MerchantPresence.EntityId=F.Merchant; MerchantPresence.LocationId=Destination.LocationId;
    SupplierPresence.MovementContext=MerchantPresence.MovementContext=TEXT("ground");
    SupplierPresence.UpdatedWorldTick=2; MerchantPresence.UpdatedWorldTick=3;
    if (!F.Store.UpsertWorldPresence(SupplierPresence,F.Error) ||
        !F.Store.UpsertWorldPresence(MerchantPresence,F.Error)) return false;
    Route.OriginLocationId=Origin.LocationId;
    Route.DestinationLocationId=Destination.LocationId;
    Route.TransportCapabilityId=ObjectTestId(TEXT("road"));
    FOGLargeNumber SparseCapacity;
    if (!FOGLargeNumber::TryAccumulate(FOGLargeNumber(1,15),FOGLargeNumber(1,0),SparseCapacity) ||
        !SparseCapacity.HasExactAccumulation()) return false;
    Route.Capacity=SparseCapacity;
    if (!F.Store.UpsertLogisticsRoute(Route,0,F.Error)) return false;
    F.Store.Close();
    if (!F.Store.Open(F.Database,F.Error)) return false;
    bool RouteFound=false; FOGLogisticsRouteRecord ReopenedRoute;
    if (!F.Store.TryReadLogisticsRoute(Route.RouteId,RouteFound,ReopenedRoute,F.Error)) return false;
    TestTrue(TEXT("Reopened physical route retains the one-unit remainder beside a large load"),
        RouteFound && ReopenedRoute.Capacity==SparseCapacity &&
        FOGLargeNumber::Compare(ReopenedRoute.Capacity,FOGLargeNumber(1,15))>0);
    Route.Capacity=FOGLargeNumber(1,0);
    if (!F.Store.UpsertLogisticsRoute(Route,0,F.Error)) return false;

    auto* Profile=NewObject<UOGObjectOfferDefinition>(GetTransientPackage());
    Profile->DefinitionId=ObjectTestId(TEXT("offers"));
    Profile->OriginalSourceReference=TEXT("isolated restock fixture");
    auto& Offer=Profile->Offers.AddDefaulted_GetRef();
    Offer.ActionId=F.Trade->DefinitionId;
    Offer.PublicationId=ObjectTestId(TEXT("allocation"));
    Offer.RemainingUses=-1;
    auto& Rule=Profile->RestockRules.AddDefaulted_GetRef();
    Rule.RestockId=ObjectTestId(TEXT("restock"));
    Rule.OfferActionId=Offer.ActionId;
    Rule.SupplierId=Supplier;
    Rule.SupplierKind=TEXT("npc");
    Rule.RouteId=Route.RouteId;
    Rule.ObjectId=F.Product->DefinitionId;
    Rule.MaximumOnHand=3;
    Rule.MaximumPerDelivery=3;
    Rule.DeliveryIntervalTicks=2;
    Rule.RouteLoadPerItem=FOGLargeNumber(1,0);
    FOGObjectActionService Service(F.Store);
    if (!Service.PublishOffers(*Profile,F.Merchant,1,F.Error)) return false;
    TArray<FOGItemInstanceRecord> Stock;
    if (!TestTrue(TEXT("A full merchant stack does not try to restock"),Service.RestockOffers(*Profile,F.Merchant,1,F.Error)) ||
        !F.Store.ListItemInstancesByOwner(F.Merchant,Stock,F.Error)) return false;
    if (!TestEqual(TEXT("Three units in one merchant row already meet the target"),Stock.Num(),1)) return false;

    MerchantStack.Amount=1;
    if (!F.Store.UpsertContainerContent(MerchantStack,F.Error) ||
        !StoreStack(Supplier,Supply,5,SupplierStack) ||
        !Service.RestockOffers(*Profile,F.Merchant,1,F.Error) ||
        !F.Store.ListItemInstancesByOwner(F.Merchant,Stock,F.Error) ||
        !TestEqual(TEXT("Presence after delivery tick does not justify transfer"),Stock.Num(),1) ||
        !Service.RestockOffers(*Profile,F.Merchant,2,F.Error) ||
        !F.Store.ListItemInstancesByOwner(F.Merchant,Stock,F.Error) ||
        !TestEqual(TEXT("A present supplier cannot deliver to a not-yet-present merchant"),Stock.Num(),1) ||
        !TestTrue(TEXT("Restock when both endpoints are proven"),Service.RestockOffers(*Profile,F.Merchant,3,F.Error)) ||
        !F.Store.ListItemInstancesByOwner(F.Merchant,Stock,F.Error)) return false;
    if (!TestEqual(TEXT("The route has capacity for just one transferred unit"),Stock.Num(),2)) return false;
    const auto* Delivered=Stock.FindByPredicate([&](const auto& Item){return Item.ItemId!=F.Stock;});
    if (!TestNotNull(TEXT("The merchant receives a real split item"),Delivered)) return false;
    TestTrue(TEXT("The split unit retains delivery and source provenance"),
        Delivered->HistoryStateJson.Contains(TEXT("last_merchant_delivery")) &&
        Delivered->HistoryStateJson.Contains(Supply.ToString()));
    TArray<FOGContainerContentRecord> Remaining;
    if (!F.Store.ListContainerPlacementsForItem(Supply,Remaining,F.Error) || Remaining.Num()!=1) return false;
    TestEqual(TEXT("The supplier retains exactly four units"),Remaining[0].Amount,int64(4));
    if (!Service.RestockOffers(*Profile,F.Merchant,3,F.Error) ||
        !F.Store.ListItemInstancesByOwner(F.Merchant,Stock,F.Error)) return false;
    TestEqual(TEXT("Retry does not move more stock"),Stock.Num(),2);

    FOGEntityId EquippedStock;
    if (!FOGInventoryEquipmentService(F.Store).CreateItem(F.Merchant,F.Product->DefinitionId,
        FOGContentId(),FOGContentId(),4,EquippedStock,F.Error)) return false;
    FOGEquipmentBindingRecord Binding;
    Binding.ItemId=EquippedStock;
    Binding.WearerEntityId=F.Merchant;
    Binding.SlotId=ObjectTestId(TEXT("equipped_property"));
    Origin.bPhysicallyAccessible=false;
    if (!F.Store.UpsertEquipmentBinding(Binding,F.Error) ||
        !F.Store.UpsertLocation(Origin,5,F.Error) ||
        !Service.RestockOffers(*Profile,F.Merchant,5,F.Error) ||
        !F.Store.ListContainerPlacementsForItem(Supply,Remaining,F.Error) || Remaining.Num()!=1) return false;
    TestEqual(TEXT("Supplier presence cannot open a closed physical endpoint"),Remaining[0].Amount,int64(4));
    Origin.bPhysicallyAccessible=true;
    if (!F.Store.UpsertLocation(Origin,6,F.Error) ||
        !Service.RestockOffers(*Profile,F.Merchant,5,F.Error) ||
        !F.Store.ListContainerPlacementsForItem(Supply,Remaining,F.Error) || Remaining.Num()!=1) return false;
    TestEqual(TEXT("A future reopening cannot retroactively deliver stock"),Remaining[0].Amount,int64(4));
    if (!Service.RestockOffers(*Profile,F.Merchant,6,F.Error) ||
        !F.Store.ListItemInstancesByOwner(F.Merchant,Stock,F.Error) ||
        !F.Store.ListContainerPlacementsForItem(Supply,Remaining,F.Error) || Remaining.Num()!=1) return false;
    TestEqual(TEXT("Equipped property cannot suppress replenishment of the actual offer"),Stock.Num(),4);
    TestEqual(TEXT("A real additional unit moved from the supplier"),Remaining[0].Amount,int64(3));
    bool bBindingRetained=false;
    TestTrue(TEXT("Restock leaves the merchant's equipped property equipped"),
        F.Store.TryReadEquipmentBindingByItem(EquippedStock,bBindingRetained,Binding,F.Error) && bBindingRetained);
    Rule.MaximumOnHand=4; // Eligible demand remains after the next cooldown.
    auto* NewProfile=DuplicateObject<UOGObjectOfferDefinition>(Profile,GetTransientPackage());
    NewProfile->Offers[0].PublicationId=ObjectTestId(TEXT("replacement"));
    if (!Service.PublishOffers(*NewProfile,F.Merchant,8,F.Error) ||
        !Service.RestockOffers(*Profile,F.Merchant,8,F.Error) ||
        !F.Store.ListContainerPlacementsForItem(Supply,Remaining,F.Error) || Remaining.Num()!=1) return false;
    TestEqual(TEXT("Withdrawn allocation cannot move supplier stock for the replacement"),Remaining[0].Amount,int64(3));
    FOGEntityId LaterStock;
    if (!FOGInventoryEquipmentService(F.Store).CreateItem(F.Merchant,F.Product->DefinitionId,
            FOGContentId(),FOGContentId(),10,LaterStock,F.Error) ||
        !Service.RestockOffers(*NewProfile,F.Merchant,8,F.Error) ||
        !F.Store.ListContainerPlacementsForItem(Supply,Remaining,F.Error) || Remaining.Num()!=1) return false;
    TestEqual(TEXT("Later merchant stock cannot be interpreted as a known earlier shortage"),Remaining[0].Amount,int64(3));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionExchangeDefinitionTest,
    "OfflineGame.Objects.Exchange.RejectsCurrencyAndStockFabrication",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionExchangeDefinitionTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    TestTrue(TEXT("Balanced exchange validates"),F.Trade->ValidateDefinition(F.Error));
    F.Trade->Resources[1].Amount=4;
    TestFalse(TEXT("An exchange cannot mint currency"),F.Trade->ValidateDefinition(F.Error));
    F.Trade->Resources[1].Amount=3;
    FOGObjectActionOutput Output; Output.ObjectId=F.Product->DefinitionId; F.Trade->Outputs={Output};
    TestFalse(TEXT("An exchange must transfer actual stock"),F.Trade->ValidateDefinition(F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionRepairTest,
    "OfflineGame.Objects.Repair.PreservesInstanceAndCustomState",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionRepairTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    bool Found=false; FOGItemInstanceRecord Item;
    if (!F.Store.TryReadItemInstance(F.Ingredient,Found,Item,F.Error) || !Found) return false;
    Item.DurabilityStateJson=TEXT("{\"condition_bps\":2000,\"broken\":true,\"custom_finish\":\"retained\"}");
    if (!F.Store.UpsertItemInstance(Item,1,F.Error)) return false;
    auto* Repair=NewObject<UOGObjectActionDefinition>();
    Repair->DefinitionId=ObjectTestId(TEXT("repair")); Repair->DisplayName=FText::FromString(TEXT("Fixture repair"));
    Repair->OriginalSourceReference=TEXT("native repair fixture"); Repair->Kind=EOGObjectActionKind::Repair;
    Repair->SubjectObjectId=F.Material->DefinitionId; Repair->RepairToConditionBps=9000; Repair->Resources=F.Craft->Resources;
    FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.SelectedItemId=F.Ingredient;
    FOGObjectActionService Service(F.Store); FOGObjectActionPreview Review;
    if (!Service.Preview(*Repair,Context,1,Review,F.Error)) return false;
    TestTrue(TEXT("Repair preview shows actual before/after condition"),Review.bCanApply && Review.bSubjectWasBroken &&
        Review.RepairBeforeConditionBps==2000 && Review.RepairAfterConditionBps==9000);
    bool Already=false; TArray<FOGEntityId> Created;
    if (!Service.Apply(*Repair,Review,FOGEntityId::NewId(),1,Already,Created,F.Error)) return false;
    if (!F.Store.TryReadItemInstance(F.Ingredient,Found,Item,F.Error) || !Found) return false;
    TestTrue(TEXT("Repair preserves real identity and ownership"),Created.IsEmpty() && Item.ItemId==F.Ingredient && Item.OwnerEntityId==F.Ruler);
    TestTrue(TEXT("Repair retains unrelated condition data"),Item.DurabilityStateJson.Contains(TEXT("custom_finish")) &&
        Item.DurabilityStateJson.Contains(TEXT("retained")) && Item.DurabilityStateJson.Contains(TEXT("9000")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionRepairSingleUnitTest,
    "OfflineGame.Objects.Repair.AggregateStockIsNotOneRepairableItem",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionRepairSingleUnitTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    bool Found=false; FOGItemInstanceRecord Item;
    if (!F.Store.TryReadItemInstance(F.Ingredient,Found,Item,F.Error) || !Found) return false;
    Item.DurabilityStateJson=TEXT("{\"condition_bps\":1000,\"broken\":true}");
    if (!F.Store.UpsertItemInstance(Item,1,F.Error)) return false;
    FOGInventoryContainerRecord Container;
    Container.ContainerId=FOGEntityId::NewId(); Container.OwnerEntityId=F.Ruler;
    Container.ContainerTypeId=ObjectTestId(TEXT("repair_toolcase"));
    FOGContainerContentRecord Placement;
    Placement.ContainerId=Container.ContainerId; Placement.ItemId=F.Ingredient; Placement.Amount=1;
    if (!F.Store.UpsertInventoryContainer(Container,1,F.Error) ||
        !F.Store.UpsertContainerContent(Placement,F.Error)) return false;
    auto* Repair=NewObject<UOGObjectActionDefinition>();
    Repair->DefinitionId=ObjectTestId(TEXT("repair_unit")); Repair->DisplayName=FText::FromString(TEXT("Fixture repair"));
    Repair->OriginalSourceReference=TEXT("native single unit repair"); Repair->Kind=EOGObjectActionKind::Repair;
    Repair->SubjectObjectId=F.Material->DefinitionId; Repair->RepairToConditionBps=9000; Repair->Resources=F.Craft->Resources;
    FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.SelectedItemId=F.Ingredient;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionPreview Review;
    if (!Service.Preview(*Repair,Context,1,Review,F.Error) || !Review.bCanApply) return false;
    Placement.Amount=2;
    if (!F.Store.UpsertContainerContent(Placement,F.Error)) return false;
    bool Already=false; TArray<FOGEntityId> Created;
    TestFalse(TEXT("The old quote cannot repair a whole group of units for one price"),
        Service.Apply(*Repair,Review,FOGEntityId::NewId(),2,Already,Created,F.Error));
    return TestTrue(TEXT("No payment or condition mutation on rejected physical custody"),
        F.Balance(F.Ruler)==20 && F.Store.TryReadItemInstance(F.Ingredient,Found,Item,F.Error) &&
        Found && Item.DurabilityStateJson.Contains(TEXT("1000")));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionConstrainedInputsTest,
    "OfflineGame.Objects.Crafting.ProtectsOnlyUsableRetainedToolFromEarlierMaterialRow",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionConstrainedInputsTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    auto ToolRequirement=F.Craft->Inputs[0];
    ToolRequirement.Disposition=EOGObjectInputDisposition::Retain;
    F.Craft->Inputs.Add(ToolRequirement); // Material was listed before this tool.
    FOGItemInstanceRecord Material;
    Material.ItemId=FOGEntityId::NewId(); Material.OwnerEntityId=F.Ruler;
    Material.DefinitionId=F.Material->DefinitionId;
    Material.DurabilityStateJson=TEXT("{\"condition_bps\":0,\"broken\":true}");
    if (!F.Store.UpsertItemInstance(Material,0,F.Error)) return false;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionContext Context; Context.RulerId=F.Ruler; Context.SelectedItemId=F.Ingredient;
    FOGObjectActionPreview Review;
    if (!TestTrue(TEXT("The only usable tool and another exact material permit the recipe"),
        Service.Preview(*F.Craft,Context,1,Review,F.Error) && Review.bCanApply &&
        Review.Inputs.Num()==2)) return false;
    bool Already=false; TArray<FOGEntityId> Created;
    if (!Service.Apply(*F.Craft,Review,FOGEntityId::NewId(),1,Already,Created,F.Error)) return false;
    bool Found=false; FOGItemInstanceRecord Remaining;
    if (!F.Store.TryReadItemInstance(Material.ItemId,Found,Remaining,F.Error) || !Found) return false;
    TestFalse(TEXT("The eligible alternative material was consumed"),Remaining.OwnerEntityId.IsValid());
    return TestTrue(TEXT("The actual retained tool remains held"),
        F.Store.TryReadItemInstance(F.Ingredient,Found,Remaining,F.Error) && Found && Remaining.OwnerEntityId==F.Ruler);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionLateRollbackTest,
    "OfflineGame.Objects.Crafting.OutputIdentityCollisionRollsBackEarlierWrites",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionLateRollbackTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    FOGObjectActionService Service(F.Store); FOGObjectActionContext Context; Context.RulerId=F.Ruler;
    FOGObjectActionPreview Review; if (!Service.Preview(*F.Craft,Context,1,Review,F.Error)) return false;
    const auto Request=FOGEntityId::NewId();
    const FString Key=Request.ToString()+TEXT("|output|0"); FTCHARToUTF8 Bytes(*Key);
    FMD5 Hash; Hash.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    uint8 Digest[16]; Hash.Final(Digest); FGuid Guid; FGuid::ParseExact(BytesToHex(Digest,16),EGuidFormats::Digits,Guid);
    if (!F.Store.UpsertEntity(FOGEntityId(Guid),TEXT("protected_fixture_entity"),0,TEXT("{}"),F.Error)) return false;
    bool Already=false; TArray<FOGEntityId> Created;
    TestFalse(TEXT("Existing output identity rejects the whole action"),Service.Apply(*F.Craft,Review,Request,1,Already,Created,F.Error));
    TestEqual(TEXT("Earlier wallet debit was rolled back"),F.Balance(F.Ruler),static_cast<int64>(20));
    bool Found=false; FOGItemInstanceRecord Item;
    if (!F.Store.TryReadItemInstance(F.Ingredient,Found,Item,F.Error) || !Found) return false;
    TestTrue(TEXT("Earlier ingredient consumption was rolled back"),Item.OwnerEntityId==F.Ruler);
    FOGWorldEvent Receipt; if (!F.Store.TryReadWorldEvent(Request,Found,Receipt,F.Error)) return false;
    TestFalse(TEXT("Failed action left no success receipt"),Found);
    TestTrue(TEXT("Failed action returns no fabricated outputs"),Created.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeVictoryRewardsTest,
    "OfflineGame.Combat.Rewards.DurableVictoryPaysActualEnemyLifeOnce",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeVictoryRewardsTest::RunTest(const FString&)
{
    FObjectActionFixture F; if (!F.Open()) return false;
    auto* Reward=NewObject<UOGCombatRewardDefinition>(F.Material->GetOutermost(),TEXT("VictoryReward"),RF_Public|RF_Standalone);
    Reward->DefinitionId=ObjectTestId(TEXT("victory_reward")); Reward->DisplayName=FText::FromString(TEXT("Fixture victory reward"));
    Reward->OriginalSourceReference=TEXT("native victory transaction fixture"); Reward->EnemyEntityKind=TEXT("npc");
    Reward->Objects=F.Craft->Outputs; auto Currency=F.Craft->Resources[0]; Currency.Amount=5; Reward->Resources={Currency};
    FOGDefinitionAssetEntry Entry; Entry.System=Reward->System; Entry.Id=Reward->DefinitionId; Entry.Asset=Reward;
    F.Bundle->Assets.Add(Entry); ++F.Bundle->Version;
    if (!F.Library->InstallBundle(F.Bundle,F.Error)) return false;
    const FString EnemyJson=TEXT("{\"combat_reward_definition_id\":\"")+Reward->DefinitionId.ToString()+TEXT("\"}");
    if (!F.Store.UpsertEntity(F.Merchant,TEXT("npc"),1,EnemyJson,F.Error)) return false;
    FOGCombatUnitState Player,Enemy; Player.UnitEntityId=F.Ruler; Enemy.UnitEntityId=F.Merchant;
    Player.TeamIndex=0; Enemy.TeamIndex=1; Player.Presence=EOGCombatPresence::Active; Enemy.Presence=EOGCombatPresence::Defeated;
    Player.CurrentHp=FOGLargeNumber::FromInt64(100);
    FOGTurnBattleState After; After.BattleId=FOGEntityId::NewId(); After.Status=EOGTurnBattleStatus::Completed; After.Units={Player,Enemy};
    auto Before=After; Before.Status=EOGTurnBattleStatus::Running; Before.Units[1].CurrentHp=FOGLargeNumber::FromInt64(10);
    Before.Units[1].Presence=EOGCombatPresence::Active;
    auto Commit=[&](FOGNativeBattleOutcome& Outcome)
    {
        FOGResolvedCombatAction Action; Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=F.Ruler;
        Action.SkillId=ObjectTestId(TEXT("finishing_action")); Action.TargetUnitIds={F.Merchant}; Action.ActionDelay=100;
        FOGWorldEvent Completion;
        if (!FOGCombatActionJournal::BuildResolvedActionEvent(Before,After,Action,F.Ruler,2,Completion,F.Error) ||
            !F.Store.BeginTransaction(F.Error)) return false;
        auto Rollback=[&]() { FString Ignored; F.Store.RollbackTransaction(Ignored); return false; };
        if (!F.Store.AppendWorldEvent(Completion,F.Error)) return Rollback();
        FOGWorldEvent Retimestamped=Completion;
        ++Retimestamped.WorldTick;
        FOGNativeBattleOutcome DisallowedOutcome;
        if (!TestFalse(TEXT("The real finishing receipt cannot authorize rewards at a different tick"),
            FOGCombatRewardService(F.Store).ApplyCommittedVictory(After,F.Ruler,Retimestamped,DisallowedOutcome,F.Error)))
            return Rollback();
        TestTrue(TEXT("No retimestamped item or reward receipt was produced"),
            DisallowedOutcome.CreatedItemIds.IsEmpty() && DisallowedOutcome.RewardEventIds.IsEmpty());
        auto Misattributed=After;
        Misattributed.Units[1].TeamIndex=Misattributed.Units[0].TeamIndex;
        if (!TestFalse(TEXT("The real finishing receipt cannot authorize a different defeated roster"),
            FOGCombatRewardService(F.Store).ApplyCommittedVictory(Misattributed,F.Ruler,Completion,DisallowedOutcome,F.Error)))
            return Rollback();
        if (!FOGCombatRewardService(F.Store).ApplyCommittedVictory(After,F.Ruler,Completion,Outcome,F.Error) ||
            !F.Store.CommitTransaction(F.Error)) return Rollback();
        return true;
    };
    // The second lexically ordered defeated life fails after the first life
    // has attempted its bona fide reward. Keep and commit unrelated parent work.
    {
        auto Faulty=After, FaultyBefore=Before;
        Faulty.BattleId=FaultyBefore.BattleId=FOGEntityId::NewId();
        auto Later=Enemy, LaterBefore=Before.Units[1];
        Later.UnitEntityId=LaterBefore.UnitEntityId=FOGEntityId(FGuid(MAX_uint32,MAX_uint32,MAX_uint32,MAX_uint32));
        Faulty.Units.Add(Later); FaultyBefore.Units.Add(LaterBefore);
        FOGResolvedCombatAction Action;
        Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=F.Ruler;
        Action.SkillId=ObjectTestId(TEXT("finishing_action")); Action.TargetUnitIds={F.Merchant,Later.UnitEntityId};
        Action.ActionDelay=100;
        FOGWorldEvent Completion;
        if (!FOGCombatActionJournal::BuildResolvedActionEvent(FaultyBefore,Faulty,Action,F.Ruler,2,Completion,F.Error) ||
            !F.Store.BeginTransaction(F.Error) ||
            !F.Store.UpsertEntity(Later.UnitEntityId,TEXT("npc"),2,TEXT("{\"combat_reward_definition_id\":5}"),F.Error) ||
            !F.Store.AppendWorldEvent(Completion,F.Error)) return false;
        FOGNativeBattleOutcome Rejected;
        TestFalse(TEXT("A later defeated life with a broken source rejects the whole batch"),
            FOGCombatRewardService(F.Store).ApplyCommittedVictory(Faulty,F.Ruler,Completion,Rejected,F.Error));
        TestTrue(TEXT("Rejected batch reports no partial outcomes and leaves parent scope active"),
            Rejected.RewardEventIds.IsEmpty() && Rejected.CreatedItemIds.IsEmpty() && F.Store.IsWriteTransactionActive());
        if (!F.Store.CommitTransaction(F.Error)) return false;
        TestEqual(TEXT("Earlier defeated enemy wallet grant did not escape rejection"),F.Balance(F.Ruler),int64(20));
        TArray<FOGWorldEvent> Awards;
        TestTrue(TEXT("Earlier defeated enemy receipt did not escape rejection"),
            F.Store.ListWorldEvents(F.Ruler,TEXT("combat_reward_claimed"),true,16,Awards,F.Error) && Awards.IsEmpty());
    }
    FOGNativeBattleOutcome Outcome;
    if (!TestTrue(TEXT("Commit finishing action and source rewards together"),Commit(Outcome))) return false;
    TestTrue(TEXT("Actual victory and actual created item recorded"),Outcome.bVictory && Outcome.RewardEventIds.Num()==1 && Outcome.CreatedItemIds.Num()==1);
    TestEqual(TEXT("Real wallet receives exact reward"),F.Balance(F.Ruler),static_cast<int64>(25));
    const auto GrantedItem=Outcome.CreatedItemIds[0];
    Before.BattleId=After.BattleId=FOGEntityId::NewId();
    if (!TestTrue(TEXT("A second encounter can finish against the same canonical life"),Commit(Outcome))) return false;
    TestTrue(TEXT("The same enemy life never pays twice"),Outcome.RewardEventIds.IsEmpty() && Outcome.CreatedItemIds.IsEmpty());
    TestEqual(TEXT("No repeat currency grant"),F.Balance(F.Ruler),static_cast<int64>(25));
    F.Store.Close(); if (!F.Store.Open(F.Database,F.Error)) return false;
    bool Found=false; FOGItemInstanceRecord Item;
    if (!F.Store.TryReadItemInstance(GrantedItem,Found,Item,F.Error)) return false;
    TestTrue(TEXT("Victory output survives cold reopen"),Found && Item.OwnerEntityId==F.Ruler && Item.DefinitionId==F.Product->DefinitionId);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGObjectActionCallerSavepointTest,
    "OfflineGame.Objects.Crafting.RejectedNestedActionLeavesParentTransactionIntact",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGObjectActionCallerSavepointTest::RunTest(const FString&)
{
    FObjectActionFixture F;
    if (!F.Open()) return false;
    FOGObjectActionService Service(F.Store);
    FOGObjectActionContext Context; Context.RulerId=F.Ruler;
    FOGObjectActionPreview Review;
    if (!Service.Preview(*F.Craft,Context,2,Review,F.Error) || !Review.bCanApply) return false;
    const auto Request=FOGEntityId::NewId();
    const FString OutputKey=Request.ToString()+TEXT("|output|0");
    FGuid Occupied;
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*OutputKey),EGuidFormats::Digits,Occupied) ||
        !F.Store.BeginTransaction(F.Error) ||
        !F.Store.UpsertEntity(FOGEntityId(Occupied),TEXT("test_collision"),2,TEXT("{}"),F.Error) ||
        !F.Store.SetResourceBalance(F.Merchant,ObjectTestId(TEXT("currency")),41,F.Error)) return false;
    TArray<FOGEntityId> Created; bool Already=false;
    TestFalse(TEXT("Late output identity collision rejects the nested action"),
        Service.ApplyWithinTransaction(*F.Craft,Review,Request,2,Already,Created,F.Error));
    TestTrue(TEXT("Fixture reached the late output allocation failure"),F.Error.Contains(TEXT("Output identity already exists")));
    TestTrue(TEXT("Failure leaves the outer work open with no new outcomes"),
        F.Store.IsWriteTransactionActive() && Created.IsEmpty() && !Already);
    if (!F.Store.CommitTransaction(F.Error)) return false;
    TestEqual(TEXT("Parent change committed normally"),F.Balance(F.Merchant),int64(41));
    TestEqual(TEXT("Nested rejection cannot debit the buyer"),F.Balance(F.Ruler),int64(20));
    bool Found=false; FOGItemInstanceRecord Ingredient;
    TestTrue(TEXT("Nested rejection cannot consume the real ingredient"),
        F.Store.TryReadItemInstance(F.Ingredient,Found,Ingredient,F.Error) && Found && Ingredient.OwnerEntityId==F.Ruler);
    FOGWorldEvent Event;
    TestTrue(TEXT("Failed action has no immutable receipt"),
        F.Store.TryReadWorldEvent(Request,Found,Event,F.Error) && !Found);
    return true;
}

#endif
