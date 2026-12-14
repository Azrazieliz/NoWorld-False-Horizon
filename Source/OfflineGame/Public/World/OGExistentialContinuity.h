#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "Core/OGEntityId.h"
#include "OGExistentialContinuity.generated.h"

UENUM(BlueprintType)
enum class EOGContinuityMechanismSource : uint8 { Subject, OwnedItems, RelatedWorldEntities, EquippedItems };

UENUM(BlueprintType)
enum class EOGContinuityOutcome : uint8 { RestoreOriginal, Regression, Reincarnation, OngoingRecovery };

/** A metaphysical route evaluates actual retained properties or actual related
 * agents/artifacts/operations. It does not create those prerequisites. */
/** A companion route supplies a real independent prerequisite to this route.
 * The alias is available to the existing predicate and consequence executors. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGContinuityCompanionRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RouteId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Binding;
};

/** Some laws require two independent witnesses; others require that the
 * same artifact or individual supplies two properties. No implicit policy. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGContinuityRoleRelation
{
    GENERATED_BODY()
    /** subject, mechanism, or a continuity_ binding reachable from this route. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName First;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Second;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSameEntity=false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGContinuityMechanism
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RouteId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGContinuityOutcome Outcome=EOGContinuityOutcome::RestoreOriginal;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGContinuityMechanismSource Source=EOGContinuityMechanismSource::Subject;
    /** RelatedWorldEntities only: every candidate is read from the canonical
     * entity table and must name the actual subject at SubjectReferencePath. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RelatedEntityKinds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString SubjectReferencePath;
    /** Uses subject/actor and mechanism bindings; fact.mechanism contains the
     * actual item/entity state, with no command-supplied capability assertions.
     * For a qualifying restoration, the same exact mechanism is bound to the
     * lifecycle effects. Owned and equipped items are separate relationships. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    /** A prerequisite can be available without constituting a surviving
     * continuation in its own right. Companion routes form a finite DAG. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPrerequisiteOnly=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContinuityCompanionRequirement> Companions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContinuityRoleRelation> RoleRelations;
    /** Passive mechanisms may survive a reservation or damage. These
     * requirements are opt-in only for an explicitly active item route. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireAvailableCustody=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireUsableItem=false;
    /** A living intervention, as opposed to a passive relationship or a
     * property left behind. Only valid on related canonical individuals. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireAvailableIntervener=false;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGExistentialContinuityDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGExistentialContinuityDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("existential_continuity"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContinuityMechanism> Mechanisms;
    /** Positive evidence of complete destruction under this particular law.
     * Absence of an installed recovery route never supplies terminal proof. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString TerminalEvidenceJson=TEXT("{\"constant\":false}");
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

/** Safe player projection. Internal metaphysical evidence and hidden route
 * identities are deliberately kept out of this native view. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGExistentialContinuityView
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId IndividualId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId IncarnationId;
    UPROPERTY(BlueprintReadOnly) FName LifeState;
    UPROPERTY(BlueprintReadOnly) FName Status;
    UPROPERTY(BlueprintReadOnly) bool bWorldMayContinue=true;
    UPROPERTY(BlueprintReadOnly) bool bMayInitiateNewWorld=false;
    UPROPERTY(BlueprintReadOnly) FOGEntityId TerminalReceipt;
    UPROPERTY(BlueprintReadOnly) FText Description;
};

struct FOGContinuityWitness
{
    FOGContentId RouteId;
    EOGContinuityOutcome Outcome=EOGContinuityOutcome::RestoreOriginal;
    FOGEntityId MechanismId;
    TSharedPtr<class FJsonObject> Evidence;
    TSharedPtr<class FJsonObject> CanonicalState;
    TMap<FName,FOGEntityId> CompanionBindings;
    TSharedPtr<class FJsonObject> CompanionEvidence;
};
class IOGWorldStore;
class FOGOptionalPackageHost;
class UOGIndividualLifecycleRuleDefinition;
struct FOGWorldIndividualView;
struct FOGStrategicRuleContext;

class OFFLINEGAME_API FOGExistentialContinuityService
{
public:
    explicit FOGExistentialContinuityService(IOGWorldStore& InStore):Store(InStore) {}
    bool Read(const FOGEntityId& Subject,int64 Tick,FOGExistentialContinuityView& Out,FString& Error,FOGOptionalPackageHost* Host=nullptr) const;
    /** Called by the existing lifecycle qualification and consequence engine. */
    bool Qualify(const UOGIndividualLifecycleRuleDefinition& Rule,const FOGWorldIndividualView& Before,
        FOGStrategicRuleContext& Context,bool& Eligible,FString& Error) const;
private:
    bool Evaluate(const UOGExistentialContinuityDefinition& Law,const FOGStrategicRuleContext& Context,
        TArray<FOGContinuityWitness>& Routes,bool& Terminal,TSharedPtr<class FJsonObject>& Proof,FString& Error) const;
    IOGWorldStore& Store;
};
