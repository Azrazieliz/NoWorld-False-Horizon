#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "UI/OGUiViewModels.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGNativeContentLibrary.h"
#include "Runtime/OGPlayerRetainedContentRevision.h"
#include "UI/OGGate12ExploredMapWidget.h"
#include "World/OGDomainManagement.h"
#include "UI/OGNativeRecordsPresentation.h"
#include "World/OGOwnedEquipmentService.h"
#include "Narrative/OGNarrativeService.h"
#include "Types/SlateEnums.h"
#include "Objects/OGObjectActionService.h"
#include "World/OGInventoryStorageService.h"
#include "World/OGRulerDiplomacyService.h"
#include "World/OGGatheringDispatch.h"
#include "Gacha/OGGachaService.h"
#include "Combat/OGTurnFormationPresets.h"
#include "Runtime/OGPackageReportManagementRecords.h"
#include "Content/OGDefinitionLibrary.h"
#include "OGGate12NativeRulerWidget.generated.h"

class FOGOptionalPackageHost;
struct FOGSignedDeliverySet;
struct FOGCharacterVersionReview;
struct FOGPlayerTechniqueSheet;
struct FOGDirectedDevelopmentSheet;
struct FOGCharacterTechniqueIndex;
struct FOGSemanticCaptionProjection;
class FOGDeliveryApplicationReview;
class FOGAndroidStorageMove;
class FOGAndroidPackageAccess;
class FOGContentStorageReview;

class UVerticalBox;
class UTextBlock;
class UProgressBar;
class USizeBox;
class UCanvasPanel;
class UMaterialInstanceDynamic;
class UScaleBox;
class UOGGate12ExploredMapWidget;
class UImage;
class UTexture2D;
class FOGDefinitionConsumerLease;
class UHorizontalBox;
class UUniformGridPanel;
class UScrollBox;
class UWrapBox;
class UOGNativePresentationBackdrop;
class UOGNativeLogisticsWidget;
class UOGNativeMilitaryWidget;
class UOGNativeDomainConceptWidget;
class UOGNativeAcquisitionPlanWidget;
class UEditableTextBox;
class UOGGate12CharacterVisualCatalog;
class AOGGate12CharacterPreviewStage;
class UOGGate12RulerSessionSubsystem;
class UOGGameCoreSubsystem;
class UOGObjectOfferDefinitionReceiver;
class UOGGate12NativeRulerWidget;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOGGate12WorldPresentationRequested);

/** Native UMG action element; no transparent hotspots over screenshots. */
UCLASS()
class OFFLINEGAME_API UOGGate12RulerActionButton : public UButton
{
    GENERATED_BODY()
public:
    UOGGate12RulerActionButton(const FObjectInitializer& ObjectInitializer);

    UPROPERTY(Transient)
    TObjectPtr<UOGGate12NativeRulerWidget> RulerWidget;

    UPROPERTY(Transient)
    FString ActionId;

    UFUNCTION()
    void InvokeAction();
};

/**
 * Gate12 native Ruler screens, shared live surfaces and canonical transactions.
 *
 * Built from real UMG widgets, reads the canonical Gate12 session, and keeps
 * UI transient. Installed original artwork and native material consumers use
 * the shared presentation driver without altering gameplay or persistence.
 *
 * Three exactly uniform tall roster columns (width/height 0.445), one tile
 * per real owned Identity; repeat Manifestations remain inside the detail.
 * No synthetic Ruler, gacha banner, currency, chip or character.
 */
UCLASS(Blueprintable)
class OFFLINEGAME_API UOGGate12NativeRulerWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    UPROPERTY(BlueprintAssignable, Category="OfflineGame|Ruler|Native")
    FOGGate12WorldPresentationRequested OnWorldPresentationRequested;

    /** Authored asset manifest; missing 2D art is allowed. */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="OfflineGame|Ruler|Visuals")
    TObjectPtr<UOGGate12CharacterVisualCatalog> VisualCatalog;

    UFUNCTION(BlueprintCallable, Category="OfflineGame|Ruler|Visuals")
    void SetVisualCatalog(UOGGate12CharacterVisualCatalog* InCatalog);

    UOGGate12CharacterVisualCatalog* GetVisualCatalog() const { return VisualCatalog; }

    void ShowWorldTransitionError(const FString& Error);
    void ShowHistoryUnavailable();
    /** Existing NPC/world interactions can open this same native transaction interface. */
    UFUNCTION(BlueprintCallable,Category="OfflineGame|Ruler|Objects")
    bool OpenWorldObjectActions(const FOGEntityId& Counterparty,
        UOGObjectOfferDefinitionReceiver* Receiver,FString& Error);

    UFUNCTION(BlueprintCallable, Category="OfflineGame|Ruler|Native")
    void RefreshFromCanonical();

    UFUNCTION(BlueprintCallable, Category="OfflineGame|Ruler|Native")
    void InvokeAction(const FString& Action);

    UFUNCTION(BlueprintPure, Category="OfflineGame|Ruler|Native")
    static int32 GetApprovedRosterColumns() { return 3; }

    UFUNCTION(BlueprintPure, Category="OfflineGame|Ruler|Native")
    static float GetApprovedRosterCardRatio() { return 0.445f; }

    void HandleBack();
    bool HasAcquisitionOverlay() const;
    FOGSemanticCaptionProjection ReadLobbyCaption() const;

protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& KeyEvent) override;

private:
    FOGOptionalPackageHost* GetVisualPackageHost() const;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> Screen;

    UPROPERTY(Transient)
    TObjectPtr<UImage> FrozenSceneArtwork;
    TSharedPtr<FOGDefinitionConsumerLease> FrozenSceneArtworkLease;

    // Figma-authored interface chrome only; interactions remain native UMG.
    UPROPERTY(Transient)
    TObjectPtr<UImage> Gate10FigmaGachaChrome;

    bool bGachaChromeWasVisible = false;

    // Own the live character UI cutout for the full scene capture lifetime.
    UPROPERTY(Transient)
    TObjectPtr<UMaterialInstanceDynamic> LivePreviewCutoutMaterial;

    UPROPERTY(Transient)
    TObjectPtr<UScaleBox> Gate10PortraitGachaScale;

    UPROPERTY(Transient)
    TObjectPtr<UCanvasPanel> Gate10PortraitGachaCanvas;

    UPROPERTY(Transient)
    TObjectPtr<UTexture2D> LoadedSceneTexture;

    FString LoadedSceneSource;

    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> Content;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> PageScroll;
    UPROPERTY(Transient) TObjectPtr<USizeBox> HomeSceneBounds;
    UPROPERTY(Transient) TObjectPtr<UOGNativePresentationBackdrop> HomeScene;
    friend class UOGGate12RulerActionButton;
    bool AcceptsActionFrom(const UWidget& Sender) const;
    bool bAcceptsRulerInput = false;
    bool bDispatchingRulerTap = false;
    void InvalidateRulerNavigation();
    TMap<FString,float> PageScrollOffsets;
    TArray<FString> PageScrollRecency;
    TWeakObjectPtr<UWidget> PageSectionAnchor;
    FString CurrentPageKey;
    bool bRestorePageScroll = false;
    bool bLastLayoutWide = false;
    FName PlayerActionContext;
    FString NavigationKey() const;
    void SavePageScroll();
    void NavigateBack();
    void AddCompactAction(UWrapBox* Parent,const FString& Caption,const FString& Action,bool Selected=false);
    void BuildRosterControls();
    void RefreshRosterFilterChoices();
    void ProjectRosterPage(const UOGGate12RulerSessionSubsystem& Session,TArray<int32>& IdentityIndices);
    void UpdateRosterPaging(int32 First,int32 Count,int32 Total);
    void ResetRosterView();
    bool HandleRosterControl(const FString& Action);
    void BuildManifestationManagement(const FOGRosterIdentityViewModel& Identity,const FOGRosterManifestationViewModel& Selected,UVerticalBox* Parent);
    bool HandleManifestationManagement(const FString& Action);
    UFUNCTION() void CommitManifestationLabel(const FText& Text,ETextCommit::Type Method);
    FOGContentId ManagementIdentity;
    FOGEntityId ManagementManifestation;
    UPROPERTY(Transient) TObjectPtr<UEditableTextBox> ManifestationLabelEditor;
    void BuildCharacterSections(UVerticalBox* Parent,const FOGRosterIdentityViewModel& Identity,const FOGRosterManifestationViewModel& Selected);
    void BuildCharacterSkillRows();
    void BuildTechniqueKit(UVerticalBox& Parent,const FOGRosterIdentityViewModel& Identity,
        const FOGRosterManifestationViewModel& Copy,bool bControllable);
    void ResetTechniqueReview();
    void InterruptTechniqueReview();
    FString TechniquePageKey() const;
    bool BuildTechniqueEditor(const FOGRosterIdentityViewModel& Identity);
    bool HandleTechniqueAction(const FString& Action);
    TSharedPtr<FOGPlayerTechniqueSheet> TechniqueSheet;
    FOGEntityId TechniqueFeedbackCopy;
    FString TechniqueFeedback;
    FDelegateHandle TechniqueBackgroundHandle;
    bool bApplyingTechniques=false,bTechniqueInterrupted=false;
    void BuildCharacterComparison(UVerticalBox* Parent,const FOGRosterIdentityViewModel& Identity,const FOGRosterManifestationViewModel& Selected);
    bool HandleCharacterSectionAction(const FString& Action);
    void BuildVersionChoices(UVerticalBox& Parent,const FOGRosterIdentityViewModel& Identity,
        const FOGRosterManifestationViewModel& Copy,const FOGManifestationDetailViewModel& Detail);
    bool BuildVersionReview(const FOGRosterIdentityViewModel& Identity);
    bool HandleVersionAction(const FString& Action);
    void ResetVersionChoices();
    void InterruptVersionReview();
    TMap<FString,TSharedPtr<FOGCharacterVersionReview>> DisplayedVersions;
    TMap<FString,FString> DisplayedVersionNames;
    TSharedPtr<FOGCharacterVersionReview> PendingVersion;
    FString ReviewedVersionName,VersionConfirmation,VersionFeedback;
    FDelegateHandle VersionBackgroundHandle;
    int64 VersionLibraryRevision=-1;
    int32 VersionPage=0,VersionLastPage=0;
    bool bChangingVersion=false,bVersionInterrupted=false,bVersionRefreshPending=false;
    UFUNCTION() void HandleCharacterSkillSearch(const FText& Search);
    int32 CharacterSection=0; // overview, skills, equipment, progression, forms, Manifestations, history, Classes
    FString CharacterSkillQuery;
    FName CharacterSkillState;
    TWeakObjectPtr<UEditableTextBox> CharacterSkillSearchField;
    TSharedPtr<FOGCharacterTechniqueIndex> CharacterSkillIndex;
    int32 CharacterSkillPage=0,CharacterSkillLastPage=0;
    int32 ComparisonPage=0,ComparisonLastPage=0;
    float CharacterSkillSearchDelay=0.f;
    FOGEntityId CharacterContestFirst,CharacterContestNext,DisplayedLiveContest;
    TArray<FOGEntityId> CharacterContestBack;
    TSet<FOGEntityId> DisplayedContestHistory;
    FOGEntityId CharacterSectionManifestation,ComparedManifestation;
    FOGWorldEventCursor CharacterHistoryBefore,CharacterHistoryNext;
    TArray<FOGWorldEventCursor> CharacterHistoryBack;
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> CharacterSkillRows;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> CharacterSkillSummary;

    // The Characters destination fills the full available portrait area.
    // Updated only on a genuine geometry change, not every frame.
    UPROPERTY(Transient)
    TObjectPtr<USizeBox> FullPageEmptyCharactersStage;
    float LastCharactersViewportHeight = 0.f;

    UPROPERTY(Transient)
    TObjectPtr<UHorizontalBox> NavigationBar;

    UPROPERTY(Transient)
    TObjectPtr<UUniformGridPanel> RosterGrid;

    UPROPERTY(Transient)
    TObjectPtr<UOGGate12ExploredMapWidget> TerritoryMapWidget;

    UPROPERTY(Transient)
    TObjectPtr<AOGGate12CharacterPreviewStage> PreviewStage;

    UPROPERTY(Transient)
    TArray<TObjectPtr<AOGGate12CharacterPreviewStage>> RosterPreviewStages;

    FString RosterSearchQuery;
    TWeakObjectPtr<UEditableTextBox> RosterSearchField;
    TWeakObjectPtr<UWrapBox> RosterPagesAbove,RosterPagesBelow;
    TWeakObjectPtr<UTextBlock> RosterResultCount;
    TMap<FOGContentId,FOGEntityId> RosterDisplayedCopies;
    TMap<FOGContentId,FOGNativeUiLabel> RosterRanks,RosterClasses,RosterFantasms;
    FOGEntityId RosterViewRuler;
    int32 RosterPage=0,RosterPageCount=0;
    uint64 RosterQueryRevision=0;
    float RosterSearchDelay=0.f;
    float LastRosterLayoutWidth=0.f;
    int32 RosterSortMode = 0; // name, rank, class, rarity, World Fantasm, level, Manifestations
    bool bRosterDescending = false;
    bool bRosterFiltersOpen = false;
    bool bRosterFavoritesOnly = false;
    bool bRosterProtectedOnly = false;
    int32 RosterColumns = 3;
    FOGContentId RosterRankFilter, RosterClassFilter, RosterFantasmFilter;
    FName RosterRarityFilter;
    TArray<FOGNativeUiLabel> RosterRankOptions, RosterClassOptions, RosterFantasmOptions;
    TArray<FName> RosterRarityOptions;
    int32 OpenIdentityIndex = INDEX_NONE;
    FOGContentId OpenIdentityStableId;
    // Inspecting a copy is local to this page; it never changes World control.
    FOGEntityId InspectedManifestation;
    FOGEntityId ViewedManifestation(const FOGRosterIdentityViewModel& Identity) const;
    FOGEntityId DisplayedDetailManifestation;
    FOGContentId DisplayedDetailVersion;
    int64 DisplayedAppearanceRevision = -1;
    // UI preference only: never changes wardrobe, ownership, or world state.
    bool bPrefer3DCharacterPresentation = false;
    // Diagnostic artwork viewer only; not a real owned Manifestation.
    bool bDevelopmentQaViewerOpen = false;
    // -1 is the four-destination Records hub; 4 is independent content management.
    int32 RecordsSection = -1;
    TMap<FOGContentId,FOGContentPackageRecord> VisibleContentPackages;
    FOGEntityId ContentPackageRulerId;
    FString ContentPackageFeedback;
    // Untrusted staged Android documents; never canonical installation authority.
    FString ContentDeliveryStage;
    FGuid ContentDeliveryDiscardToken;
    TSharedPtr<FOGSignedDeliverySet> ContentDeliverySet;
    TSharedPtr<FOGDeliveryApplicationReview> ContentDeliveryApplication;
    TSharedPtr<FOGContentStorageReview> ContentStorage;
    TSharedPtr<FOGDeliveryApplicationReview> ContentRepair;
    TSharedPtr<FOGAndroidStorageMove> ContentMove;
    TSharedPtr<FOGAndroidPackageAccess> ContentArchive;
    FString PendingCatalogReviewStage;
    int32 LastStagedMemberCount=INDEX_NONE;
    FString PendingContentTransferPath;
    double NextContentTransferCheck=0.0;
    bool bContentPackageCommandInFlight=false;
    bool bContentPackagesRefresh=false;
    FOGNativeContentLibrary ContentLibrary;
    FOGNativeContentDisableReview ContentDisableReview;
    FOGContentId ExpandedContentPackage;
    FOGContentId RetainedContentTarget;
    FOGContentPackageRecord RetainedContentCurrent;
    TArray<FOGPlayerRetainedRevision> RetainedContentChoices;
    int32 PendingRetainedContentChoice=INDEX_NONE;
    FGuid RetainedContentReviewToken;
    FString ExternalContentSource;
    FString ExternalContentStage;
    bool bExternalContentReview=false;
    void ClearExternalContentReview();
    UFUNCTION() void HandleExternalContentSource(const FText& Source);
    FString ContentPackageSearch;
    FString ContentPackageFocusAction;
    FName ContentPackageGroup;
    int32 ContentPackageStateFilter=0;
    int32 ContentPackageVisibleLimit=24;
    float LastContentLibraryWidth=0.f;
    TWeakObjectPtr<UVerticalBox> ContentPackageRows;
    TWeakObjectPtr<UTextBlock> ContentPackageSummary;
    TWeakObjectPtr<UOGDefinitionLibrary> ContentObservedLibrary;
    FDelegateHandle ContentLibraryHandle;
    FOGEntityId TerritoryStrategyRuler;
    UPROPERTY(Transient) TObjectPtr<UOGNativeLogisticsWidget> NativeLogisticsPanel;
    UPROPERTY(Transient) TObjectPtr<UOGNativeMilitaryWidget> NativeMilitaryPanel;
    UPROPERTY(Transient) TObjectPtr<UOGNativeDomainConceptWidget> NativeDomainConceptPanel;
    int32 TerritorySection=0;
    bool bTerritoryDomainsOnly=false;
    bool bTerritoryCommandBusy=false;
    FString TerritorySearch;
    FString TerritoryFeedback;
    TMap<FOGEntityId,FText> TerritoryNames;
    TMap<FOGEntityId,FOGTerritorySummaryViewModel> TerritoryChoices;
    TWeakObjectPtr<UVerticalBox> TerritoryHoldingRows;
    FOGExploredMapViewState TerritoryMapView;
    // Atlas navigation is scoped to the current Ruler. Never a source of discovery.
    bool bAtlasTrail=false;
    FOGEntityId AtlasSite,AtlasReality;
    int32 AtlasPage=0;
    FString AtlasSearch;
    UPROPERTY(Transient) TObjectPtr<UEditableTextBox> AtlasSearchEditor;
    UFUNCTION() void CommitAtlasSearch(const FText& Search,ETextCommit::Type Method);
    TArray<FOGEntityId> AtlasTrail;
    int32 TerritoryHoldingPage=0;
    TSet<FOGEntityId> AtlasLinks,AtlasRealities;
    void BuildTerritoryAtlas(UOGGate12RulerSessionSubsystem& Session);
    TMap<FOGEntityId,FOGDomainCoreRecord> VisibleDomainCores;
    FOGEntityId SelectedDomainCore;
    FOGEntityId SelectedDomainTarget;
    FOGContentId SelectedDomainConstruction;
    TMap<FString,FOGEntityId> DomainTargetOptions;
    TSet<FOGContentId> VisibleGenesisProfiles;
    FName PendingTerritoryAction;
    FOGEntityId PendingTerritoryRequest;
    FOGDomainOperationReview PendingDomainOperation;
    FOGDomainGenesisReview PendingDomainGenesis;
    FOGEntityId ExpandedReportId;
    FOGEntityId ExpandedReportOwner;
    FOGEntityId NativeRecordsRuler;
    TMap<int32,FOGNativeRecordsQuery> NativeRecordsQueries;
    TArray<FOGNativeRecordRow> NativeRecordEntries;
    TMap<FOGEntityId,FOGReportRecord> NativeRecordReports;
    TWeakObjectPtr<UVerticalBox> NativeRecordRows;
    TWeakObjectPtr<UEditableTextBox> NativeRecordSearchWidget;
    FOGWorldEventCursor NativeRecordsBefore,NativeRecordsNext;
    TArray<FOGWorldEventCursor> NativeRecordsBack;
    FOGKnowledgeFactCursor NativeKnowledgeBefore,NativeKnowledgeNext;
    TArray<FOGKnowledgeFactCursor> NativeKnowledgeBack;
    FString OpenNativeRecordKey;
    FOGEntityId OpenNativeSourceEvent;
    FString NativeRecordsFeedback;
    FString NativeRecordFocusAction;
    FString SourceRecordAction;
    bool ReturnToSourceRecord(UOGGate12RulerSessionSubsystem& Session);
    int32 NativeRecordsSection=-1;
    int32 NativeRecordsVisibleLimit=24;
    int32 NativeReportStatus=0;
    bool bNativeRecordCommandBusy=false;
    FOGEntityId GachaContextRulerId;
    FOGContentId GachaContextBannerId;
    TArray<FOGContentId> VisibleGachaBannerIds;
    int64 GachaNextScheduleTick = -1;
    TSharedPtr<FOGWorldStoreCommittedEvents> GachaEventFeed;
    FDelegateHandle GachaEventHandle,GachaLibraryHandle;
    FOGGachaBatchPreview PendingGachaReview;
    FOGEntityId PendingGachaRequestId;
    TArray<FOGGachaBatchPreview> GachaQuotes;
    TArray<FOGGachaPullResult> GachaSavedResults;
    UPROPERTY(Transient) TArray<TObjectPtr<UOGGate12RulerActionButton>> GachaDrawButtons;
    UPROPERTY(Transient) TArray<TObjectPtr<UTextBlock>> GachaCostLabels;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> GachaWalletLabel;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> GachaPityLabel;
    UPROPERTY(Transient) TObjectPtr<UProgressBar> GachaPityBar;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> GachaReviewStatus;
    UPROPERTY(Transient) TObjectPtr<UOGGate12RulerActionButton> GachaConfirmButton;
    FString GachaFeedback;
    int32 GachaRevealedResults=0;
    double GachaRevealEndsAt=0.0;
    bool bGachaRevealCue=false;
    UPROPERTY(Transient) TObjectPtr<UWidget> GachaAnimatedReveal;
    bool bGachaDirty=true,bGachaCommandInFlight=false,bGachaDefinitionsDirty=false;
    bool bGachaHistoryExpanded = false;
    bool bGachaRatesExpanded = false;
    bool bGachaResultsExpanded = false;
    FOGEntityId SelectedTerritoryId;
    FOGEntityId GatheringRulerId,GatheringTerritoryId,GatheringRequest;
    FOGEntityId GatheringRecallOrder;
    int64 GatheringRecallRevision = -1;
    int32 GatheringHistoryPage = 0;
    TArray<FOGEntityId> GatheringParticipants;
    FOGGatheringDispatchQuote PendingGathering;
    FString GatheringFeedback;
    bool bGatheringOpen=false,bGatheringBusy=false,bGatheringRefresh=false;
    FOGEntityId DiplomacyRulerId,DiplomacyOwnFaction,DiplomacyOtherFaction,DiplomacyRequest;
    FOGRulerDiplomacyReview PendingDiplomacy;
    FString DiplomacyFeedback;
    bool bDiplomacyOpen=false,bDiplomacyBusy=false;
    int32 SelectedTerritoryOverlayIndex = 0;
    FOGEntityId ProjectOrdersRulerId;
    FOGEntityId ProjectOrdersTerritoryId;
    FOGContentId PendingProjectDefinitionId;
    FGuid PendingProjectReviewId;
    int64 PendingProjectLibraryRevision = -1;
    bool bProjectOrdersOpen = false;
    bool bProjectOrderInFlight = false;
    FString ProjectOrderFeedback;
    FString LastUiError;

    // In-memory review only: never reflected, serialized, or treated as truth.
    // Confirmation tokens and request IDs are discarded when context changes.
    FOGCharacterDevelopmentPreview PendingDevelopmentReview;
    TSharedPtr<FOGDirectedDevelopmentSheet> DirectedDevelopment;
    FDelegateHandle ExperienceBackgroundHandle;
    bool BuildDirectedDevelopment(UVerticalBox* Parent,const UOGGate12RulerSessionSubsystem& Session);
    void HandleDirectedDevelopment(const FString& Action,UOGGate12RulerSessionSubsystem& Session);
    void InterruptDirectedDevelopment();
    FString DirectedDevelopmentPageKey() const;
    FOGEntityId PendingDevelopmentRequestId;
    FOGEntityId DevelopmentContextRulerId;
    FOGContentId DevelopmentContextIdentityId;
    FOGEntityId DevelopmentContextManifestationId;
    FOGContentId DevelopmentSessionIdentityId;
    FOGEntityId DevelopmentSessionManifestationId;
    FString DevelopmentFeedback;
    FOGContentId ExpandedDevelopmentOption;
    FString DevelopmentSearch;
    int32 DevelopmentStatusFilter=0;
    int32 DevelopmentPage=0;
    UPROPERTY(Transient) TObjectPtr<UEditableTextBox> DevelopmentSearchEditor;
    UFUNCTION() void CommitDevelopmentSearch(const FText& Search,ETextCommit::Type Method);
    FString DevelopmentRefreshWarning;
    bool bDevelopmentFeedbackError = false;
    bool bDevelopmentCommandInFlight = false;

    // Inventory utility page and review are transient presentation only.
    bool bInventoryOpen = false;
    bool bInventoryTargetPicker = false;
    int32 InventorySection = 0;
    int32 InventoryFilter = 0;
    int32 InventoryPage = 0;
    int32 InventoryActionFilter = 0;
    FString InventorySearch;
    TWeakObjectPtr<UVerticalBox> InventoryItemRows;
    UFUNCTION() void HandleInventorySearchChanged(const FText& Text);
    void RebuildInventoryItemRows();
    FOGEntityId InventorySelectedItemId;
    FOGEntityId InventoryContextRulerId;
    FOGContentId InventorySourceIdentity;
    FOGEntityId InventorySourceManifestation;
    FOGContentId InventoryContextIdentityId;
    FOGEntityId InventoryContextManifestationId;
    FOGInventoryStorageMove PendingStorageReview;
    FOGEntityId PendingStorageRequestId;
    FOGObjectActionPreview PendingObjectReview;
    FOGEntityId PendingObjectRequestId;
    FOGOwnedObjectWorkView PendingWorkReview;
    FOGEntityId PendingWorkRequestId;
    bool bPendingWorkCollect=false;
    FOGWorldEventCursor WorkBefore,WorkNext;
    TArray<FOGWorldEventCursor> WorkBack;
    FOGEntityId ObjectActionCounterpartyId;
    TWeakObjectPtr<UOGObjectOfferDefinitionReceiver> WorldObjectOfferReceiver;
    FGuid WorldObjectOfferLease;
    FOGEntityId WorldObjectOfferResidentSite;
    bool HasCurrentWorldObjectOffer(const FOGContentId& ActionId = FOGContentId()) const;
    bool HasCurrentWorldOfferQuote(const FOGObjectActionPreview& Review) const;
    void ClearObjectActionCounterparty();
    FOGOwnedEquipmentPreview PendingEquipmentReview;
    FOGEntityId PendingEquipmentRequestId;
    FString InventoryFeedback;
    FString InventoryRefreshWarning;
    bool bInventoryFeedbackError = false;
    bool bInventoryCommandInFlight = false;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FOGInventoryQueuedConfirmationTest;
