#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"

class FOGTurnBattle;
class IOGWorldStore;
class FArchive;
struct FOGQueuedTriggeredAction;
struct FOGNativePassiveTrigger;
struct FOGNativeTacticalAssessment;

/** A native reaction adapter must distinguish a factual unavailable action
 * from an authority/read failure; only the former permits an authored Skip. */
enum class EOGSpecializedReactionAdmission : uint8 { Ready, Unavailable, AuthorityFailure };

/** Actual encounter-local state supplied by an installed native mechanism.
 * Copies must be independent: FOGTurnBattle executes on a detached candidate.
 * Serialization is data-only; callbacks are rebuilt by the authority binder. */
class OFFLINEGAME_API FOGNativeCombatExtensionState
{
public:
    virtual ~FOGNativeCombatExtensionState()=default;
    virtual TUniquePtr<FOGNativeCombatExtensionState> Clone() const=0;
    virtual bool SerializeCheckpoint(FArchive& Archive,int32 Version,FString& Error)=0;
    virtual bool Validate(const FOGTurnBattle& Battle,FString& Error) const=0;
    virtual bool IsSettled() const { return true; }
};

struct OFFLINEGAME_API FOGNativeCombatExtensionSlot
{
    TUniquePtr<FOGNativeCombatExtensionState> Value;
    FOGNativeCombatExtensionSlot()=default;
    FOGNativeCombatExtensionSlot(const FOGNativeCombatExtensionSlot& Other)
    { if (Other.Value) Value=Other.Value->Clone(); }
    FOGNativeCombatExtensionSlot& operator=(const FOGNativeCombatExtensionSlot& Other)
    {
        if (this!=&Other) { if (Other.Value) Value=Other.Value->Clone(); else Value.Reset(); }
        return *this;
    }
    FOGNativeCombatExtensionSlot(FOGNativeCombatExtensionSlot&&)=default;
    FOGNativeCombatExtensionSlot& operator=(FOGNativeCombatExtensionSlot&&)=default;
};

/** A family owns the installed canonical callbacks for one or more exact
 * execution Versions. The family identity is persisted independently of any
 * individual participant. Bind receives the reopened Store, not a stale one. */
using FOGNativeCombatAuthorityBinder = TFunction<bool(FOGTurnBattle&,IOGWorldStore&,const FOGEntityId&,FString&)>;
using FOGNativeCombatAuthorityOverrides = TMap<FName,FOGNativeCombatAuthorityBinder>;

struct OFFLINEGAME_API FOGNativeCombatAuthority
{
    FName Id;
    int32 Version=1;
    int32 MinimumReadableVersion=1;
    bool bLegacySingleProviderCheckpoint=false;
    FOGNativeCombatAuthorityBinder Bind;
    TFunction<TUniquePtr<FOGNativeCombatExtensionState>()> CreateState;
    // Historical v2 positional decoding is a migration adapter, never a
    // dependency on the presence of that character's authored content.
    TFunction<bool(FArchive&,uint32,FOGTurnBattle&,FString&)> DecodeLegacyV2;
    // Hooks apply effects belonging to this admitted family to any valid target.
    // Order across families is stable; no hook is a separate battle executor.
    FName BarrierReceiptKey;
    TFunction<bool(FOGTurnBattle&,const FOGEntityId&,FOGLargeNumber&,FOGLargeNumber&,FString&)> ModifyIncomingDamage;
    TFunction<void(const FOGTurnBattle&,const FOGEntityId&,FOGLargeNumber&)> ModifyIncomingHealing;
    TFunction<void(const FOGTurnBattle&,const FOGEntityId&,FOGCombatStats&)> ProjectOffensiveStats;
    TFunction<void(FOGTurnBattle&,const FOGEntityId&)> OnDefeat;
};
struct OFFLINEGAME_API FOGNativeCombatAuthorityRequirement
{
    FName Id;
    int32 Version=1;
};

/** Installed, exact-Version native execution mechanism. Unlike command
 * presentation, this is executable authority. A registered kit alone does
 * not confer execution authority. No content JSON or save may register code.
 * These factories are installed on the game thread before gameplay and are
 * retained for the application's lifetime (except isolated development tests). */
