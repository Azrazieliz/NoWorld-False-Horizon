#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Content/OGDefinitionLibrary.h"
#include "Narrative/OGNarrativeService.h"

struct FOGIntelligencePreparedJob;
struct FOGStrategicRuleContext;
class UOGIntelligenceDefinition;
struct FOGIntelligenceAuthorshipRule;

struct OFFLINEGAME_API FOGAuthoredNarrativeChoice
{
    FString ChoiceId;
    FString Text;
};

struct OFFLINEGAME_API FOGAuthoredNarrativeChoiceReview
{
    FOGNarrativeCommand Command;
    FOGNarrativePreview Preview;
    FString ChoiceToken;
    bool bAlreadySelected=false;
    FString SelectedChoiceId;
    FOGEntityId SelectionReceipt;
};

/** Value-only projection. A native presenter never receives hidden assertions,
 * an author's working context, predicates or unrestricted WorldStore state. */
struct OFFLINEGAME_API FOGAuthoredNarrativeLine
{
    FString LineId;
    FOGEntityId SpeakerId;
    FString Text;
    FOGContentId PresentationId;
    TArray<FOGAuthoredNarrativeChoice> Choices;
    FString SelectedChoiceId;
    FOGEntityId ChoiceSelectionReceipt;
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

    /** Same transaction as an actual one-line presentation advance. The
     * receipt must retain presented_line_id, previous_line and next_line;
     * dismiss/skip/player-only/unauthorized sources never grant knowledge. */
    bool ObservePresentation(const FOGWorldEvent& PresentationReceipt,int64 Tick,FString& Error);

    static bool VerifyKnowledgeFact(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,
        int64 Tick,bool& Visible,FString& Error);

    /** ActualContext must come from the current controlled body and, when
     * required, physically resolved narrative subject. It must match every
     * retained command participant; there is no target or actor substitution. */
    bool ReviewChoice(const FOGEntityId& Document,const FOGNarrativeContext& ActualContext,
        const FString& LineId,const FString& ChoiceId,int64 Tick,
        FOGAuthoredNarrativeChoiceReview& Out,FString& Error) const;

    /** Internal physical-context resolution only; no effect/cost authority is
     * returned to a caller. The subject originates in the exact accepted
     * command, never in the wording or apparent speaker of a passage. */
    bool ReadChoiceContext(const FOGEntityId& Document,const FOGEntityId& Viewer,
        const FString& LineId,const FString& ChoiceId,int64 Tick,FOGNarrativeContext& Out,
        bool& RequiresPhysicalSubject,FString& Error) const;

    /** Explicit player selection only, inside ExecuteGameplayAction. Executes
     * the existing canonical narrative command and records its original
     * authored-choice receipt in that same transaction. */
    bool ApplyChoice(const FOGEntityId& Document,const FOGNarrativeContext& ActualContext,
        const FString& LineId,const FString& ChoiceId,const FString& ChoiceToken,
        const FOGEntityId& RequestId,int64 Tick,const FOGWorldStrategicEffectExecutor& Effects,
        FOGCanonicalClockRuntime* Clock,bool& AlreadyApplied,FString& Error);

    bool ReadChoiceSelection(const FOGEntityId& Document,const FOGEntityId& Viewer,
        const FString& LineId,int64 Tick,FString& SelectedChoiceId,FOGEntityId& Receipt,FString& Error) const;

    /** Authored canonical predicates can consume an established/constructed
     * assertion. Hypotheses, ambiguity and narrative wording return no truth. */
    static bool ReadTruth(IOGWorldStore& Store,FName Scope,const FOGEntityId& Subject,
        FName Predicate,int64 Tick,TSharedPtr<FJsonValue>& Out,FOGEntityId& Receipt,FString& Error);

private:
    bool ProjectDecision(const UOGIntelligenceDefinition& Definition,const FOGEntityId& Perspective,
        const FOGStrategicRuleContext& Context,TSharedPtr<FJsonObject>& Out,FString& Error) const;
    bool ProjectCommandOptions(const UOGIntelligenceDefinition& Definition,const FOGEntityId& Perspective,
        const FOGStrategicRuleContext& Context,const TSharedPtr<FJsonObject>& Opening,
        TSharedPtr<FJsonObject>& Out,FString& Error) const;
    bool AdmitLineChoices(const FOGIntelligenceAuthorshipRule& Rule,bool PlayerOnly,
        const FOGEntityId& Perspective,const FOGEntityId& Viewer,const FOGEntityId& Location,const TSharedPtr<FJsonObject>& Memory,
        const TSharedPtr<FJsonObject>& Input,TSharedPtr<FJsonObject>& Output,FString& Error) const;
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};
