#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Events/OGWorldEvent.h"
#include "UI/OGUiViewModels.h"
#include "World/OGLogisticsManagement.h"
#include "World/OGStrategyExpansionRecords.h"
#include "OGNativeLogisticsWidget.generated.h"

class UVerticalBox;
class UOGGameCoreSubsystem;
class UOGGate12RulerSessionSubsystem;
class UOGNativeLogisticsWidget;
class IOGWorldStore;

UCLASS()
class OFFLINEGAME_API UOGNativeLogisticsActionButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeLogisticsWidget> Panel;
    FString Action;
    UFUNCTION() void Invoke();
};
UCLASS()
class OFFLINEGAME_API UOGNativeLogisticsSelector : public UComboBoxString
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeLogisticsWidget> Panel;
    FName Field;
    UFUNCTION() void Changed(FString Selected,ESelectInfo::Type Selection);
};
UCLASS()
class OFFLINEGAME_API UOGNativeLogisticsQuantityBox : public UEditableTextBox
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeLogisticsWidget> Panel;
    FOGContentId Resource;
    FOGEntityId ItemId;
    UFUNCTION() void Changed(const FText& Text);
};

/** Reusable native shipment composer. Local inputs never own stock,
 * custody, capacity reservations, time or command eligibility. */
UCLASS()
class OFFLINEGAME_API UOGNativeLogisticsWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void BindContext(const FOGEntityId& Ruler,const FOGTerritorySummaryViewModel& Holding);
    void ClearContext();
    /** Back cancels only the visible draft review, never a submitted order. */
    bool TryDismissReview();
    void Select(FName Field,const FString& Option);
    void SetUnits(const FOGEntityId& Item,const FText& Amount);
    void SetCargo(const FOGContentId& Resource,const FText& Amount);
    void Invoke(const FString& Action);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> ReviewBody;
    TWeakObjectPtr<UOGGameCoreSubsystem> ObservedCore;
    FOGEntityId Owner,HoldingId,RootLocation,Provider,SourceOwner,DestinationOwner,NextRoute,RequestId;
    TMap<FString,FOGEntityId> Providers,Sources,Destinations,NextRoutes;
    TMap<FOGEntityId,FString> Names,Locations;
    TMap<FOGEntityId,FOGLogisticsRouteRecord> Routes;
    TArray<FOGEntityId> Path;
    TMap<FOGContentId,FString> CargoText;
    TSet<FOGContentId> CargoChoices;
    TMap<FOGEntityId,FString> ItemText,ItemChoices;
    TMap<FOGEntityId,FOGArmyRecord> OwnedArmies;
    TMap<FString,FOGEntityId> Deployments,Recipients;
    FOGEntityId MovingArmy,ReinforceArmy;
    void BuildPhysicalCargo(IOGWorldStore& Store,const FOGTransportPlan& Plan,int64 Tick);
    void ResetLoad();
    FOGEntityId NewDestination,RouteRequest;
    TMap<FString,FOGEntityId> Endpoints;
    TMap<FString,FOGLogisticsRouteReview> RouteOptions;
    bool bCreateRoute=false;
    void BuildRouteChoices(UOGGameCoreSubsystem& Core,IOGWorldStore& Store);
    FOGLogisticsDepartureReview Reviewed;
    FOGShipmentRequest ReviewedRequest;
    FOGWorldEventCursor HistoryBefore,HistoryNext;
    FOGLogisticsShipmentView RerouteShipment;
    FOGLogisticsResumeReview ResumeReview;
    TArray<FOGEntityId> ReroutePath;
    FOGEntityId RerouteRequest;
    void ClearReroute();
    bool ReadOnwardPath(IOGWorldStore& Store,const FOGEntityId& ShipmentId,int64 Tick,
        FOGLogisticsShipmentView& Out,TArray<FOGEntityId>& OutPath,FString& Error) const;
    void BuildRerouteReview(IOGWorldStore& Store,int64 Tick);
    TArray<FOGWorldEventCursor> HistoryBack;
    FString Feedback,FocusAction;
    bool bBusy=false;
    void ClearReview();
    bool Resolve(UOGGameCoreSubsystem*& Core,UOGGate12RulerSessionSubsystem*& Session,IOGWorldStore*& Store,FString& Error) const;
    bool ReadChoices(UOGGate12RulerSessionSubsystem& Session,IOGWorldStore& Store,int64 Tick,FString& Error);
    bool ReadRequest(FOGShipmentRequest& Out,FString& Error) const;
    void Rebuild();
    void RebuildReview();
    void BuildShipmentHistory(IOGWorldStore& Store,int64 Tick);
    void Text(UVerticalBox* Parent,const FString& Value,int32 Size=18,const FLinearColor& Color=FLinearColor(.88f,.86f,.91f,1));
    void Button(UVerticalBox* Parent,const FString& Caption,const FString& Action,bool Enabled=true);
    void Selector(const FString& Caption,FName Field,const TMap<FString,FOGEntityId>& Options,const FOGEntityId& Selected);
};