struct OFFLINEGAME_API FOGNativeCombatMechanism
{
    FOGContentId Identity;
    FOGContentId Version;
    FName AuthorityId;
    TFunction<bool(const FOGResolvedSkillSet&,FString&)> ValidateKit;
    // Explicit, stable exclusive ownership of authored Skill IDs (including
    // passives and other native-only action IDs), independent of readiness.
    // Legacy mechanisms without this callback retain their exclusive kit
    // behavior. A composable provider must validate its required native
    // subset and all of its own invariants without resolving itself recursively.
    TFunction<bool(const FOGContentId&)> ClaimsSkill;
    bool Claims(const FOGContentId& Skill) const { return !ClaimsSkill || ClaimsSkill(Skill); }
    TFunction<bool(const FOGCombatUnitState&,const FOGContentId&,FString&)> SupportsAction;
    /** Explicit native reaction admission; ordinary specialized actions are
     * not automatically callable by passive definitions. */
    TFunction<bool(const FOGContentId&)> SupportsReaction;
    TFunction<EOGSpecializedReactionAdmission(const FOGTurnBattle&,const FOGQueuedTriggeredAction&,
        const FOGNativePassiveTrigger&,FOGResolvedCombatAction&,FString&)> PrepareReaction;
    bool AdmitsReaction(const FOGContentId& Skill) const
    { return Claims(Skill) && SupportsReaction && PrepareReaction && SupportsReaction(Skill); }
    TFunction<bool(const FOGTurnBattle&,const FOGResolvedCombatAction&,const FOGCombatUnitState&,FString&)> Preflight;
    TFunction<bool(FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&,FString&)> Execute;
    TFunction<bool(const FOGTurnBattle&,const FOGResolvedCombatAction&,FOGResolvedCombatAction&,bool&,FString&)> ExpandTargets;
    TFunction<void(FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&,int64&)> BeforeSchedule;
    TFunction<void(FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&)> AfterOwnerAction;
    TFunction<void(FOGTurnBattle&,const FOGResolvedCombatAction&,const FOGCombatUnitState&,const FOGCombatUnitState&)> ObserveAction;
    TFunction<bool(const FOGTurnBattle&,const FOGEntityId&,int32&,int32&,int32&)> ReadCommandResources;
    TFunction<bool(const FOGTurnBattle&,const FOGEntityId&,int32&,int32&,int64&)> ReadExactCommandResources;
    /** Optional exact mechanical forecast for specialized native actions. Never
     * run Execute against a preview: canonical callbacks may write real state. */
    TFunction<bool(const FOGTurnBattle&,const FOGResolvedCombatAction&,FOGNativeTacticalAssessment&,FString&)> AssessTactics;
};

class OFFLINEGAME_API FOGNativeCombatMechanisms
{
public:
    static bool RegisterAuthority(FOGNativeCombatAuthority Authority);
    static bool UnregisterAuthority(FName Id);
    static const FOGNativeCombatAuthority* FindAuthority(FName Id);
    /** Lightweight effect dispatch, no source reload or callback binding. */
    static TArray<const FOGNativeCombatAuthority*> ActiveAuthorities(const TArray<FOGCombatUnitState>& Units);
    static bool CollectAuthorities(const TArray<FOGCombatUnitState>& Units,
        TArray<FOGNativeCombatAuthorityRequirement>& Out,FString& Error);
    static bool BindAuthorities(FOGTurnBattle& Battle,IOGWorldStore& Store,const FOGEntityId& Ruler,
        const TArray<FOGNativeCombatAuthorityRequirement>& Required,
        const FOGNativeCombatAuthorityOverrides& Overrides,FString& Error);
    static bool DecodeLegacyCheckpointV2(FArchive& Archive,uint32 Required,FOGTurnBattle& Battle,FString& Error);
    static bool IsBuiltinRecoveryProvider(FName Id);
    static bool IsCompatibleBuiltinRecovery(FName Id,const TArray<FOGNativeCombatAuthorityRequirement>& Required);
    static bool EncodeAuthorities(const TArray<FOGNativeCombatAuthorityRequirement>& Required,FString& Payload,FString& Error);
    static bool DecodeAuthorities(const FString& Payload,TArray<FOGNativeCombatAuthorityRequirement>& Required,FString& Error);
    static bool Register(FOGNativeCombatMechanism Mechanism);
    static bool Unregister(const FOGContentId& Identity,const FOGContentId& Version);
    static const FOGNativeCombatMechanism* Find(const FOGContentId& Identity,const FOGContentId& Version);
    static const FOGNativeCombatMechanism* Find(const FOGCombatUnitState& Unit)
    { return Find(Unit.IdentityId,Unit.SkillSet.CurrentForm); }
    static bool Has(const FOGCombatUnitState& Unit) { return Find(Unit)!=nullptr; }
    static const FOGNativeCombatMechanism* FindForSkill(const FOGContentId& Identity,const FOGContentId& Version,
        const FOGContentId& Skill)
    { const auto* M=Find(Identity,Version); return M && M->Claims(Skill)?M:nullptr; }
    static const FOGNativeCombatMechanism* FindForSkill(const FOGCombatUnitState& Unit,const FOGContentId& Skill)
    { return FindForSkill(Unit.IdentityId,Unit.SkillSet.CurrentForm,Skill); }
    static bool ContainsKit(const FOGResolvedSkillSet& Actual,const FOGResolvedSkillSet& Required);
    static bool MatchesKit(const FOGResolvedSkillSet& Actual,const FOGResolvedSkillSet& Expected);
};
