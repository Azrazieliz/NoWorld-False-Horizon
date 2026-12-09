#include "Runtime/OGGameCoreSubsystem.h"

bool UOGGameCoreSubsystem::BindOwnedLuminousCombatAuthority(
    FOGTurnBattle& Battle,
    const FOGEntityId& RulerId,
    FOGLuminousCanonicalSources TrustedProviders,
    FString& OutError)
{
    if(!bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen())
    {
        OutError=TEXT("Canonical GameCore is unavailable for combat binding.");
        return false;
    }
    return FOGLuminousCanonicalAuthorityBinding::Bind(
        Battle,*WorldStore,RulerId,MoveTemp(TrustedProviders),OutError);
}

bool UOGGameCoreSubsystem::StartOwnedLuminousTurnBattle(
    const FOGTurnBattleState& InitialState,
    TArray<FOGCombatTriggerBinding> RegisteredTriggers,
    FOGCombatConditionEvaluator NativeConditions,
    FOGIdentityExclusivityContext IdentityContext,
    FOGRankSuppressionResolver RankResolver,
    const FOGEntityId& RulerId,
    FOGLuminousCanonicalSources TrustedProviders,
    FString& OutError,FName RecoveryProvider)
{
    FOGNativeCombatAuthorityOverrides Overrides;
    if (TrustedProviders.ReadInstalledIdentity || TrustedProviders.ReadNativeBloodEligibility ||
        TrustedProviders.ReadNativeSoulContinuity || TrustedProviders.ValidateRegisteredEffectContest ||
        TrustedProviders.CheckRegisteredWorldFieldOwnership || !TrustedProviders.FantasmByRegisteredVersion.IsEmpty() ||
        TrustedProviders.WorldNegationGradeId.IsValid() || TrustedProviders.RegisteredBleedFamilyId.IsValid())
        Overrides.Add(FOGLuminousCanonicalAuthorityBinding::AuthorityId(),
            [Sources=MoveTemp(TrustedProviders)](FOGTurnBattle& Battle,IOGWorldStore& Store,
                const FOGEntityId& Ruler,FString& Error)
            { return FOGLuminousCanonicalAuthorityBinding::Bind(Battle,Store,Ruler,Sources,Error); });
    return StartOwnedMechanismEncounter(InitialState,MoveTemp(RegisteredTriggers),MoveTemp(NativeConditions),
        MoveTemp(IdentityContext),MoveTemp(RankResolver),RulerId,MoveTemp(Overrides),OutError,RecoveryProvider);
}
