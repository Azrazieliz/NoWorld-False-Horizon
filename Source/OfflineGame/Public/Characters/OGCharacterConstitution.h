#pragma once

#include "CoreMinimal.h"
#include "Characters/OGCharacterMovementHull.h"
#include "Content/OGSystemBindingComponent.h"
#include "Rules/OGRulePriority.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "OGCharacterConstitution.generated.h"

class FJsonObject;

class UOGTraversalCapabilityComponent;
class UPrimitiveComponent;
class UOGCharacterAppearanceComponent;

/** Authored physical predicates use existing canonical state; a class or Factor
 * never implies a universal ability by its name. */
UENUM(BlueprintType)
enum class EOGConstitutionConditionKind : uint8
{
    Identity, Version, Factor, Class, Skill, Form, Equipment, EffectiveRank,
    RouteNode, Transcendence, WorldFantasm, WorldManifestation, EntityState, InjurySeverity, GrandMandate,
    EquipmentAffinity, EquipmentProficiency
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGConstitutionCondition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGConstitutionConditionKind Kind=EOGConstitutionConditionKind::Factor;
    /** Source content identity. SecondaryId is equipment slot, route node or Fantasm expression as applicable. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Id;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SecondaryId;
    /** Explicit class/skill/form/route state, never inferred from acquisition. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName State;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EntityField;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ExpectedValue;
    /** -1 leaves a canonical Factor property unconstrained. Ownership alone
     * is not disabled by zero expression. Authors select any actual threshold. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumPurityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumMaturityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumCompletenessBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumExpressionBps=-1;
    /** Explicit interval for the existing injury severity record only. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumInjuryBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumInjuryBps=10000;
    /** Authored affinity/proficiency threshold; no universal statistical multiplier. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MinimumDevelopmentValue=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId DevelopmentStageId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bNegate=false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGConstitutionPart
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId PartId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ParentPartId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId MaterialId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Morphology;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bInitiallyPresent=true;
    /** Optional exact tags on dedicated, already rigged child primitives.
     * Each tag identifies one component. The receiver can suppress and
     * restore its authored visibility and query collision as a unit. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> NativePartTags;
    /** An occupied slot cannot outlive one of its declared supports. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> SupportedEquipmentSlots;
    /** An absent parent makes all dependent parts unavailable. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ProvidedCapabilities;
};

UENUM(BlueprintType)
enum class EOGConstitutionClaimTarget : uint8 { Part, Capability };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGConstitutionClaim
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGRulePriority Priority;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGConstitutionClaimTarget Target=EOGConstitutionClaimTarget::Capability;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId PartId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Capability;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bEnable=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConstitutionCondition> Conditions;
    /** Compound function can require multiple present anatomical parts. Part
     * claims themselves are evaluated before this functional dependency stage. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RequiredParts;
};

/** Read-only, derived physical capabilities and the winning authored causes. */
struct OFFLINEGAME_API FOGCharacterConstitutionProjection
{
    FOGContentId BodyPlanId;
    TArray<FOGContentId> PresentParts;
    TSet<FOGContentId> UnavailableEquipmentSlots;
    TArray<FName> Capabilities;
    TMap<FOGContentId,FOGContentId> PartCauses;
    TMap<FName,FOGContentId> CapabilityCauses;
};

using FOGConstitutionSkillObserver = TFunction<bool(const FOGEntitySkillRecord&,FName,bool&,FString&)>;

/** Same authored model for a Manifestation, Ruler, NPC or procedural body.
 * Neither appearance assets nor privacy/presentation state grant gameplay capability. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCharacterConstitutionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCharacterConstitutionDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BodyPlanId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    /** Canonical body plan, never the wardrobe or privacy selection. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGCharacterMovementHull MovementHull;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConstitutionPart> Parts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> IntrinsicCapabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConstitutionClaim> Claims;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    bool Evaluate(const FOGFoundationCharacterPhysicalProjection& State,
        FOGCharacterConstitutionProjection& Out,FString& Error,
        const FOGConstitutionSkillObserver* SkillObserver=nullptr,
        TOptional<int64> AsOfWorldTick={},const IOGWorldStore* AsOfStore=nullptr) const;
};

/** Value-only committed constitution plus exact published definition consumers.
 * No Actor, skeletal mesh or traversal component is necessary. A caller retaining
 * this snapshot must release its consumers before the optional package host ends.
 * A successful query with bHasConstitution=false means no authored constitution
 * was declared by available source; an unavailable required source is an error. */
struct OFFLINEGAME_API FOGCommittedCharacterConstitution
{
    FOGContentId ProfileId, DefinitionId;
    FName EntityKind;
    bool bHasConstitution=false;
    FOGCharacterConstitutionProjection Projection;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Consumers;
};

class OFFLINEGAME_API FOGCharacterConstitutionQuery
{
public:
    static bool ResolveCommitted(IOGWorldStore& Store,const FOGFoundationCharacterContext& Context,
        FOGOptionalPackageHost* Host,FOGCommittedCharacterConstitution& Out,FString& Error,
        TOptional<int64> AsOfWorldTick={});
private:
    friend class UOGGameCoreSubsystem;
    friend class FOGStrategicRuleExecution;
    friend class FOGCharacterAdvancementService;
    friend class FOGCharacterVersionPresentation;
    friend class FOGEquipmentGameplayService;
    friend class FOGFoundationWorldSimulationRuntime;
    friend class FOGSystemicInteractionRuntime;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FOGCommittedConstitutionWithoutActorTest;
#endif
    // Only the canonical combat and physical World movement transactions own
    // this transaction view. Actor/UI/ordinary consumers cannot use it.
    static bool ResolveInActionTransaction(IOGWorldStore& Store,const FOGFoundationCharacterContext& Context,
        FOGOptionalPackageHost* Host,FOGCommittedCharacterConstitution& Out,FString& Error,
        TOptional<int64> AsOfWorldTick={});
    static bool ResolveScoped(IOGWorldStore& Store,const FOGFoundationCharacterContext& Context,
        FOGOptionalPackageHost* Host,FOGCommittedCharacterConstitution& Out,FString& Error,bool bActionTransaction,
        TOptional<int64> AsOfWorldTick);
};

/** The existing system binding owns the package closure. This receiver projects
 * committed physical state independently of movement and attaches the existing
 * native traversal consumer when the authored actor actually has one. */
UCLASS(ClassGroup=(OfflineGame))
class OFFLINEGAME_API UOGCharacterConstitutionReceiver : public UOGDefinitionReceiverComponent
{
    GENERATED_BODY()
public:
    UOGCharacterConstitutionReceiver();
    virtual bool PrepareDefinition_Implementation(UDataAsset*,const FOGDefinitionBindingContext&,FString&) override;
    virtual void ActivateDefinition_Implementation() override;
    virtual void ReleaseDefinition_Implementation() override;
    bool IsConstitutionActive() const;
    bool HasNativeParts() const { return !NativeParts.IsEmpty(); }
    bool ReadProjection(FOGCharacterConstitutionProjection& Out,FString& Error);
    bool HasProjectedCapability(FName Capability);
    TArray<FName> ReadCapabilities();
protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    UPROPERTY(Transient) TObjectPtr<UOGCharacterConstitutionDefinition> Prepared;
    TWeakObjectPtr<UOGTraversalCapabilityComponent> Traversal;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    const IOGWorldStore* CachedStore=nullptr; // identity comparison only
    FOGCanonicalReadStamp CachedStamp;
    int64 CachedLibraryRevision=-1;
    int64 CachedWorldTick=-1;
    FOGCharacterConstitutionProjection Cached;
    bool bHasCache=false,bActive=false,bTraversalExpected=false;
    friend class UOGCharacterAppearanceComponent;
    friend class FOGCharacterVersionPresentation;
    friend class FOGCharacterAdvancementService;
    /** Read actual components, never mutate them under a borrowed savepoint.
     * Unloaded characters retain canonical changes without a false live proof. */
    static bool PrepareDevelopment(IOGWorldStore& Store,const FOGEntityId& Subject,
        const FOGEntityId& Transition,const FOGEntityId& Battle,UOGCharacterConstitutionReceiver* Live,
        const FOGCommittedCharacterConstitution& Before,const FOGCommittedCharacterConstitution& After,
        FJsonObject& Proof,FString& Error);
    bool CanPublishPartTransition(const FOGCommittedCharacterConstitution& Before,
        const FOGCommittedCharacterConstitution& After,FJsonObject& Proof) const;
    struct FBoundPart
    {
        FOGContentId Id;
        FName Tag;
        TWeakObjectPtr<UPrimitiveComponent> Component;
        ECollisionEnabled::Type Collision=ECollisionEnabled::NoCollision;
        bool bVisible=false;
        bool bWithheld=false;
    };
    struct FNativePartHandoff
    {
        TArray<FBoundPart> Parts;
        FOGCharacterConstitutionProjection Projection;
        FOGCanonicalReadStamp Stamp;
        const IOGWorldStore* Store=nullptr;
        int64 LibraryRevision=-1,WorldTick=-1;
    };
    static bool ResolveNativeParts(const UOGCharacterConstitutionDefinition& Definition,AActor* Owner,
        const TArray<UPrimitiveComponent*>& Primitives,TArray<FBoundPart>& Out,FString& Error);
    static UOGCharacterAppearanceComponent* ArticulationOwner(const UPrimitiveComponent* Part);
    static bool PermittedNativePhysics(const UPrimitiveComponent* Part);
    // Native-only staging on the existing committed constitution authority.
    // Does not admit an uncommitted gameplay transition or change equipment.
    bool StageNativePartHandoff(const FOGEntityId& Entity,
        const TSet<UPrimitiveComponent*>& Retiring,
        const TMap<UPrimitiveComponent*,ECollisionEnabled::Type>& Candidates,
        FNativePartHandoff& Out,FString& Error);
    bool ValidateNativePartHandoff(const FNativePartHandoff& Handoff,FString& Error) const;
    void CommitNativePartHandoff(FNativePartHandoff&& Handoff);
    bool GetNativePartPublication(const UPrimitiveComponent* Component,bool& bVisible,ECollisionEnabled::Type& Collision) const;
    void WithholdNativePart(UPrimitiveComponent* Component);
    TArray<FBoundPart> NativeParts;
    bool bPartsInstalled=false;
    bool PrepareParts(const UOGCharacterConstitutionDefinition& Definition,FString& Error);
    bool PublishParts(const FOGCharacterConstitutionProjection& Projection,FString& Error);
    bool RefreshProjection(FString& Error);
};
