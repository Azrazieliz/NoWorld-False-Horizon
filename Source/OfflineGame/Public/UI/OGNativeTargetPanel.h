#pragma once

#include "Blueprint/UserWidget.h"
#include "UI/OGUiViewModels.h"
#include "OGNativeTargetPanel.generated.h"

class AOGWorldPrototypeCharacter;
class UButton;
class UCanvasPanel;
class UCanvasPanelSlot;
class UHorizontalBox;
class UScrollBox;
class UTextBlock;
class UVerticalBox;

/** Read-only, safe-zone status inspection. Never selects a recipient, pauses a
 * clock, mutates knowledge or substitutes a hidden combat snapshot for a fact. */
UCLASS()
class UOGNativeTargetPanel : public UUserWidget
{
    GENERATED_BODY()
public:
    bool Open(AOGWorldPrototypeCharacter& Character,const FOGEntityId& BattleId,
        const FOGEntityId& SubjectId,int32 EffectIndex);
    bool Synchronize(AOGWorldPrototypeCharacter& Character);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
private:
    UFUNCTION() void Close();
    UFUNCTION() void Previous();
    UFUNCTION() void Next();
    void Step(int32 Delta);
    UButton* MakeButton(UHorizontalBox& Row,const FString& Title);
    void Show(const TArray<FString>& Lines,int32 Count);
    UPROPERTY(Transient) TObjectPtr<UCanvasPanel> SafeCanvas;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> Placement;
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> Scroll;
    UPROPERTY(Transient) TObjectPtr<UHorizontalBox> Footer;
    UPROPERTY(Transient) TObjectPtr<UButton> Earlier;
    UPROPERTY(Transient) TObjectPtr<UButton> Later;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> PageLabel;
    TWeakObjectPtr<AOGWorldPrototypeCharacter> Observer;
    TWeakObjectPtr<AActor> Locked;
    FOGEntityId Owner,Subject,Battle;
    FOGHudStatusEffectViewModel PinnedEffect;
    int32 Selected=INDEX_NONE;
    int32 Page=0,PageCount=1,DisplayedPage=INDEX_NONE;
    int64 OwnershipTick=-1,OwnershipSequence=-1;
    bool bPersonal=false;
    int64 ReadoutSequence=-1,ReadoutQuarter=-1;
    uint64 ReadoutRevision=0;
    TArray<FString> Displayed;
    FVector2D AppliedSize=FVector2D::ZeroVector;
};
