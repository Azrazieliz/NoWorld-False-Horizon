#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGWorldStrategicEventDefinition.h"
#include "OGIntelligenceDefinition.generated.h"

/** Ordinary independently installed content; the native ABI remains in the APK. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceSource
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ContentRelativePath;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString Namespace;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString Revision;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString Sha256;
};

/** A separately acquired native competence. Its exact source must also appear
 * in KnowledgeSources. Empty roles remain explicitly unavailable; assigning a
 * role does not manufacture its learned parameters or change its native ABI. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceOperativeRole
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Role;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString Namespace;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString Revision;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString Operation;
    /** The producing file's authored application contract, not a new SDK type. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString Interface;
};

/** Exact supported SDK nativeQuery requests over retained operational sources.
 * Scan continuations run in the same native lease; partial data stays labelled. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceKnowledgeQuery
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Key;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString RequestJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumPages=1;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceParticipantSlot
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Name;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EntityKind;
    /** Participant must be present in these actual facts of the perspective. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> KnowledgeFactKeys;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowPerspective=false;
    /** Explicit command-ownership scope, available only when this Ruler's
     * actual current roster is projected. It does not disclose foreign skills. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowOwnedManifestation=false;
    /** Exact current Domain Authority, using the same sovereign permission
     * direction as the Core executor; never a foreign Concept lookup. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowControlledCore=false;
    /** A PartySlot may select this individual's own accessible semantic memories, not World entities. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowOwnMemory=false;
    /** Exact directly commanded armies, projected from the canonical faction authority. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowCommandedArmy=false;
    /** Used by PartySlots only. These are source-owned ordered role bounds;
     * canonical mission rules still decide actual eligibility and party size. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumSelections=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSelections=1;
};

/** A definition operand drawn from exact semantic admissions. The intelligence
 * selects an admitted source identity, never an arbitrary content ID or rule. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceContentSlot
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Name;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName DefinitionSystem;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredSemanticTags;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bFromCausalAdmissionOnly=false;
    /** New introduction requires the source's prospective restrictions again.
     * Existing acquisition/use remains governed by its actual gameplay service. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProspectiveIntroduction=true;
    /** A variable role selects an ordered array of exact admission IDs. The
     * existing one-to-one role keeps its string representation. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumSelections=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSelections=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowRepeatedSelections=false;
};

/** An operand from this perspective's own earned techniques, including exact
 * retained inventions. It is not a fabricated installed content admission. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceTechniqueSlot
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Name;
    /** Empty accepts any currently available learned native role. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> NativeRoles;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> AllowedSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumSelections=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSelections=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowRepeatedSelections=false;
};

/** Ordered existing Concepts of one bound, currently controlled Core. The
 * identities name owned instances, not installed global definition operands. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceConceptSlot
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Name;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CoreSlot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> AllowedConcepts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumSelections=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSelections=1;
};

/** A trusted reusable operator, not a pre-enumerated story/skill combination.
 * A proposal composes these in a dependency DAG. Payload strings exactly equal
 * to $binding.<slot> are replaced only by admitted canonical participant IDs.
 * All numeric/gameplay operands remain the installed author's authority. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceGameplayOperator
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName OperatorId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText Meaning;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceParticipantSlot> Slots;
    /** Exact distinct ordered participants, substituted with $party.<name>.
     * Party selection never permits foreign roster inspection or a fallback. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceParticipantSlot> PartySlots;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceContentSlot> ContentSlots;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceTechniqueSlot> TechniqueSlots;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceConceptSlot> ConceptSlots;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString RequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString PostconditionsJson=TEXT("{\"constant\":true}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventEffect> Effects;
    /** Repeated composition must be explicitly permitted by this operator. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRepeatable=false;
};

UENUM(BlueprintType)
enum class EOGIntelligencePerspective : uint8
{
    /** An individual's beliefs, uncertainty and evidence; never global truth. */
    Individual,
    /** World authorship may inspect its retained causes; it still cannot grant knowledge. */
    WorldAuthor
};

