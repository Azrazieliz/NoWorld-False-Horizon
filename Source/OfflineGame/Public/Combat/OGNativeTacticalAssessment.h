#pragma once
#include "CoreMinimal.h"
#include "Combat/OGPlayerTurnTactics.h"
#include "Math/OGLargeNumber.h"

/** Read-only current-state consequences. These are decision evidence, never
 * authoritative damage, guessed probabilities or replacement combat state. */
struct OFFLINEGAME_API FOGNativeTacticalFraction
{
    FOGLargeNumber Amount;
    FOGLargeNumber Capacity=FOGLargeNumber::FromInt64(1);
    bool Consider(const FOGLargeNumber& Candidate,const FOGLargeNumber& Denominator);
    static int32 Compare(const FOGNativeTacticalFraction& A,const FOGNativeTacticalFraction& B);
};
struct OFFLINEGAME_API FOGNativeTacticalAssessment
{
    bool bHasMechanicalEvidence=false;
    bool bHasUnresolvedMechanics=false;
    int32 AlliesSavedFromObservedThreat=0;
    int32 CurrentlyLethalTargets=0;
    int32 RevivedAllies=0;
    int32 UsefulStatusChanges=0;
    int32 UsefulRecipients=0;
    FOGNativeTacticalFraction UsefulDamage;
    FOGNativeTacticalFraction UsefulHealing;
    FOGNativeTacticalFraction UsefulProtection;
    FOGNativeTacticalFraction FriendlyDamageRisk;
    FOGNativeTacticalFraction ResourceCost;
    FOGNativeTacticalFraction HpCost;
    int64 RecoveryDelay=0;
    /** Existing quick presets order evidence; no invented numeric utility weights. */
    static int32 Compare(const FOGNativeTacticalAssessment& A,const FOGNativeTacticalAssessment& B,EOGPlayerTurnPreset Preset);
};
