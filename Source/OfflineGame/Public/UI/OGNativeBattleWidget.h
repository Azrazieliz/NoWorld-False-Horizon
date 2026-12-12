#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "OGNativeBattleWidget.generated.h"

class AOGWorldPrototypeCharacter;
class UOGNativeBattleWidget;
class UBorder;
class UTextBlock;
class FOGTurnBattle;
class UOGGate12RulerSessionSubsystem;
class UOGGameCoreSubsystem;
struct FOGTurnBattleState;
class UProgressBar;
class UScrollBox;
class UWrapBox;
class UVerticalBox;
class UCanvasPanelSlot;
struct FOGNativeBattleCommandSet;

UCLASS()
class OFFLINEGAME_API UOGNativeBattleButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeBattleWidget> Screen;
    FName Command;
    int32 TargetIndex = INDEX_NONE;
    FString PresentedSignature;
    FOGEntityId PresentedBattle, PresentedSource, PresentedTarget;
    FOGContentId PresentedSkill, PresentedRulerCommand;
    FName PresentedBranch, PresentedMode;
    TArray<FOGEntityId> PresentedSelection;
    uint8 PresentedExecutionMode = 0, PresentedStatus = 0;
    int64 PresentedTurnSequence = -1;
    UFUNCTION() void Invoke();
};

/** Touch-first native commands over the actual rendered World and canonical battle. */
UCLASS()
class OFFLINEGAME_API UOGNativeBattleWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void BindCharacter(AOGWorldPrototypeCharacter* InCharacter);
    void RefreshBattle() { Signature.Reset(); Refresh(); }
    bool IsForCharacter(const AOGWorldPrototypeCharacter* InCharacter) const;
    void ActivatePresented(const UOGNativeBattleButton& Button);
    void CloseTurnInspection();
protected:
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
private:
    void Refresh();
    void ApplyCombatLayout(bool WorldCombat);
    FString OwnedCombatantName(const FOGCombatUnitState& Unit,const UOGGate12RulerSessionSubsystem& Session) const;
    FString OwnedEffects(const FOGTurnBattle& Battle,const FOGCombatUnitState& Unit) const;
    FString CombatFailure(const FString& Diagnostic) const;
    void AddTargetCard(const FString& Name,const FString& Context,const FString& Vitality,
        int32 Index,FName Action,bool Enabled,bool Selected,TOptional<float> KnownHealth);
    void ActivateFormationInspection(FName Command, int32 UnitIndex);
    void RenderFormationInspection(const FOGTurnBattle& Battle, const UOGGate12RulerSessionSubsystem& Session,
        const UOGGameCoreSubsystem& Core);
    FString ReadImmediateSuccessor(const FOGTurnBattleState& State, const FOGCombatUnitState& Unit,
        const UOGGate12RulerSessionSubsystem& Session) const;
    FOGEntityId InspectedBattle, InspectedUnit;
    int32 InspectedTeam = INDEX_NONE;
    bool bInspectDeepReserves = false;
    void RefreshTurnTimeline(const FOGTurnBattle& Battle, const UOGGate12RulerSessionSubsystem& Session,
        const FOGCombatUnitState& Source, int32 Rate);
    void ShowTurnTactics(const FOGNativeBattleCommandSet& Set, float Width);
    void EditTurnTactics(FName Command, int32 RuleIndex);
    bool bEditingTactics = false;
    bool bShowingRulerCommands = false;
    FOGEntityId RulerCommandFocus;
    FOGEntityId RulerCommandBattle;
    int32 TacticHpPercent = 100;
    EOGPlayerTurnFocus TacticFocus = EOGPlayerTurnFocus::Any;
    int32 TacticFocusHpPercent = 100;
    int32 EditedRuleIndex = INDEX_NONE;
    FGuid SelectedTurnPolicy;
    FOGPlayerTurnTactics DisplayedTactics;
    TArray<FOGEntityId> DisplayedTeam;
    TArray<FOGNativeBattleCommand> DisplayedCommands;
    UFUNCTION() void CommitTurnPolicyName(const FText& Name, ETextCommit::Type CommitMethod);
    void SaveTurnTactics(const FOGPlayerTurnTactics& Replacement);
    FOGContentId DisplayedTacticsForm;
    void Activate(FName Command,int32 TargetIndex);
    void StampButton(UOGNativeBattleButton& Button);
    TArray<FOGEntityId> ReadSelection() const;
    TArray<TWeakObjectPtr<UOGNativeBattleButton>> LiveButtons;
    FOGEntityId RenderedSource;
    UOGNativeBattleButton* AddButton(class UPanelWidget* Parent,const FString& Label,const FString& Hint,
        FName Command,int32 TargetIndex,bool Enabled,bool Selected,float Width);
    TWeakObjectPtr<AOGWorldPrototypeCharacter> Character;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Heading;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Resources;
    UPROPERTY(Transient) TObjectPtr<UProgressBar> HealthBar;
    UPROPERTY(Transient) TObjectPtr<UProgressBar> UltimateBar;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Feedback;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> Targets;
    UPROPERTY(Transient) TObjectPtr<UBorder> TimelineFrame;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> Timeline;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> ActionScroll;
    UPROPERTY(Transient) TObjectPtr<UWrapBox> Commands;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> ActionPanelSlot;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> HeaderPanelSlot;
    bool bWorldCombatLayout=false;
    bool bAppliedWorldLayout=false;
    FOGEntityId DismissedResultReceipt;
    FString Signature;
    FString LastActionMessage;
    float RefreshElapsed=0;
    float ViewWidth=0;
    float ViewHeight=0;
    bool bActionAnchorsApplied=false;
    bool bActionPortraitLayout=false;
};
