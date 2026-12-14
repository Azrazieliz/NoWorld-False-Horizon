#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "OGNativeWorldRecoveryWidget.generated.h"

class UOGNativeWorldRecoveryWidget;
class UScrollBox;
class UVerticalBox;

enum class EOGRecoveryIntent : uint8
{
    Back, Refresh, Newer, Older, Create, ExportWorld, ChooseFolder, ChooseImport,
    ReviewImport, ReviewCopy, ExportCopy, Cancel, Confirm
};

struct FOGRecoveryMenuReply
{
    FString Feedback;
    FString PickedPath; // private bridge destination, never a player-facing string
    bool bMayCapture=false;
    bool bReview=false;
};

DECLARE_DELEGATE_RetVal_ThreeParams(FOGRecoveryMenuReply,FOGRecoveryMenuCommand,
    EOGRecoveryIntent,const FOGBackupCatalogEntry*,bool);

UCLASS()
class OFFLINEGAME_API UOGRecoveryActionButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeWorldRecoveryWidget> Panel;
    uint64 Generation=0;
    EOGRecoveryIntent Intent=EOGRecoveryIntent::Back;
    int32 Row=INDEX_NONE;
    UFUNCTION() void Invoke();
};

/** One view of the existing World backup manager, available even without a
 * bound Ruler. Keeps no store, no import authority and no provider URIs. */
UCLASS()
class OFFLINEGAME_API UOGNativeWorldRecoveryWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    FOGRecoveryMenuCommand Command;
    void Open(bool bRecords,bool bImport);
    void InvalidateReview();
    void HandleBack();
    void Invoke(EOGRecoveryIntent Intent,int32 Row,uint64 Serial);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeDestruct() override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> Scroll;
    UPROPERTY(Transient) TObjectPtr<UOGRecoveryActionButton> DefaultAction;
    TArray<FOGBackupCatalogEntry> Rows;
    TOptional<FOGBackupCatalogEntry> Reviewed;
    FOGRecoveryMenuReply State;
    FName Transfer=NAME_None,Automatic=NAME_None,PickOutcome=NAME_None;
    bool bAwaitingExport=false;
    int32 Page=0;
    int32 LastPage=0;
    int32 Total=0;
    uint64 Generation=0;
    float UntilPickerPoll=0;
    bool bFromRecords=false,bImportFirst=false,bPickReady=false,bCatalogReadable=false;
    bool bBusy=false,bInvalidated=false;
    void LoadPage();
    bool ReadTransfer();
    void Rebuild(bool bResetScroll);
    void Text(UVerticalBox& InBody,const FString& Value,bool bTitle=false,bool bCaption=false);
    void Button(UVerticalBox& InBody,const FString& Caption,EOGRecoveryIntent Intent,
        int32 Row=INDEX_NONE,bool bPrimary=false);
    void Describe(UVerticalBox& InBody,const FOGBackupCatalogEntry& Entry);
};
