#pragma once
#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "OGNativeVoiceLanguageWidget.generated.h"

class UVerticalBox;
class UOGNativeVoiceLanguageWidget;
UCLASS()
class OFFLINEGAME_API UOGVoiceLanguageButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGNativeVoiceLanguageWidget> Panel;
    int32 Index=INDEX_NONE;
    uint64 Generation=0;
    UFUNCTION() void Invoke();
};

/** Local recorded-language preference; no narrative text or canonical knowledge edits. */
UCLASS()
class OFFLINEGAME_API UOGNativeVoiceLanguageWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void Open();
    void Invoke(int32 Index,uint64 Generation);
protected:
    virtual void NativeOnInitialized() override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
private:
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Body;
    TArray<FName> Languages;
    FName Selected=FName(TEXT("ja"));
    FString Feedback;
    uint64 Generation=0;
    void Rebuild();
    void Text(const FString& Value,bool Heading=false);
    void Button(const FString& Caption,int32 Index);
};
