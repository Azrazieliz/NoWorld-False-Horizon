#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Gacha/OGAcquisitionPlan.h"
#include "Types/SlateEnums.h"
#include "OGNativeAcquisitionPlanWidget.generated.h"

class UVerticalBox;
class UTextBlock;
class UScrollBox;
class UOGGameCoreSubsystem;
class IOGWorldStore;
class UOGNativeAcquisitionPlanWidget;
struct FOGAcquisitionCameraGroup;

UCLASS()
class OFFLINEGAME_API UOGAcquisitionPlanButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeAcquisitionPlanWidget> Panel;
    FString Action;
    uint64 Generation=0;
    UFUNCTION() void Invoke();
};
UCLASS()
class OFFLINEGAME_API UOGAcquisitionPlanInput : public UEditableTextBox
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeAcquisitionPlanWidget> Panel;
    FString Field;
    uint64 Generation=0;
    UFUNCTION() void Changed(const FText& Text);
};
UCLASS()
class OFFLINEGAME_API UOGAcquisitionPlanSelector : public UComboBoxString
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeAcquisitionPlanWidget> Panel;
    FName Field;
    uint64 Generation=0;
    UFUNCTION() void Changed(FString Selected,ESelectInfo::Type Selection);
};

/** Native exact-budget editor and resumable driver over the canonical plan.
 * One real draw is committed per advance; closing/backgrounding stops this
 * driver without cancelling or recreating the durable acquisition request. */
UCLASS()
class OFFLINEGAME_API UOGNativeAcquisitionPlanWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void Open(const FOGEntityId& Ruler,const FOGGachaBannerDefinition& Banner);
    void Close();
    void NavigateBack() { if (IsInViewport() && IsVisible() && !HandleBack()) Close(); }
    void Invoke(const FString& Action,uint64 Generation);
    void Edit(const FString& Field,const FString& Text,uint64 Generation);
    void Select(FName Field,const FString& Selected,uint64 Generation);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> PageScroll;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> ProgressText;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> SpendingText;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    const IOGWorldStore* BoundStore=nullptr;
    uint64 BoundDatabaseEpoch=0,ViewSerial=0;
    int64 LibraryRevision=-1;
    FOGEntityId Owner;
    FOGGachaBannerDefinition Banner;
    FOGAcquisitionPlanRequest Draft;
    FOGAcquisitionPlanPreview Review;
    FOGAcquisitionPlanView Active;
    FOGAcquisitionResultPage HistoryPage;
    TArray<FOGAcquisitionPlanView> Saved;
    TArray<FOGGachaPullResult> RecentResults;
    TSharedPtr<FOGAcquisitionCameraGroup> ResultCameras;
    TMap<FString,FString> Inputs;
    TMap<FName,TMap<FString,FOGContentId>> Choices;
    TMap<FString,FName> Rarities;
    FString Feedback;
    FDelegateHandle BackgroundHandle,ForegroundHandle;
    int32 OfferStart=0,SavedStart=0;
    bool bArchiveOnly=false,bSuspended=false,bResetScroll=false;
    double NextAdvance=0;
    bool bRevealEach=true,bReviewCancel=false,bReducedMotion=false;
    bool bManualDraw=false;
    FString ResultCaption(const FOGGachaPullResult& Result) const;
    bool bBusy=false,bRunning=false,bRefresh=false,bSubmitted=false,bSourceChanged=false;
    bool Resolve(FString& Error) const;
    void Release();
    void Background();
    void Foreground();
    void ReadSaved();
    void ReadResults(int64 ThroughOrdinal,bool bLatestOnly=false);
    void ShowResults();
    void ShowOffer();
    void ReturnToList();
    void ReviewChangedPool();
    void ConfirmChangedPool();
    bool HandleBack();
    void Rebuild();
    void RefreshProgress();
    void ReviewDraft();
    void Advance();
    void ClearReview();
    void Text(const FString& Value,ETextJustify::Type Align=ETextJustify::Left,bool Heading=false);
    void Button(const FString& Caption,const FString& Action,bool Enabled=true);
    void Input(const FString& Label,const FString& Field);
    void Selector(FName Field,const FString& Label,const TArray<FString>& Options,const FString& Selected);
    FString IdentityName(const FOGContentId& Id) const;
    FString ResourceName(const FOGContentId& Id) const;
};
