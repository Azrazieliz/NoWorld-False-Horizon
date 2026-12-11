#pragma once

#include "World/OGEquipmentBehaviorDefinition.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGFoundationCharacterRuntime.h"

struct FOGTurnBattleState;
struct FOGWorldEvent;
class FJsonObject;

struct OFFLINEGAME_API FOGEquipmentFunctionGrant
{
    FOGEntityId ItemId;
    FOGContentId BehaviorId;
    FOGEquipmentFunction Function;
    FOGEntityId DevelopmentReceiptId;
    TArray<FOGDefinitionReference> DevelopmentSources;
};

/** Projects the existing physical inventory and records actual use in the same
 * canonical combat transaction. There is no equipment simulation or wallet. */
class OFFLINEGAME_API FOGEquipmentGameplayService
{
public:
    explicit FOGEquipmentGameplayService(IOGWorldStore& InStore,FOGOptionalPackageHost* InHost=nullptr)
        :Store(InStore),Host(InHost) {}
    bool ResolveFunctions(const FOGFoundationCharacterPhysicalProjection& Character,int64 Tick,
        TArray<FOGEquipmentFunctionGrant>& Out,FString& Error) const;
    bool CanAttach(const FOGEntityId& Wearer,const FOGItemInstanceRecord& Item,const FOGContentId& Slot,
        TOptional<int64> Tick,bool& Allowed,FString& Error) const;
    /** Capture before action resolution: destruction or transfers during a hit
     * must not replace the identity of the item that actually participated. */
    bool CaptureUse(const FOGTurnBattleState& Before,int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error) const;
    /** The receipt is appended before this call, in the same action transaction. */
    bool CommitUse(const TSharedPtr<FJsonObject>& Captured,const FOGWorldEvent& Receipt,FString& Error);
private:
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};
