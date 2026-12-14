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
class UCanvasPanel;
class USizeBox;
struct FOGNativeBattleCommandSet;
struct FOGNativeBattlePanel;
struct FOGWorldPartyChoiceReview;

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
    FOGContentId PresentedSkill, PresentedRulerCommand, PresentedVersion;
    int64 PresentedKitRevision=-1;
    TSharedPtr<const FOGWorldPartyChoiceReview> PresentedParty;
    TSharedPtr<const FOGPlayerBattleChoiceReview> PresentedAction;
    FName PresentedBranch, PresentedMode;
    TArray<FOGEntityId> PresentedSelection;
    uint8 PresentedExecutionMode = 0, PresentedStatus = 0;
    int64 PresentedTurnSequence = -1;
    uint64 PresentedObservationRevision=0;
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
    bool TryDismissInspection();
    bool CoversCombatPoint(const FVector2D& NormalizedPoint) const;
protected:
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
private:
    void Refresh();
    enum class EBattleSurface : uint8 { Turn, World, Formation, Tactics, Result, Recovery };
    void ApplyCombatLayout(EBattleSurface Surface);
    FString OwnedCombatantName(const FOGCombatUnitState& Unit,const UOGGate12RulerSessionSubsystem& Session) const;
    FString OwnedEffects(const FOGTurnBattle& Battle,const FOGCombatUnitState& Unit) const;
    FString CombatFailure(const FString& Diagnostic) const;
    bool CloseAbilityDetails(bool bRestoreScroll=true);
    void ShowWorldParty(const FOGTurnBattle& Battle,const UOGGate12RulerSessionSubsystem& Session,
        AOGWorldPrototypeCharacter& Body);
    void InvokeWorldParty(const UOGNativeBattleButton& Button);
    bool bSubmittingParty=false;
    void AddAbilityReadout(const FString& Title,const FString& Facts,const FString& State,float Width);
    FOGEntityId DetailsBattle,DetailsUnit;
    FOGContentId DetailsVersion;
    bool bDetailsWorld=false;
    float PreDetailsOffset=0.f;
    void AddTargetCard(const FOGEntityId& UnitId,const FString& Name,const FString& Context,const FString& Vitality,
        int32 Index,FName Action,bool Enabled,bool Selected,TOptional<float> KnownHealth,
        const FString& StatusLabel=FString());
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
    void ShowTurnTactics(const FOGTurnBattle& Battle,const FOGCombatUnitState& Source,
        const UOGGameCoreSubsystem& Core,const UOGGate12RulerSessionSubsystem& Session,float Width);
    void EditTurnTactics(FName Command, int32 RuleIndex);
    void ResetTacticsEditor();
    void NavigateTacticsBack();
    bool HasCurrentTacticalView(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle) const;
    bool bEditingTactics = false;
    bool bShowingRulerCommands = false;
    FOGEntityId RulerCommandFocus;
    FOGEntityId RulerCommandBattle;
    enum class ETacticsPage : uint8
    {
        Library, Policy, Member, Command, Rule, Outcome, OtherMember, OutcomeSkill,
        Group, DeleteRule, DeletePolicy, TeamOrder, SetupMember, SetupAction
    };
    struct FTacticMember
    {
        FOGEntityId Id;
        FString Label;
        FOGContentId Version;
        TArray<FOGNativeBattleCommand> Commands;
    };
    ETacticsPage TacticsPage=ETacticsPage::Library;
    TArray<FTacticMember> TacticsMembers;
    FOGEntityId TacticsBattle,TacticsActor,TacticsAlly;
    int32 TacticsTeamIndex=INDEX_NONE;
    int64 TacticsKitRevision=-1;
    FOGPlayerTurnRule TacticsDraft;
    FOGPlayerTurnGroupCondition TacticsGroup;
    int32 EditedGroupIndex=INDEX_NONE;
    EOGNativeConsequenceKind TacticsOutcome=EOGNativeConsequenceKind::HpLost;
    bool bOutcomeOnActor=false;
    int32 EditedRuleIndex = INDEX_NONE;
    FGuid SelectedTurnPolicy;
    FOGPlayerTurnTactics DisplayedTactics;
    TArray<FOGEntityId> DisplayedTeam;
    UFUNCTION() void CommitTurnPolicyName(const FText& Name, ETextCommit::Type CommitMethod);
    bool SaveTurnTactics(const FOGPlayerTurnTactics& Replacement);
    void Activate(FName Command,int32 TargetIndex);
    void StampButton(UOGNativeBattleButton& Button);
    TArray<FOGEntityId> ReadSelection() const;
    TArray<TWeakObjectPtr<UOGNativeBattleButton>> LiveButtons;
    TSharedPtr<FOGNativeBattlePanel> LiveRail;
    FOGEntityId RenderedSource;
    FOGContentId RenderedVersion;
    UOGNativeBattleButton* AddButton(class UPanelWidget* Parent,const FString& Label,const FString& Hint,
        FName Command,int32 TargetIndex,bool Enabled,bool Selected,float Width,
        const FOGNativeBattleCommand* Ability=nullptr);
    TWeakObjectPtr<AOGWorldPrototypeCharacter> Character;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Heading;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Resources;
    UPROPERTY(Transient) TObjectPtr<UProgressBar> HealthBar;
    UPROPERTY(Transient) TObjectPtr<UProgressBar> UltimateBar;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Feedback;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> Targets;
    UPROPERTY(Transient) TObjectPtr<UWidget> TimelineFrame;
    UPROPERTY(Transient) TObjectPtr<UWidget> TargetFrame;
    UPROPERTY(Transient) TObjectPtr<UWidget> PartyFrame;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> PartyList;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> PartyPanelSlot;
    float PartyContentWidth=0.f,PartyMaximumBottom=1.f;
    UPROPERTY(Transient) TObjectPtr<UWidget> HeaderFrame;
    UPROPERTY(Transient) TObjectPtr<UWidget> ActionFrame;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanel> BattleCanvas;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> TargetPanelSlot;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> TimelinePanelSlot;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> DetailScroll;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> FeedbackScroll;
    UPROPERTY(Transient) TObjectPtr<USizeBox> FeedbackBounds;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> Timeline;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> ActionScroll;
    UPROPERTY(Transient) TObjectPtr<UWrapBox> Commands;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> ActionPanelSlot;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> HeaderPanelSlot;
    EBattleSurface AppliedSurface=EBattleSurface::Turn;
    FIntPoint AppliedExtent=FIntPoint::ZeroValue;
    float CommandContentWidth=0,TargetContentWidth=0;
    bool bAppliedMirror=false;
    FOGEntityId DismissedResultReceipt,PresentedResultBattle,PresentedResultReceipt;
    FString Signature;
    FString LastActionMessage;
    float RefreshElapsed=0;
    float ViewWidth=720;
    float ViewHeight=500;
};
