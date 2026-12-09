#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"

class FOGTurnBattle;
class IOGWorldStore;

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
    // Hooks apply effects belonging to this admitted family to any valid target.
    // Order across families is stable; no hook is a separate battle executor.
    FName BarrierReceiptKey;
    TFunction<void(FOGTurnBattle&,const FOGEntityId&,FOGLargeNumber&,FOGLargeNumber&)> ModifyIncomingDamage;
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
    TFunction<bool(const FOGCombatUnitState&,const FOGContentId&,FString&)> SupportsAction;
    TFunction<bool(const FOGTurnBattle&,const FOGResolvedCombatAction&,const FOGCombatUnitState&,FString&)> Preflight;
    TFunction<bool(FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&,FString&)> Execute;
    TFunction<bool(const FOGTurnBattle&,const FOGResolvedCombatAction&,FOGResolvedCombatAction&,bool&,FString&)> ExpandTargets;
    TFunction<void(FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&,int64&)> BeforeSchedule;
    TFunction<void(FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&)> AfterOwnerAction;
    TFunction<void(FOGTurnBattle&,const FOGResolvedCombatAction&,const FOGCombatUnitState&,const FOGCombatUnitState&)> ObserveAction;
    TFunction<bool(const FOGTurnBattle&,const FOGEntityId&,int32&,int32&,int32&)> ReadCommandResources;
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
    static bool MatchesKit(const FOGResolvedSkillSet& Actual,const FOGResolvedSkillSet& Expected);
};
