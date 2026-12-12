#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Content/OGDefinitionLibrary.h"

struct FOGIntelligencePreparedJob;
struct FOGStrategicRuleContext;
class UOGIntelligenceDefinition;

/** Value-only projection. A native presenter never receives hidden assertions,
 * an author's working context, predicates or unrestricted WorldStore state. */
struct OFFLINEGAME_API FOGAuthoredNarrativeLine
{
    FString LineId;
    FOGEntityId SpeakerId;
    FString Text;
    FOGContentId PresentationId;
};

struct OFFLINEGAME_API FOGAuthoredNarrativePresentation
{
    FOGEntityId DocumentId;
    FOGEntityId ReceiptId;
    FOGEntityId ViewerId;
    FOGEntityId LocationId;
    FName Kind;
    FString Title;
    TArray<FOGAuthoredNarrativeLine> Lines;
    FOGContentId PresentationDefinitionId;
    /** Exact source leases are reacquired by the native presentation consumer. */
    TArray<FOGDefinitionReference> SourceReferences;
    bool bPlayerOnlyPerspective=false;
};

/** Canonical admission of original discourse, concealed truths and discovery
 * paths produced by the file-owned intelligence. Uses the existing transaction
 * and ledger; it neither grants arbitrary effects nor creates a second World.
 * Textual quality is the producing intelligence's competence, never inferred
 * from the fact that its typed output passed these execution checks. */
class OFFLINEGAME_API FOGNarrativeAuthorshipService
{
public:
    explicit FOGNarrativeAuthorshipService(IOGWorldStore& InStore,
        FOGOptionalPackageHost* InHost=nullptr):Store(InStore),Host(InHost) {}

    bool Project(const UOGIntelligenceDefinition& Definition,
        const FOGEntityId& Perspective,const FOGEntityId& Thread,
        const FOGStrategicRuleContext& Context,TSharedPtr<FJsonObject>& Out,FString& Error) const;

    /** Called only inside the actual accepted proposal transaction, after its
     * mechanical nodes settled. Pure generation never implies actual events. */
    bool Apply(const FOGIntelligencePreparedJob& Prepared,
        const TSharedPtr<FJsonObject>& Proposal,const FOGStrategicRuleContext& Context,
        const TMap<FString,FOGEntityId>& AppliedNodes,FString& Error);

    /** Only the explicitly disclosed audience can retrieve this presentation.
     * Player-only perspective does not create protagonist/character knowledge. */
    bool ReadPresentation(const FOGEntityId& Document,const FOGEntityId& Viewer,
        int64 Tick,FOGAuthoredNarrativePresentation& Out,FString& Error) const;

    bool ListPresentations(const FOGEntityId& Viewer,int64 Tick,
        TArray<FOGEntityId>& Out,FString& Error) const;

    /** Authored canonical predicates can consume an established/constructed
     * assertion. Hypotheses, ambiguity and narrative wording return no truth. */
    static bool ReadTruth(IOGWorldStore& Store,FName Scope,const FOGEntityId& Subject,
        FName Predicate,int64 Tick,TSharedPtr<FJsonValue>& Out,FOGEntityId& Receipt,FString& Error);

private:
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};
