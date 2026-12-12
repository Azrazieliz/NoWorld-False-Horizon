#pragma once
#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "OGNativeDiscourseWidget.generated.h"

class UTextBlock;
class UOGNativeNarrativePresenter;
class UVerticalBox;
class UOGNativeDiscourseWidget;

UCLASS()
class OFFLINEGAME_API UOGDiscourseChoiceButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeDiscourseWidget> Panel;
    FString ChoiceId;
    int32 Action=0;
    uint64 Generation=0;
    UFUNCTION() void Invoke();
};

/** Continue/close have no command authority. Explicit choices use the native
 * session's real review and canonical command; ordinary movement remains. */
UCLASS()
class OFFLINEGAME_API UOGNativeDiscourseWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void Present(UOGNativeNarrativePresenter*,const FString& Title,const FString& Speaker,
        const FString& Text,bool bLast);
    void PresentChoices(const FOGAuthoredNarrativeLine& Line,const FString& Feedback=FString());
    void PresentChoiceReview(const FString& Label,const FOGNarrativePreview& Preview,bool bCanConfirm);
    void InvokeChoice(const FString& ChoiceId,int32 Action,uint64 Generation);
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
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> ChoiceBody;
    uint64 ChoiceGeneration=0;
    void ChoiceText(const FString& Text,bool Heading=false);
    void ChoiceButton(const FString& Label,const FString& ChoiceId,int32 Action);
    bool bPaused=false;
};
