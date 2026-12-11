#pragma once

#include "Progression/OGCharacterAdvancementDefinition.h"
#include "Progression/OGProgressionRecords.h"

class IOGWorldStore;
class FOGOptionalPackageHost;

struct OFFLINEGAME_API FOGCharacterAdvancementRequest
{
    FOGEntityId ActorId,SubjectId,SourceEventId,RequestId;
    FOGContentId DefinitionId;
    /** Exact owned input instances when content requires an explicit selection. */
    TMap<FName,FOGEntityId> Selections;
    /** A finite installed synthesis grammar determines all executable meaning. */
    TMap<FName,FOGContentId> SkillInputs;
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
    FName SourceDefinitionSystem=TEXT("character_advancement");
    FOGEntityId SourceReceiptId;
};

/** Resolves actual qualification and applies it through the existing canonical
 * progression services. Receipts, costs, physical changes and side effects share
 * the caller's WorldStore transaction. No second development state is created. */
class OFFLINEGAME_API FOGCharacterAdvancementService
{
public:
    explicit FOGCharacterAdvancementService(IOGWorldStore& InStore,FOGOptionalPackageHost* InHost=nullptr)
        :Store(InStore),Host(InHost) {}
    bool Qualify(const FOGCharacterAdvancementRequest&,int64 Tick,
        FOGCharacterAdvancementQualification& Out,FString& Error) const;
    bool Execute(const FOGCharacterAdvancementRequest&,int64 Tick,
        const FOGWorldStrategicEffectExecutor& Effects,bool& bApplied,FString& Error);
    bool ObserveCanonicalEvent(const FOGEntityId& SourceEvent,int64 Tick,
        const FOGWorldStrategicEffectExecutor& Effects,FString& Error,bool* OutApplied=nullptr,
        TSharedPtr<FJsonObject>* OutAppliedConsequences=nullptr);
    bool DescribeCanonicalEvent(const FOGEntityId& SourceEvent,int64 Tick,
        TSharedPtr<FJsonObject>& Out,FString& Error) const;
    static bool WatchesEventType(FName EventType,bool& bWatches,FString& Error);
    /** Native kit consumers use the immutable learning receipt and any separate
     * proven selection. Available unselected skills retain their source metadata
     * for the owner-directed selector; unavailable skills yield no grant. */
    static bool ReadNativeSkillIntegration(const IOGWorldStore& Store,const FOGEntitySkillRecord& Skill,
        int64 Tick,FOGNativeLearnedSkillIntegration& Out,FString& Error);
private:
    bool QualifyResolved(const UOGCharacterAdvancementDefinition&,const FOGCharacterAdvancementRequest&,
        int64 Tick,FOGCharacterAdvancementQualification& Out,FString& Error) const;
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};
