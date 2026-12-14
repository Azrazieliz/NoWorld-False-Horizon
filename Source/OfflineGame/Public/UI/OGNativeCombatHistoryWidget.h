#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Combat/OGCombatHistory.h"
#include "Combat/OGCanonicalRematch.h"
#include "OGNativeCombatHistoryWidget.generated.h"

class UVerticalBox;
class UScrollBox;
class UOGGameCoreSubsystem;
class IOGWorldStore;
class UOGNativeCombatHistoryWidget;

UCLASS()
class OFFLINEGAME_API UOGCombatHistoryActionButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeCombatHistoryWidget> Panel;
    FString Action;
    uint64 Generation=0;
    UFUNCTION() void Invoke();
};

/** Player-operated native historical combat. Every displayed result comes
 * from the shared detached battle; canonical rematches enter the real World. */
UCLASS()
class OFFLINEGAME_API UOGNativeCombatHistoryWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void Open(const FOGEntityId& FocusBattle=FOGEntityId());
    void Close();
    void NavigateBack();
    void Invoke(const FString& Action,uint64 Generation);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> PageScroll;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    const IOGWorldStore* BoundStore=nullptr;
    uint64 DatabaseEpoch=0,ViewGeneration=0;
    FOGEntityId Owner,SelectedHistory,SelectedSource,FocusedHistory;
    FOGEntityId ReviewedRemoval;
    FDelegateHandle BackgroundHandle;
    uint8 BoundDestination=0;
    FOGContentId SelectedSkill;
    TArray<FOGEntityId> SelectedTargets;
    FOGHistoricalActionReview ReviewedAction;
    FOGEntityId DisplayedExercise;
    int64 DisplayedSequence=INDEX_NONE;
    TArray<FOGCombatHistoryView> Histories;
    TArray<FOGHistoricalExerciseView> SavedExercises;
    FOGWorldEventCursor HistoryBefore,HistoryNext;
    FOGHistoricalExerciseCursor SavedBefore,SavedNext;
    TArray<FOGWorldEventCursor> HistoryBack;
    TArray<FOGHistoricalExerciseCursor> SavedBack;
    bool bViewingSaves=false;
    FOGCombatRecordPage Record;
    FOGCombatRecordCursor RecordBefore;
    TArray<FOGCombatRecordCursor> RecordBack;
    FOGCanonicalRematchPreview RematchReview;
    TMap<FString,FOGEntityId> EntityActions;
    TMap<FString,FOGContentId> SkillActions;
    FString Feedback;
    bool bBusy=false,bRefresh=false,bCommittedRematch=false,bResetScroll=false;
    bool Resolve(FString& Error) const;
    void Release();
    void Background();
    void ReadHistory();
    void ReadLatest();
    void BuildSavedExercises();
    void PreviousPage();
    void BuildRecord();
    bool ReadRecord(const FOGEntityId& Battle,const FOGCombatRecordCursor& Before);
    void PreviousRecord();
    void CloseRecord();
    void Rebuild();
    void BuildExercise(const FOGHistoricalCombatReplay& Replay);
    void Text(const FString& Value,bool Heading=false);
    void Button(const FString& Caption,const FString& Action,bool Enabled=true);
    FString UnitName(const FOGCombatUnitState& Unit,const FOGHistoricalCombatReplay& Replay) const;
};
