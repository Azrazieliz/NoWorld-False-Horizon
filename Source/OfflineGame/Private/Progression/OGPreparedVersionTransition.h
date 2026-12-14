#pragma once

#include "Combat/OGTurnBattle.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Events/OGWorldEvent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGCharacterVersionMechanics.h"

struct FOGStoredCombatVitality;

/** Transaction-local continuation of the owned encounter; not a second
 * encounter, action dispatcher, or progression writer. Only the existing
 * progression owner can construct and publish the prepared candidate. */
class FOGPreparedVersionTransition
{
public:
    static bool Review(UOGGameCoreSubsystem& Core,const FOGCharacterManifestationRecord& Copy,
        const UOGCharacterVersionTransitionDefinition& Rule,const FOGStoredCombatVitality& Prior,
        const FOGEquipmentCatalog& Catalog,int64 Tick,FOGVersionMechanicsReview& Out,FString& Error);
    static bool Matches(const UOGGameCoreSubsystem& Core,const FOGEntityId& Copy,
        const FOGVersionMechanicsReview& Review);
    // Called while traversing the existing authoritative receipt chain in
    // reverse order. A retained Version edge must occur exactly once, in
    // order, and include the actual independently stored character event.
    static void GatherHistory(const FOGTurnBattle& Battle,TMap<FOGEntityId,int32>& Remaining);
    /** A party view may follow, never authorize, a committed Version edge.
     * Historical or detached snapshots cannot become live presentation proof. */
    static bool VerifyPartySuccession(const UOGGameCoreSubsystem& Core,const FOGCombatUnitState& Before,
        const FOGEntityId& PriorBattle,const FOGEntityId& PriorReceipt,const FOGEntityId& CurrentReceipt,FString& Error);
    static bool VerifyHistoricalEdge(IOGWorldStore& Store,const FOGTurnBattle& Battle,
        const FOGWorldEvent& Receipt,const FJsonObject& Payload,TMap<FOGEntityId,int32>& Remaining,FString& Error);
    ~FOGPreparedVersionTransition();
private:
    friend class FOGCharacterProgressionService;
    friend class UOGGameCoreSubsystem;
    explicit FOGPreparedVersionTransition(UOGGameCoreSubsystem& InCore);
    FOGPreparedVersionTransition(const FOGPreparedVersionTransition&)=delete;
    FOGPreparedVersionTransition& operator=(const FOGPreparedVersionTransition&)=delete;
    bool Capture(const FOGCharacterManifestationRecord& Copy,const UOGCharacterVersionTransitionDefinition& Rule,
        const FOGVersionMechanicsReview& Reviewed,const FOGEquipmentCatalog& Catalog,int64 Tick,FString& Error);
    bool Stage(const FOGCharacterManifestationRecord& Next,const UOGCharacterVersionTransitionDefinition& Rule,
        const FOGEquipmentCatalog& Catalog,FOGWorldEvent& Event,const TSharedRef<FJsonObject>& Payload,FString& Error);
    void Publish(TFunction<void()>& PublishPresentation);
    bool Intact(FString& Error) const;
    bool CaptureBody(FString& Error);
    bool PreparePlacement(FJsonObject& Payload,FString& Error);
    bool AppendPlacement(const FOGTurnBattle& Accepted,const FOGWorldEvent& Actual,
        FOGWorldEncounterPresentationCheckpoint& Out,FString& Error) const;
    static bool VerifyPreparation(const FJsonObject& Payload,const FOGEntityId& Transition,FString& Error);
    UOGGameCoreSubsystem& Core;
    IOGWorldStore* Origin=nullptr;
    const FOGTurnBattle* Original=nullptr;
    FOGCanonicalTransactionFrame Frame;
    FOGVersionMechanicsReview Seen;
    FOGEntityId Owner,Subject;
    int64 WorldTick=-1,DefinitionRevision=-1;
    TUniquePtr<FOGTurnBattle> Candidate;
    FOGTurnBattleState Before;
    FOGWorldEvent Receipt;
    TWeakObjectPtr<AActor> Body;
    FOGCombatBodyCheckpoint PreviousBody,PreparedBody;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> PreparedConsumers,Consumers;
    bool bGuarded=false;
};
