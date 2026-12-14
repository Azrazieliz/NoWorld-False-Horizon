#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "UI/OGNativeDomainConceptPresentation.h"
#include "OGNativeDomainConceptWidget.generated.h"

class UVerticalBox;
class UOGGameCoreSubsystem;
class UOGGate12RulerSessionSubsystem;
class UOGNativeDomainConceptWidget;
class IOGWorldStore;

UCLASS()
class OFFLINEGAME_API UOGNativeDomainConceptActionButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeDomainConceptWidget> Panel;
    FString Action;
    uint64 Generation=0;
    UFUNCTION() void Invoke();
};
UCLASS()
class OFFLINEGAME_API UOGNativeDomainConceptSelector : public UComboBoxString
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeDomainConceptWidget> Panel;
    int32 Group=INDEX_NONE;
    uint64 Generation=0;
    UFUNCTION() void Changed(FString Selected,ESelectInfo::Type Selection);
};

/** Local explicit ordered inputs. Every review and confirmed mutation uses the
 * actual shared Domain constructor; this widget owns no gameplay result. */
UCLASS()
class OFFLINEGAME_API UOGNativeDomainConceptWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void BindContext(const FOGEntityId& Ruler,const FOGEntityId& Territory,
        const FOGEntityId& Core,const FOGEntityId& Target,const FOGContentId& Operation);
    void SetAppliedCallback(FSimpleDelegate Callback) { OnApplied=MoveTemp(Callback); }
    void ClearContext();
    /** Back cancels only the visible draft review, never a submitted order. */
    bool TryDismissReview();
    /** Invalidate an open review while preserving unresolved submitted intents. */
    void CancelReview();
    void Invoke(const FString& Action,uint64 Generation);
    void Select(int32 Group,const FString& Option,uint64 Generation);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    TWeakObjectPtr<UOGGameCoreSubsystem> ObservedCore;
    FOGEntityId Owner,HoldingId,CoreId,TargetId,RequestId;
    FOGContentId OperationId;
    TMap<FName,TArray<FOGContentId>> Inputs;
    TMap<FName,FOGContentId> NextInputs;
    TMap<int32,TMap<FString,FOGContentId>> Options;
    TSharedPtr<FOGNativeDomainConceptSource> Source;
    FOGDomainConstructionReview Reviewed;
    struct FPendingSubmission
    {
        FOGDomainConceptConstructionRequest Request;
        FOGWorldStrategicCommand Command;
    };
    TMap<FString,FPendingSubmission> PendingSubmissions;
    const IOGWorldStore* BoundStore=nullptr;
    uint64 BoundDatabaseEpoch=0;
    FSimpleDelegate OnApplied;
    bool bBusy=false,bRefresh=false;
    uint64 ContextSerial=0,ViewSerial=0;
    int64 LibraryRevision=-1;
    FString Feedback,FocusAction;
    void ClearReview();
    void ResetSelection();
    FString SelectionKey() const;
    bool Resolve(UOGGameCoreSubsystem*& Core,UOGGate12RulerSessionSubsystem*& Session,
        IOGWorldStore*& Store,FString& Error) const;
    FOGDomainConceptConstructionRequest Request() const;
    void Rebuild(bool ReadSource=true);
    void BuildReview(IOGWorldStore& Store,int64 Tick);
    void Submit();
    void Text(UVerticalBox* Parent,const FString& Value,int32 Size=18,
        const FLinearColor& Color=FLinearColor(.88f,.86f,.91f,1));
    void Button(UVerticalBox* Parent,const FString& Caption,const FString& Action,bool Enabled=true);
};
