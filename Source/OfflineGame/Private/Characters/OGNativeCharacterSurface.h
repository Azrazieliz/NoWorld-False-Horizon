#pragma once

#include "Characters/OGCharacterAppearanceDefinition.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
class UMaterialInstanceDynamic;
class USkeletalMeshComponent;
class UOGSharedMotionControllerComponent;
struct FOGCharacterVisualState;

/** Per-instance render projection. Every material is made for one actual
 * component and one measured parent; no mutation of the content asset. */
struct FOGNativeCharacterSurface
{
    static bool Validate(const FOGCharacterAppearancePart& Part,FString& Error);
    static bool ValidateMaterial(const FOGCharacterAppearancePart& Part,FName Slot,
        const UMaterialInterface* Base,FString& Error);
    static bool Stage(const FOGCharacterAppearanceWardrobe& Visual,UOGSharedMotionControllerComponent& Motion,
        bool bPrivacy,TSharedPtr<FOGNativeCharacterSurface>& Out,FString& Error);
    static bool Matches(const FOGNativeCharacterSurface* State,const FOGCharacterAppearanceWardrobe& Visual,
        const UOGSharedMotionControllerComponent& Motion);
    bool Owns(const USkeletalMeshComponent& Component,int32 Slot,const FSoftObjectPath& Path) const;
    bool Observe(UOGSharedMotionControllerComponent& Motion,IOGWorldStore& Store,int64 Tick,const FOGEntityId& Copy,
        const FOGEntityId& Owner,const FOGContentId& Identity,const FOGContentId& Version,
        bool bPrivacy,bool bProvisional,FString& Error);
    int32 NumChannels() const;
    uint64 GetAppearanceRevision() const { return AppearanceRevision; }
private:
    struct FSlot
    {
        TWeakObjectPtr<USkeletalMeshComponent> Component;
        TWeakObjectPtr<UMaterialInterface> Base;
        TWeakObjectPtr<UMaterialInstanceDynamic> Instance;
        int32 Index=INDEX_NONE;
        FName Name;
    };
    struct FPart
    {
        TWeakObjectPtr<USkeletalMeshComponent> Component;
        TArray<FOGCharacterSurfaceChannel> Channels;
        TMap<FName,FSlot> Slots;
    };
    TArray<FPart> Parts;
    TArray<float> AppliedValues;
    uint64 AppearanceRevision=0;
    bool bUsesEquipment=false;
    bool bUsesOutfit=false;
    bool Apply(UOGSharedMotionControllerComponent& Motion,const FOGCharacterVisualState& State,
        bool bPrivacy,FString& Error);
};
