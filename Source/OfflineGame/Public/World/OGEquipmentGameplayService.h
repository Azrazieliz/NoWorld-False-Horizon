#pragma once

#include "World/OGEquipmentBehaviorDefinition.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGFoundationCharacterRuntime.h"

struct FOGTurnBattleState;
struct FOGWorldEvent;
struct FOGWorldProjectileView;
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
    /** Capture at the actual independent launch, after preceding field reactions.
     * This retains only explicitly authored delayed-contact practice sources. */
    bool CaptureProjectileUse(const FOGTurnBattleState& AtLaunch,const FOGWorldProjectileView& Projectile,
        int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error) const;
    /** Source residency follows the immutable launch, including an item whose
     * model, wearer or current granted functions have subsequently changed. */
    bool CollectProjectileUseSources(const TSharedPtr<FJsonObject>& Capture,int64 Tick,
        TArray<FOGDefinitionReference>& Out,FString& Error) const;
    bool ReadProjectileUseSources(const FOGEntityId& Battle,const FOGWorldProjectileView& Projectile,
        int64 Tick,TArray<FOGDefinitionReference>& Out,FString& Error) const;
    bool ReadEncounterProjectileUseSources(const FOGEntityId& Battle,int64 Tick,
        TArray<FOGDefinitionReference>& Out,FString& Error) const;
    /** The receipt is appended before this call, in the same action transaction. */
    bool CommitUse(const TSharedPtr<FJsonObject>& Captured,const FOGWorldEvent& Receipt,FString& Error);
    /** Read-only causal verification of a retained delayed-practice result.
     * Historical gains do not rerun predicates against the present character. */
    bool VerifyProjectilePracticeReceipt(const FOGWorldEvent& Receipt,FString& Error) const;
private:
    bool ReadProjectileContactUse(const FOGWorldEvent& Contact,bool bResolveSources,bool& Applicable,
        FOGWorldEvent& Launch,TSharedPtr<FJsonObject>& Capture,FString& Error) const;
    static FOGEntityId ProjectilePracticeId(const FOGEntityId& Battle,const FOGEntityId& Projectile,
        const FOGEntityId& Item,const FOGContentId& Definition,FName Rule);
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};
