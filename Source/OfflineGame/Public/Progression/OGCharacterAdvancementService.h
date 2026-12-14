#pragma once

#include "Progression/OGCharacterAdvancementDefinition.h"
#include "Progression/OGProgressionRecords.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
class FJsonObject;
struct FOGCommittedCharacterConstitution;

struct OFFLINEGAME_API FOGCharacterKitBoundaryReadiness
{
    bool bAvailable=false;
    FString Reason;
    FOGEntityId BattleId,CombatReceiptId;
    /** Prepare the actual retained anatomy only. A successful result describes
     * native admission, not a claim that the surrounding transaction committed. */
    TFunction<bool(const FOGCommittedCharacterConstitution&,const FOGCommittedCharacterConstitution&,FJsonObject&)> SupportsParts;
    /** Only the encounter owner can project a staged transaction onto a
     * detached copy of its accepted combat state. Never publish from here. */
    TFunction<bool(const UOGCharacterAdvancementDefinition&,FJsonObject&,bool&,FString&)> InspectDevelopment;
};
/** Supplied only by the owning native encounter runtime. False reports an
 * authority/read failure; a successful read can retain a temporary wait reason. */
using FOGCharacterKitMutationBoundary=TFunction<bool(const FOGEntityId& Subject,int64 Tick,
    FOGCharacterKitBoundaryReadiness& Out,FString& Error)>;

struct OFFLINEGAME_API FOGCharacterAdvancementRequest
{
    FOGEntityId ActorId,SubjectId,SourceEventId,RequestId;
    FOGContentId DefinitionId;
    /** Exact owned input instances when content requires an explicit selection. */
    TMap<FName,FOGEntityId> Selections;
    /** Installed source rules determine all executable meaning. */
    TMap<FName,FOGContentId> SkillInputs;
    /** Ordered variable input groups. A role cannot occur in both maps. The
     * source defines admitted inputs and cardinality; no mechanics come from
     * the request. Empty optional groups retain the explicit empty selection. */
    TMap<FName,TArray<FOGContentId>> SkillInputSequences;
    /** Shared strict reader for native commands, canonical experience and
     * installed intelligence effects. It grants no input eligibility. */
    bool ReadSkillInputs(const TSharedPtr<FJsonObject>& Payload,const TCHAR* ScalarField,
        const TCHAR* SequenceField,FString& Error);
};

struct OFFLINEGAME_API FOGCharacterAdvancementQualification
{
    bool bQualified=false;
    FString Reason;
    FString EvidenceJson=TEXT("{}");
};

struct OFFLINEGAME_API FOGNativeLearnedSkillIntegration
{
    bool bSelected=false;
    bool bOwnerSelectable=false;
    FName Role;
    FOGDefinitionReference Definition;
    TArray<FOGDefinitionReference> Resources;
    FOGContentId ReplacesSkillId;
    FOGContentId SourceDefinitionId;
    FName SourceDefinitionSystem=FName(TEXT("character_advancement"));
    FOGEntityId SourceReceiptId;
};

struct OFFLINEGAME_API FOGCharacterAdvancementOpportunity
{
    FOGEntityId SourceEventId,OwnerId;
    int64 AttemptOrdinal=0;
};

/** Resolves actual qualification and applies it through the existing canonical
 * progression services. Receipts, costs, physical changes and side effects share
 * the caller's WorldStore transaction. No second development state is created. */
class OFFLINEGAME_API FOGCharacterAdvancementService
{
public:
    explicit FOGCharacterAdvancementService(IOGWorldStore& InStore,FOGOptionalPackageHost* InHost=nullptr,
        FOGCharacterKitMutationBoundary InKitBoundary={})
        :Store(InStore),Host(InHost),KitBoundary(MoveTemp(InKitBoundary)) {}
    bool Qualify(const FOGCharacterAdvancementRequest&,int64 Tick,
        FOGCharacterAdvancementQualification& Out,FString& Error) const;
    bool Execute(const FOGCharacterAdvancementRequest&,int64 Tick,
        const FOGWorldStrategicEffectExecutor& Effects,bool& bApplied,FString& Error);
    bool ObserveCanonicalEvent(const FOGEntityId& SourceEvent,int64 Tick,
        const FOGWorldStrategicEffectExecutor& Effects,FString& Error,bool* OutApplied=nullptr,
        TSharedPtr<FJsonObject>* OutAppliedConsequences=nullptr);
    bool DescribeCanonicalEvent(const FOGEntityId& SourceEvent,int64 Tick,
        TSharedPtr<FJsonObject>& Out,FString& Error) const;
    /** Existing Director retries retained source opportunities only when their
     * original qualification and actual mutation boundary can be reconsidered. */
    bool ListReadyOpportunities(int64 Tick,TArray<FOGCharacterAdvancementOpportunity>& Out,FString& Error) const;
    static bool WatchesEventType(FName EventType,bool& bWatches,FString& Error);
    /** Native kit consumers use the immutable learning receipt and any separate
     * proven selection. Available unselected skills retain their source metadata
     * for the owner-directed selector; unavailable skills yield no grant. */
    static bool ReadNativeSkillIntegration(const IOGWorldStore& Store,const FOGEntitySkillRecord& Skill,
        int64 Tick,FOGNativeLearnedSkillIntegration& Out,FString& Error);
private:
    bool ExecuteScoped(const FOGCharacterAdvancementRequest&,int64 Tick,
        const FOGWorldStrategicEffectExecutor&,bool& Applied,FString& Error,FOGEntityId* DeferredBattle);
    bool QualifyResolved(const UOGCharacterAdvancementDefinition&,const FOGCharacterAdvancementRequest&,
        int64 Tick,FOGCharacterAdvancementQualification& Out,FString& Error) const;
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
    FOGCharacterKitMutationBoundary KitBoundary;
};
