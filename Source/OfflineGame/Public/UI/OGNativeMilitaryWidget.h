#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
#include "UI/OGUiViewModels.h"
#include "World/OGMilitaryExecutionDefinition.h"
#include "OGNativeMilitaryWidget.generated.h"

class UVerticalBox;
class UOGGameCoreSubsystem;
class UOGGate12RulerSessionSubsystem;
class IOGWorldStore;
class UOGNativeMilitaryWidget;

struct FOGMilitaryObjectiveChoice
{
    FOGContentId Id;
    FName Scope;
    bool bDeclare=false;
    bool operator==(const FOGMilitaryObjectiveChoice& Other) const
    { return Id==Other.Id && Scope==Other.Scope && bDeclare==Other.bDeclare; }
};

UCLASS()
class OFFLINEGAME_API UOGNativeMilitaryButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeMilitaryWidget> Panel;
    FString Action;
    UFUNCTION() void Invoke();
};
UCLASS()
class OFFLINEGAME_API UOGNativeMilitarySelector : public UComboBoxString
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeMilitaryWidget> Panel;
    FName Field;
    UFUNCTION() void Changed(FString Value,ESelectInfo::Type Type);
};

/** Intent-based military command composition over actual known participants.
 * The canonical service owns authority, phase costs, decisions and outcomes. */
UCLASS()
class OFFLINEGAME_API UOGNativeMilitaryWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void BindContext(const FOGEntityId& Ruler,const FOGTerritorySummaryViewModel& Holding);
    void ClearContext();
    /** Back cancels only the visible draft review, never a submitted order. */
    bool TryDismissReview();
    void Select(FName Field,const FString& Value);
    void Invoke(const FString& Action);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    TWeakObjectPtr<UOGGameCoreSubsystem> ObservedCore;
    FOGEntityId Owner,HoldingId,RootLocation,WarId,FrontId,RequestId;
    FOGContentId DefinitionId;
    FOGMilitaryObjectiveChoice SelectedObjective;
    TArray<FOGEntityId> Armies,Opponents;
    TMap<FString,FOGEntityId> Wars,Fronts,OwnedForces,ReportedForces;
    TMap<FString,FOGContentId> Definitions;
    TMap<FString,FOGMilitaryObjectiveChoice> Objectives;
    TMap<FOGEntityId,FOGEntityId> FrontLocations;
    FOGMilitaryOperationReview Reviewed;
    FOGMilitaryOperationRequest ReviewedRequest;
    FOGMilitaryWaitReview Waiting;
    TMap<FString,FOGEntityId> VisibleDelays;
    FOGEntityId HistoryWar;
    FOGIssuedOrderCursor HistoryFrom;
    TMap<FString,FOGIssuedOrderCursor> HistoryActions;
    FString Feedback;
    bool bBusy=false;
    void ClearReview();
    void ShowCommandHistory(IOGWorldStore& Store,int64 At);
    void ShowWaitingOrder(IOGWorldStore& Store);
    void AskAgain(UOGGameCoreSubsystem& Core,UOGGate12RulerSessionSubsystem& Session,IOGWorldStore& Store);
    bool Resolve(UOGGameCoreSubsystem*& Core,UOGGate12RulerSessionSubsystem*& Session,IOGWorldStore*& Store,FString& Error) const;
    bool ReadChoices(UOGGate12RulerSessionSubsystem& Session,IOGWorldStore& Store,int64 Tick,FString& Error);
    bool ReadRequest(FOGMilitaryOperationRequest& Out) const;
    void Rebuild();
    void Text(const FString& Value,bool Heading=false);
    void Button(const FString& Caption,const FString& Action,bool Enabled=true);
    void Selector(FName Field,const FString& Caption,const TArray<FString>& Options,const FString& Selected);
};
