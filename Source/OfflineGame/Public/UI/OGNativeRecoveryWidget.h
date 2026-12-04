#pragma once

#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "OGNativeRecoveryWidget.generated.h"

class AOGWorldPresentationHud;
class UOGNativeRecoveryWidget;
class UTextBlock;
class UVerticalBox;

UCLASS()
class OFFLINEGAME_API UOGNativeRecoveryButton final : public UButton
{
    GENERATED_BODY()

public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeRecoveryWidget> Screen;
    FName Command;
    UFUNCTION() void Invoke();
};

/** Spatial access to the existing WorldStore snapshot, import and restore commands. */
UCLASS()
class OFFLINEGAME_API UOGNativeRecoveryWidget final : public UUserWidget
{
    GENERATED_BODY()

public:
    void BindHud(AOGWorldPresentationHud* Hud);
    void Activate(FName Command);

protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;

private:
    UOGNativeRecoveryButton* AddAction(UVerticalBox& Panel, const FString& Text, FName Command,
        UTextBlock** OutLabel = nullptr);
    void Refresh(bool bCatalogChanged);
    void RebuildCatalog();

    TWeakObjectPtr<AOGWorldPresentationHud> BoundHud;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Status;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Transfer;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> RestoreLabel;
    UPROPERTY(Transient) TObjectPtr<UOGNativeRecoveryButton> RestoreImport;
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Backups;
    FDateTime CatalogTime;
    FString LastRestoreId;
    float RefreshElapsed = 0.f;
};
