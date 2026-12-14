#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "Math/OGLargeNumber.h"
#include "World/OGWorldStrategicEventDefinition.h"
#include "OGCharacterAdvancementDefinition.generated.h"

/** These are authored observations of real development, not universal XP bars. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAdvancementSkillRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName State;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TMap<FName,FOGLargeNumber> MinimumPractice;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAdvancementFactorRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId FactorId;
    /** Optional canonical substance/lineage, independently of broad Factor identity. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SubstanceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumPurityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumMaturityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumCompletenessBps=-1;
};

/** An actual donor/constituent identified by the accepted source receipt.
 * Paths address that immutable payload, never free command-provided facts. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAdvancementFactorSource
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OwnerPath;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString InstancePath;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId FactorId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SubstanceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RelationKind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumPurityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumMaturityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumCompletenessBps=-1;
    /** Optional exact loss from the retained donor. Zero preserves copy-only
     * inheritance. The receiving qualities are independently authored. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 DonorCompletenessCostBps=0;
    /** Uses canonical source facts and factor_source_owner / factor_source_instance bindings. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAdvancementClassRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ClassId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName AttainedTier;
    /** Absence does not confuse retained mastery with present expression. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ExpressionState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireActiveGrandMandate=false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAdvancementEventRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EventType;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MinimumDistinctEvents=1;
    /** Subject or actor; every witness must actually mention that canonical entity. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Subject=FName(TEXT("subject"));
    /** Facts are the retained event payload, never a caller's asserted achievement. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PredicateJson=TEXT("{\"constant\":true}");
};

UENUM(BlueprintType)
enum class EOGCharacterAdvancementOperation : uint8
{
    Skill, Factor, Class, GrandAppointment, GrandVacancy, RankDevelopment,
    RankBreakthrough, EffectiveRank, RestoreEffectiveRank, Route, Form,
    Reinforcement, Transcendence, WorldFantasm, PersonalWorld, Constitution, Recovery, SkillInvention
};

/** Operands are installed content. Runtime commands select the actual subject,
 * source receipt and explicitly required input instances, never result state. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterAdvancementOperation
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCharacterAdvancementOperation Kind=EOGCharacterAdvancementOperation::Skill;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Id;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SecondaryId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ResultState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ExpressionState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireExisting=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPlayerDirected=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString StatePatchJson=TEXT("{}");

    /** Skill practice uses sparse exact accumulation; dimensions and grants are authored. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TMap<FName,FOGLargeNumber> PracticeGrants;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> InputSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference NativeDefinition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> NativeResources;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName NativeRole;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSelectForKit=false;
    /** A learned integration may be selected independently of acquiring it.
     * Content can retain a compulsory or otherwise fixed native expression. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowOwnerSelection=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ReplacesSkillId;

    /** Factor substance is independently identified. Equivalent re-acquisition
     * integrates into the existing constituent while preserving every source. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SubstanceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName InputSelection;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> ParentFactors;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGAdvancementFactorSource> SourceFactors;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName LineageRelation=FName(TEXT("synthesis"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ResultPurityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ResultMaturityBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ResultCompletenessBps=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ResultExpressionBps=-1;

    /** Optional authored Grand succession. Both paths address the immutable
     * source event, not free command selections. Empty retains the ordinary
     * appointment (vacant seat or revision of the same bearer). */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString GrandPreviousBearerPath;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString GrandPreviousMandateReceiptPath;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName GrandSuccessionReason;

    /** Rank IDs are looked up in this same installed ordering used by combat. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference RankRules;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ResultLevel=0;
    /** Exceptional authored discontinuities must identify the causal rule. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bExceptionalRankTransition=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCompleteReinforcement=false;
    /** Declared EntityState claim values of the individual's existing constitution. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TMap<FName,FString> ConstitutionStateChanges;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber HealthRestoration;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 HealthRestorationBps=0;
    /** Existing authored permission to restore from zero HP. Only the
     * separate lifecycle owner can restore an individual declared dead. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPermitResurrection=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName InjuryState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 InjurySeverityBps=-1;
};

/** Optional personal performance gate. This is a selector over one
 * completed encounter, not an XP scale or a conversion from damage.
 * Skill identity is the actor's own latest completed use, never a borrowed
 * or returned effect. The usual authored operations grant all development. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAdvancementCombatExperience
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId EncounterDefinition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CompletedOwnSkill;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CompletedOwnVersion;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireOnlyStandingTeam=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequirePersonalDefeat=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber MinimumDirectDamage;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber MinimumPeriodicDamage;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber MinimumHealing;
    bool HasTerms() const
    {
        return !EncounterDefinition.IsEmpty() || !CompletedOwnSkill.IsEmpty() || !CompletedOwnVersion.IsEmpty() ||
            bRequireOnlyStandingTeam || bRequirePersonalDefeat || !MinimumDirectDamage.IsZero() ||
            !MinimumPeriodicDamage.IsZero() || !MinimumHealing.IsZero();
    }
};

/** One qualified developmental consequence. Definitions may be installed by an
 * independent content package and are not tied to any character or native kit. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCharacterAdvancementDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCharacterAdvancementDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("character_advancement"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SubjectKinds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId VersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredCurrentRarity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AcceptedSourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGAdvancementCombatExperience PersonalCombat;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAutomatic=false;
    /** Public, spoiler-safe owner invitation. Leaving these empty preserves
     * private or scripted rules. These strings grant neither qualification
     * nor control; the original source and every input must still be proven. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DirectionTitle;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FText DirectionOutcome;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FText DirectionWarning;
    bool HasOwnerInvitation() const { return !bAutomatic && !DirectionTitle.IsEmpty() && !DirectionOutcome.IsEmpty(); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRepeatable=false;
    /** Opt into permanent development at a settled live action boundary. The
     * owning encounter still validates the resulting body and Rank policy. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowLiveDevelopment=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    /** Required for Transcendence: actual power/Existence floor, separately
     * evaluated from the personal proofs. No chosen grade supplies this proof. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PowerFoundationJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGAdvancementSkillRequirement> RequiredSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGAdvancementFactorRequirement> RequiredFactors;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGAdvancementClassRequirement> RequiredClasses;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGAdvancementEventRequirement> RequiredEvents;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGCharacterAdvancementOperation> Operations;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventEffect> Effects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCatastrophicCollapse=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CausallyLockedPredicateJson=TEXT("{\"constant\":false}");
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};
