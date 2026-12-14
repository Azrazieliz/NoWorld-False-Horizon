#pragma once
#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Persistence/OGWorldHistoryService.h"
#include "UI/OGNativeRecordsPresentation.h"
#include "OGNativeWorldHistoryWidget.generated.h"

class UVerticalBox;
class UOGNativeWorldHistoryWidget;
UCLASS()
class OFFLINEGAME_API UOGWorldHistoryActionButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeWorldHistoryWidget> Panel;
    FString Action;
    uint64 Generation=0;
    UFUNCTION() void Invoke();
};

/** Frozen canonical Chronicle reader. No clock, gameplay callbacks, import,
 * rewards, restoration or original-World writes are attached to this reader. */
UCLASS()
class OFFLINEGAME_API UOGNativeWorldHistoryWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void Open();
    void HandleBack();
    void Invoke(const FString& Action,uint64 Generation);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeDestruct() override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    TUniquePtr<IOGWorldStore> Reader;
    TArray<FOGTerminatedWorldHistory> Histories;
    FOGTerminatedWorldHistory Current;
    TArray<FOGNativeRecordRow> Rows;
    TArray<FOGWorldEventCursor> Back;
    FOGWorldEventCursor Before,Next;
    FString Feedback;
    uint64 Generation=0;
    void ReadPage();
    void Rebuild();
    void Text(const FString& Value,bool Heading=false);
    void Button(const FString& Caption,const FString& Action);
};