/** Canonical truth projection available only to World authorship. Individuals
 * remain restricted to their actual knowledge. Fields and relevance predicates
 * are installed data; a selector neither creates entities nor makes them known. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceWorldScope
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ScopeId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EntityKind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> Fields;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString RequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumExamined=2048;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumResults=128;
};

/** An authored epistemic rule over actual canonical facts. A generated note is
 * an interpretation; these predicates alone classify its support, contradiction
 * or resolution. No note becomes gameplay truth merely by being generated. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceContinuityRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Kind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText Meaning;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString SupportedJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString ContradictedJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString ResolvedJson=TEXT("{\"constant\":false}");
};

/** An installed source law for original narrative admission. Generated text
 * cannot choose its authority or its own disclosure predicate. A foundation's
 * value is fixed by the installed source; a constructed truth cannot replace it.
 * These fields describe authority, not a plot template or an owner review queue. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIntelligenceAuthorshipRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText Meaning;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ClaimPredicates;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SubjectKinds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> DocumentKinds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowConstructedTruth=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowHypotheses=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowMetaphysicalAmbiguity=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowMysteries=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowPlayerOnlyPerspective=false;
    /** A real, undiscarded presentation of a diegetic line may teach its exact
     * referenced claims. Authoring the line or dismissing it never teaches. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bTeachPresentedClaims=false;
    /** Current observation scope: actor/target=viewer, subject=claim subject,
     * location=disclosed location; facts carry the original line and document. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString PresentedKnowledgeJson=TEXT("{\"constant\":false}");
    /** Existing ordinary player commands this original discourse may offer.
     * The installed narrative catalog owns all costs, conditions and effects. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> PlayerChoiceCommands;
    /** A canonical JSON object {"value":...}; empty means no foundation grant.
     * The candidate must match it exactly and can never revise it afterward. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString FoundationValueJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString AdmissionJson=TEXT("{\"constant\":false}");
    /** Evaluated with target=actual audience and source-owned candidate facts. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString DisclosureJson=TEXT("{\"constant\":false}");
};

/** Installed semantic responsibility. Different responsibilities may use different
 * Asterion packages. Registration grants neither ownership nor gameplay success. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGIntelligenceDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGIntelligenceDefinition() { System=DefinitionSystem(); }
    static FName DefinitionSystem() { return TEXT("game.intelligence"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Responsibility;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText Objective;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGIntelligencePerspective Perspective=EOGIntelligencePerspective::Individual;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName PerspectiveEntityKind;
    /** Empty means the source primary entity, after exact entity-kind validation.
     * For a character observing individual.action_resolved, the primary is
     * the action runtime; resolve only its proven actor, never other related IDs. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEntityId> PerspectiveEntities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ObservedEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString EligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString GoalSatisfiedJson=TEXT("{\"constant\":false}");
    /** Optional exact formal goal over current native qualification evidence.
     * The owned program compares alternatives without claiming literary or
     * perceptual competence. Empty preserves ordinary semantic authorship.
     * Constraints and ordered preferences are source-owned; the worker cannot
     * change them, invent a metric, or treat a preview as a canonical outcome. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString FormalDecisionJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ContextFactKeys;
    /** Only explicitly declared own-state fields are projected, never arbitrary entity JSON. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> OwnStateFields;
    /** Current own learned integrations, not another individual's private kit.
     * Work limits bound inspected records and exact native evidence bytes. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeOwnLearnedTechniques=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOwnTechniquesExamined=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOwnTechniqueEvidenceBytes=1048576;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeOwnedDomainConcepts=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDomainCoresExamined=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDomainConcepts=512;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDomainContextBytes=2097152;
    /** Actual current native construction qualification without paying,
     * acquiring a Concept or pretending to forecast Domain combat outcomes. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowDomainInquiries=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDomainInquiriesPerContext=4;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDomainCandidates=8;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDomainSelectedInputs=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDomainEvidenceBytes=2097152;
    /** Only these installed systems are projected into this responsibility. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ContextContentSystems;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceWorldScope> WorldContextScopes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceContinuityRule> ContinuityRules;
    /** Shared scope joins author responsibilities into one continuous history.
     * Individuals still receive only their own explicitly disclosed records. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName AuthorshipScope;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceAuthorshipRule> AuthorshipRules;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumAuthorshipRecords=256;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumAuthorshipBytes=2097152;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceGameplayOperator> Operators;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGIntelligenceSource AsterionSource;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceSource> KnowledgeSources;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceOperativeRole> OperativeRoles;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceKnowledgeQuery> KnowledgeQueries;
    /** Trust keys are independently admitted with this content definition. No private keys. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString TrustedKeysJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ExportedOperation;
    /** Limited fallback executes an explicitly authored sequence, not advanced invention. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> DeterministicFallback;
    /** Resource budgets are host work limits, not limits on a character's power. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionWork=1000000;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionReadBytes=67108864;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionOutputBytes=16777216;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionMemoryBytes=268435456;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ExecutionDepth=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionBranches=100000;
    /** Engineering work envelope for one plan, with continuation across later receipts. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumPlanNodes=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumContextFacts=512;
    /** Explicit private semantic memory scope. Sealed, destroyed, revised and future memories are never projected. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeOwnSemanticMemories=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOwnSemanticMemories=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOwnSemanticMemoryBytes=1048576;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeOwnMilitaryContext=false;
    /** Work/evidence grants, not an army or civilization size limit. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumMilitaryArmiesExamined=1024;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumMilitaryArmies=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumMilitaryEvidenceBytes=1048576;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumContextContent=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumMemoryJobs=64;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumContinuityEntries=128;
    /** Native work allowance after actual rejected proposals. Does not limit
     * character ability, story length or future reconsideration after change. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumReplansPerContext=8;
    /** Optional exact knowledge facts authorizing conditional declarative Turn
     * inquiries. Empty disables this protocol. Every key must also be a normal
     * ContextFactKey; enabling it never observes an opponent automatically. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> CombatModelFactKeys;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumCombatInquiriesPerContext=4;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumCombatScenarios=16;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumCombatActions=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumCombatModelBytes=16777216;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MaximumCombatExpansionUnits=1000000;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumCombatOutcomeBytes=16777216;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumCombatLogEvents=32768;
    /** Owner-scoped command/receipt access. These profiles must belong to an
     * actual Ruler; no foreign or hidden roster is projected. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeOwnedDispatchContext=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOwnedDispatchContext=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOwnedDispatchParticipants=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowDispatchInquiries=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDispatchInquiriesPerContext=4;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDispatchCandidates=32;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDispatchParticipantSelections=256;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDispatchEvidenceBytes=1048576;
    /** Read-only current qualification of independently selected construction
     * candidates. This does not execute advancement or assume a live kit boundary. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowDevelopmentInquiries=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDevelopmentInquiriesPerContext=4;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDevelopmentCandidates=8;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDevelopmentSelectedInputs=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDevelopmentEvidenceBytes=2097152;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};
