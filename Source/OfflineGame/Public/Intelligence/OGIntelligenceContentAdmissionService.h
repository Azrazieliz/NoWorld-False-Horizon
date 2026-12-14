#pragma once

#include "Intelligence/OGIntelligenceContentDefinition.h"
#include "Persistence/OGWorldStore.h"

struct FOGStrategicRuleContext;

/** Prospective semantic admission of published, source-proven definitions. The
 * resulting receipts are causes for the normal intelligence planner; the same
 * gameplay services still own introduction, costs, geography and acquisition. */
class OFFLINEGAME_API FOGIntelligenceContentAdmissionService
{
public:
    FOGIntelligenceContentAdmissionService(IOGWorldStore& InStore,FOGOptionalPackageHost* InHost)
        :Store(InStore),Host(InHost) {}
    /** Cursor is the last merged admission UUID, not a row number or World time.
     * Restart on registry changes. Only advance after transaction publication.
     * Replaying completed entries is idempotent and preserves their first cause. */
    bool Reconcile(int64 Tick,int32 MaximumEntries,FOGEntityId& Cursor,bool& bMore,FString& Error);
    /** Returned meanings are explicitly availability data or individual beliefs.
     * No ownership, instance, disclosure or historical fact is inferred.
     * When an event supplies an additional single admissible subject system,
     * AuthorSystems preserves the original identity grant without expanding it. */
    bool Project(const FOGEntityId& Perspective,bool bWorldAuthor,const TArray<FName>& Systems,
        int64 Tick,int32 MaximumEntries,TArray<TSharedPtr<FJsonValue>>& Out,bool& bComplete,FString& Error,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>* RetainedConsumers=nullptr,
        const FOGEntityId& OnlyAdmission=FOGEntityId(),int32 AdditionalDiscoveryEvidence=0,
        const TArray<FName>* AuthorSystems=nullptr) const;
    /** For an already witness-filtered observation only. Returns no value
     * when the actual definition, chronology or discovery scope does not
     * match. Never copies author meaning or catalogue receipts to a person. */
    bool DiscoverObserved(const FOGContentId& DescriptorId,const FString& System,const FString& ObservedId,
        FName FactKey,const FOGEntityId& ObservedReceipt,int64 Tick,TSharedPtr<FJsonObject>& Value,FString& Error) const;
    /** Rechecks current admission, exact source revision and canonical
     * prospective restrictions for a selected content operand. */
    bool ResolveOperand(const FOGEntityId& Admission,const FString& ExpectedRevision,
        bool bProspectiveIntroduction,const FOGStrategicRuleContext& Context,FOGContentId& Out,FString& Error) const;
private:
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};

