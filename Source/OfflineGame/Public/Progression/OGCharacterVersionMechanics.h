#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "World/OGItemKnowledgeCharacterRecords.h"

class UOGCharacterVersionTransitionDefinition;
class UOGGameCoreSubsystem;
class IOGWorldStore;
struct FOGCharacterManifestationRecord;
struct FOGEquipmentCatalog;
struct FOGWorldEvent;
class FJsonObject;

/** Snapshot for a review, not permission to move equipment. */
struct OFFLINEGAME_API FOGVersionEquipmentProjection
{
    FOGEntityId Item;
    FOGContentId FromSlot,ToSlot;
    FString DisplayName,FromSlotDisplay,ToSlotDisplay;
    bool operator==(const FOGVersionEquipmentProjection& Other) const;
private:
    friend class FOGCharacterVersionMechanics;
    FOGItemInstanceRecord Original;
    FString BindingState;
    bool bCarryBindingState=false;
};

struct OFFLINEGAME_API FOGVersionMechanicsReview
{
    FName ReasonKey=NAME_None;
    FOGEntityId Battle,PriorReceipt,Life,VitalityReceipt;
    int64 Sequence=-1,AbilityRevision=-1;
    TArray<FOGVersionEquipmentProjection> Equipment;
    bool operator==(const FOGVersionMechanicsReview& Other) const;
};

/** Read-side of the existing progression transaction. Only the progression
 * owner can apply the verified bindings during the actual Version write. */
class OFFLINEGAME_API FOGCharacterVersionMechanics
{
public:
    static bool Review(UOGGameCoreSubsystem& Core,const FOGCharacterManifestationRecord& Copy,
        const UOGCharacterVersionTransitionDefinition& Rule,int64 Tick,FOGVersionMechanicsReview& Out,FString& Error);
    static bool MatchesBoundary(const UOGGameCoreSubsystem& Core,const FOGEntityId& Copy,
        const FOGVersionMechanicsReview& Review);
    static bool VerifyEquipment(IOGWorldStore& Store,const FOGEntityId& Copy,const FOGVersionMechanicsReview& Review,
        int64 Tick,FString& Error,const FOGEntityId* ExpectedTransition=nullptr);
private:
    friend class FOGCharacterProgressionService;
    static bool ReadEquipment(IOGWorldStore& Store,const FOGCharacterManifestationRecord& Copy,
        const UOGCharacterVersionTransitionDefinition& Rule,int64 Tick,FOGEquipmentCatalog& Catalog,
        TArray<FOGVersionEquipmentProjection>& Out,FString& Error);
    static bool ApplyEquipment(IOGWorldStore& Store,const FOGCharacterManifestationRecord& Next,
        const FOGVersionMechanicsReview& Reviewed,const FOGEquipmentCatalog& Catalog,
        FOGWorldEvent& Event,FJsonObject& Payload,FString& Error);
};