#endif

    bool bNarrativeJournalOpen = false;
    bool bNarrativeCodexOpen = false;
    FString NarrativeCodexSearch;
    FName NarrativeCodexCategory = NAME_None;
    TWeakObjectPtr<UVerticalBox> NarrativeCodexRows;
    FOGEntityId CodexRulerId;
    FOGContentId ExpandedCodexEntry;
    TSet<FOGContentId> VisibleCodexEntries;
    int32 CodexPage=0;
    void HandleCodexAction(const FString& Action);
    FOGWorldEventCursor NarrativeMemoryBefore;
    FOGWorldEventCursor NarrativeMemoryNext;
    FOGContentId OpenNarrativeQuestId;
    TMap<FString,FOGNarrativeQuestAction> VisibleQuestActions;
    FString QuestConfirmationKey;
    int32 QuestJournalPage=0;
    bool bQuestArchive=false;
    FOGContentId OpenNarrativeDialogueId;
    FOGEntityId NarrativePageRulerId;
    FOGNarrativePreview PendingNarrativePreview;
    FOGEntityId PendingNarrativeRequestId;
    FString NarrativeFeedback;

    void BuildRoot();
    void RefreshFrozenScene(EOGRulerPrimaryDestination Destination);
    void BuildCurrentPage();
    void BuildHome();
    void BuildGacha();
    void BuildGachaPortrait();
    UPROPERTY(Transient) TObjectPtr<UOGNativeAcquisitionPlanWidget> AcquisitionPlanPanel;
    void HandleGachaAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session);
    void ResetGachaUi();
    void ReleaseGachaArtwork();
    TArray<TWeakObjectPtr<UImage>> LeasedGachaArtwork;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> GachaArtworkLeases;
    void ClearGachaReview();
    void FinishGachaReveal();
    bool AdvanceGachaReveal();
    void ObserveGacha(UOGGate12RulerSessionSubsystem& Session);
    void SynchronizeGachaUi();
    void HandleGachaEvents(const TArray<FOGWorldEvent>& Events);
    void BuildRoster();
    void ResetTurnFormationEditor();
    void ReleaseTurnFormationArtwork();
    TArray<TWeakObjectPtr<UImage>> LeasedTurnFormationArtwork;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> TurnFormationArtworkLeases;
    void BuildTurnFormationEditor(const UOGGate12RulerSessionSubsystem& Session);
    void BuildRulerCommandLoadout(const UOGGate12RulerSessionSubsystem& Session);
    void HandleTurnFormationAction(const FString& Action, UOGGate12RulerSessionSubsystem& Session);
    UFUNCTION() void UpdateFormationName(const FText& Name);
    bool bTurnFormationOpen = false;
    FOGEntityId FormationRuler;
    FOGTurnFormationPresets FormationLibrary;
    FOGTurnFormationPreset FormationDraft;
    int32 FormationSlot = INDEX_NONE;
    FString FormationFeedback;
    bool bEditingRulerCommandLoadout = false;
    TArray<FOGContentId> CommandLoadoutDraft;
    int32 CommandLoadoutSlot = INDEX_NONE;
    void RebuildRosterGrid();
    void BuildDevelopmentQaCharacterViewer();

    UFUNCTION()
    void HandleRosterSearchChanged(const FText& NewText);
    void BuildCharacterDetail();
    void BuildCharacterDevelopment(const FOGRosterIdentityViewModel& Identity,
        const FOGRosterManifestationViewModel* Manifestation,UVerticalBox* Parent);
    void AddDevelopmentPreview(UVerticalBox* Parent,
        const FOGCharacterDevelopmentPreview& Preview);
    void HandleDevelopmentAction(const FString& Action,
        UOGGate12RulerSessionSubsystem& Session);
    void ClearDevelopmentReview();
    void ResetCharacterDevelopment();
    bool SynchronizeDevelopmentContext(const UOGGate12RulerSessionSubsystem* Session);
    void BuildInventory();
    void BuildStorage(UVerticalBox* Parent,UOGGate12RulerSessionSubsystem& Session,
        const FOGEntityId& SelectedItem);
    void BuildObjectActions(UVerticalBox* Parent,UOGGate12RulerSessionSubsystem& Session);
    void BuildProduction(UVerticalBox* Parent,UOGGate12RulerSessionSubsystem& Session);
    void BuildEquipmentReview(UVerticalBox* Parent, const FOGOwnedEquipmentPreview& Review);
    void HandleInventoryAction(const FString& Action, UOGGate12RulerSessionSubsystem& Session);
    void ClearInventoryReview();
    void ResetInventoryUi();
    bool SynchronizeInventoryContext(const UOGGate12RulerSessionSubsystem* Session);
    void AddCharacterVisual(UVerticalBox* Parent, const FOGRosterIdentityViewModel& Identity, bool bThreeDimensional,
        FOGEntityId ExactCopy={},FName Surface=TEXT("Inspection"));
    struct FVisualStamp;
    struct FPresentedCharacter
    {
        FOGEntityId Ruler,ContractOwner,Copy;
        FOGContentId Identity,Version;
        FName Surface;
        bool bThreeDimensional=false,bSafe=true;
        bool Check(UOGGameCoreSubsystem* Core);
        TSharedPtr<FVisualStamp> LastCheck;
    };
    FPresentedCharacter MainVisual,FrozenVisual;
    TArray<FPresentedCharacter> RosterVisuals;
    FDelegateHandle VisualProfileHandle;
    bool bRefreshCharacterPrivacy=false;
    double RecheckCharacterVisualsAt=0.;
    void CheckCharacterVisuals(const UOGGate12RulerSessionSubsystem* Session);
    void ReleaseFrozenSceneArtwork();
    void ReleasePreviewStage();
    void ReleaseRosterPreviewStages();
    TArray<TWeakObjectPtr<UImage>> LeasedRosterArtwork;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> RosterArtworkLeases;
    TWeakObjectPtr<UImage> LeasedDetailArtwork;
    TUniquePtr<FOGDefinitionConsumerLease> DetailArtworkLease;
    void LoadSelectedPresentationPreference(const UOGGate12RulerSessionSubsystem* Session, FString& OutError);
    void BuildRecords();
    void BuildContentPackages(UOGGate12RulerSessionSubsystem& Session);
    void RefreshContentPackages();
    void RebuildContentPackageRows();
    void RestoreContentPackageFocus();
    void SuspendContentDeliveryReview();
    void ResetContentPackages();
    void ClearContentPackageReview();
    UFUNCTION() void HandleContentPackageSearch(const FText& Search);
    UFUNCTION() void HandleContentPackageCategory(FString Selected,ESelectInfo::Type Selection);
    UFUNCTION() void HandleContentPackageState(FString Selected,ESelectInfo::Type Selection);
    void HandleContentPackageReleaseEvents(const TArray<FOGWorldEvent>& Events);
    void HandleContentPackageAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session);
    void BuildNarrativeJournal();
    void BuildNativeRecords(UVerticalBox* Parent,UOGGate12RulerSessionSubsystem& Session);
    void RebuildNativeRecordRows();
    void ResetNativeRecords();
    void ResetNativeRecordPage();
    void RestoreNativeRecordFocus();
    UFUNCTION() void HandleNativeRecordSearch(const FText& Search);
    UFUNCTION() void HandleNativeRecordCategory(FString Selected,ESelectInfo::Type Selection);
    UFUNCTION() void HandleNativeRecordState(FString Selected,ESelectInfo::Type Selection);
    void HandleNativeRecordAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session);
    void BuildNarrativeCodex(UVerticalBox* Parent);
    void RebuildNarrativeCodexRows();
    UFUNCTION()
    void HandleNarrativeCodexSearch(const FText& Search);
    UFUNCTION()
    void HandleNarrativeCodexCategory(FString Selected, ESelectInfo::Type SelectionType);
    void HandleNarrativeAction(const FString& Action);
    void ClearNarrativeReview();
    void ResetNarrativePage();
    void BuildTerritory();
    void ResetTerritoryStrategy();
    void ClearTerritoryStrategyReview();
    void HandleDomainConstructionApplied();
    void SaveTerritoryMapView();
    void RebuildTerritoryHoldingRows();
    UFUNCTION() void HandleTerritorySearch(const FText& Search);
    UFUNCTION() void HandleDomainTarget(FString Selected,ESelectInfo::Type Selection);
    void BuildDomainManagement(UOGGate12RulerSessionSubsystem& Session,const FOGTerritorySummaryViewModel& Holding);
    void BuildTerritoryMilitary(const UOGGate12RulerSessionSubsystem& Session,const FOGTerritorySummaryViewModel& Holding);
    void BuildTerritoryLogistics(const UOGGate12RulerSessionSubsystem& Session,const FOGTerritorySummaryViewModel& Holding);
    void HandleTerritoryStrategyAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session);
    void BuildGathering(UOGGate12RulerSessionSubsystem& Session,const FOGTerritorySummaryViewModel& Holding);
    void HandleGatheringAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session);
    void ResetGathering();
    void HandleGatheringEvents(const TArray<FOGWorldEvent>& Events);
    void BuildDiplomacy(UOGGate12RulerSessionSubsystem& Session);
    void HandleDiplomacyAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session);
    void ResetDiplomacy();
    void BuildTerritoryProjectOrders(const UOGGate12RulerSessionSubsystem& Session,
        const FOGTerritorySummaryViewModel& Holding);
    void HandleTerritoryProjectAction(const FString& Action, UOGGate12RulerSessionSubsystem& Session);
    void ClearTerritoryProjectReview();
    void ResetTerritoryProjectOrders();
    void BuildNav();
    void AddMessage(UVerticalBox* Parent, const FString& Value, int32 FontSize = 22,
        FLinearColor Tint = FLinearColor(0.83f, 0.84f, 0.88f, 1.0f));
    void AddAction(UVerticalBox* Parent, const FString& Title, const FString& Action,
        bool bEnabled = true);
};
