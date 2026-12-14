#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Gacha/OGGachaDefinitions.h"
#include "OGNativeAcquisitionModelWidget.generated.h"

class UButton;
class UWidgetTree;
class UTextBlock;
class UVerticalBox;
class USizeBox;
class UOGGameCoreSubsystem;
class UOGNativeAcquisitionModelWidget;
class UOGNativeCharacterInspectionWidget;
class AOGGate12CharacterPreviewStage;
class IOGWorldStore;

/** Page-scoped, one real inspected model at a time, including long histories. */
struct OFFLINEGAME_API FOGAcquisitionCameraGroup
{
    static void Release(TSharedPtr<FOGAcquisitionCameraGroup>& Group);
    bool CloseActive();
private:
    friend class UOGNativeAcquisitionModelWidget;
    TWeakObjectPtr<UOGNativeAcquisitionModelWidget> Active;
    bool bRetired=false;
};

/** A saved draw is not permission to spend again, follow a transferred copy
 * or show somebody else's current form. This inline control owns no player
 * selection, gameplay Pawn, drawing cursor or recovery state. */
UCLASS()
class OFFLINEGAME_API UOGNativeAcquisitionModelWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    static void Offer(UWidgetTree& Tree,UVerticalBox& Parent,UOGGameCoreSubsystem* Core,
        FOGEntityId Ruler,FOGGachaPullResult Result,TSharedPtr<FOGAcquisitionCameraGroup>& Cameras);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float Delta) override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Event) override;
private:
    friend struct FOGAcquisitionCameraGroup;
    UFUNCTION() void ToggleModel();
    bool ResolveCurrent(const TSharedPtr<FOGAcquisitionCameraGroup>& Page,bool bVerifyReceipt) const;
    void CloseModel();
    void Unavailable();
    void OnBackground();

    UPROPERTY(Transient) TObjectPtr<UButton> Toggle;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Caption;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Note;
    UPROPERTY(Transient) TObjectPtr<USizeBox> Frame;
    UPROPERTY(Transient) TObjectPtr<UOGNativeCharacterInspectionWidget> Inspection;
    TWeakObjectPtr<AOGGate12CharacterPreviewStage> Stage;
    TWeakObjectPtr<UOGGameCoreSubsystem> BoundCore;
    TWeakPtr<FOGAcquisitionCameraGroup> Group;
    TSoftClassPtr<AActor> Source;
    FOGEntityId OwnerId,Origin;
    FOGGachaPullResult Draw;
    const IOGWorldStore* Database=nullptr;
    uint64 Epoch=0;
    FDelegateHandle BackgroundHandle;
    bool bOpening=false;
};
