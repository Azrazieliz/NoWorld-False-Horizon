#pragma once
#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "OGNativeDiscourseWidget.generated.h"

class UTextBlock;
class UOGNativeNarrativePresenter;

/** Nonblocking scene text. The player retains ordinary movement/look and may
 * leave or dismiss it; these buttons have no narrative choice authority. */
UCLASS()
class OFFLINEGAME_API UOGNativeDiscourseWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void Present(UOGNativeNarrativePresenter*,const FString& Title,const FString& Speaker,
        const FString& Text,bool bLast);
protected:
    virtual void NativeOnInitialized() override;
    virtual FReply NativeOnKeyDown(const FGeometry&,const FKeyEvent&) override;
private:
    UFUNCTION() void Next();
    UFUNCTION() void Dismiss();
    UFUNCTION() void Pause();
    TWeakObjectPtr<UOGNativeNarrativePresenter> Presenter;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> TitleText;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> SpeakerText;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> LineText;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> NextText;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> PauseText;
    bool bPaused=false;
};
