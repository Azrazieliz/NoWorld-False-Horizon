#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "OGNativeInteractionWidget.generated.h"

class UOGFoundationInteractionHost;
class UOGNativeInteractionWidget;
class UVerticalBox;
class UTextBlock;

UCLASS()
class OFFLINEGAME_API UOGInteractionActionButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeInteractionWidget> Screen;
    FName Action;
    uint64 RowRevision=0;
    UFUNCTION() void Invoke();
};

DECLARE_MULTICAST_DELEGATE(FOGNativeInteractionClosed);

/** Real responsive UMG controls over the canonical native interaction Host. */
UCLASS()
class OFFLINEGAME_API UOGNativeInteractionWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void BindHost(UOGFoundationInteractionHost* InHost);
    void Activate(FName Action,uint64 Revision=0);
    void InterruptForCombat();
    FOGNativeInteractionClosed OnClosed;
protected:
    virtual void NativeConstruct() override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Event) override;
    virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;
private:
    void Refresh();
    void AddButton(FName Action, const FString& Label, bool Enabled);
    TWeakObjectPtr<UOGFoundationInteractionHost> Host;
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Actions;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Status;
    FString RowsSignature;
    uint64 RowRevision=1;
    bool bClosing=false;
    float RefreshElapsed = 0;
};
