#include "UI/OGNativeTargetObservation.h"
#include "World/OGStartingRegionPresentation.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Engine/GameInstance.h"
#include "GameFramework/Controller.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGReportPresentation.h"

AOGWorldPrototypeCharacter::FObservationBinding AOGWorldPrototypeCharacter::CaptureObservation() const
{
    FObservationBinding Stamp;
    const auto* GI=GetGameInstance();
    const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Core || !Core->IsCoreReady() || !Session || !Session->IsBoundToStoredRuler()) return Stamp;
    Stamp.ObserverController=GetController();
    Stamp.Observer=Session->BoundRulerId;
    Stamp.Controlled=GetPartySlotEntityForHud(GetControlledPartySlotForHud());
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    if (Battle && Battle->GetState().Status==EOGTurnBattleStatus::Running)
    {
        Stamp.Battle=Battle->GetState().BattleId;
        Stamp.Sequence=Battle->GetLog().GetNextSequence();
    }
    else
    {
        Stamp.LockedBody=GetHardLockedTarget();
        Stamp.WorldTick=Core->GetCanonicalWorldTick();
    }
    return Stamp;
}

void AOGWorldPrototypeCharacter::InvalidateTargetObservations()
{
    PrincipalObservation={}; SecondaryObservation={};
    ++TargetObservationRevision;
}

bool AOGWorldPrototypeCharacter::CanReadObservation(const FObservationBinding& Stamp,
    const FOGEntityId& BattleId) const
{
    if (!Stamp.ObserverController.IsValid() || Stamp.ObserverController.Get()!=GetController() ||
        !IsLocallyControlled() || !Stamp.Observer.IsValid() || Stamp.Battle!=BattleId) return false;
    const auto Now=CaptureObservation();
    if (Now.Observer!=Stamp.Observer || Now.Controlled!=Stamp.Controlled || Now.Battle!=BattleId) return false;
    if (BattleId.IsValid()) return Now.Sequence==Stamp.Sequence && Stamp.Sequence>=0;
    const auto* Body=Stamp.LockedBody.Get();
    return Body && !Body->IsHidden() && Body==Now.LockedBody.Get() && Body->GetWorld()==GetWorld() &&
        Stamp.WorldTick>=0 && Stamp.WorldTick==Now.WorldTick;
}

const TArray<FOGWorldTargetViewModel>* AOGWorldPrototypeCharacter::ObservedSecondariesForHud(
    const FOGEntityId& BattleId) const
{
    return !SecondaryTargetHudProjections.IsEmpty() && CanReadObservation(SecondaryObservation,BattleId)
        ?&SecondaryTargetHudProjections:nullptr;
}

const FOGWorldTargetViewModel* AOGWorldPrototypeCharacter::ObservedTargetForHud(
    const FOGEntityId& BattleId,const FOGEntityId& Subject) const
{
    if (!Subject.IsValid()) return nullptr;
    if (bHasTargetHudProjection && Subject==TargetHudProjection.TargetEntityId &&
        CanReadObservation(PrincipalObservation,BattleId))
    {
        if (!BattleId.IsValid())
        {
            const auto* Body=PrincipalObservation.LockedBody.Get();
            if (!Body) return nullptr;
            const auto* Bound=Body->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
            if (Bound && Bound->GetBoundUnitId().IsValid() && Bound->GetBoundUnitId()!=Subject) return nullptr;
            const auto* Participant=Body->FindComponentByClass<UOGInteractionParticipantComponent>();
            if (Participant && Participant->GetBoundCanonicalEntityId().IsValid() &&
                Participant->GetBoundCanonicalEntityId()!=Subject) return nullptr;
        }
        return &TargetHudProjection;
    }
    const auto* Others=ObservedSecondariesForHud(BattleId);
    if (!Others) return nullptr;
    const FOGWorldTargetViewModel* Match=nullptr;
    for (const auto& Other:*Others)
    {
        if (Other.TargetEntityId!=Subject) continue;
        if (Match) return nullptr;
        Match=&Other;
    }
    return Match;
}

FString FOGNativeTargetObservation::Known(const FOGKnowledgeFactViewModel& Fact)
{
    if (Fact.KnowledgeState!=EOGUiKnowledgeState::Confirmed || !Fact.bExactValueVisible) return {};
    const FString Text=FOGReportPresentation::KnowledgeText(Fact.ValueJson);
    if (Text.Contains(TEXT("{")) || Text.Contains(TEXT("[")) || Text.Contains(TEXT("://"))) return {};
    return Text;
}

FString FOGNativeTargetObservation::Timing(const FOGHudStatusEffectViewModel& Effect)
{
    if (!Effect.EffectId.IsValid() || Effect.Stacks<1 || Effect.RemainingTurns<0) return {};
    return Effect.RemainingTurns>0
        ?FString::Printf(TEXT("×%d · %dT"),Effect.Stacks,Effect.RemainingTurns)
        :FString::Printf(TEXT("×%d"),Effect.Stacks);
}

FString FOGNativeTargetObservation::Status(const FOGHudStatusEffectViewModel& Effect,FString& Detail)
{
    Detail.Reset();
    if (Timing(Effect).IsEmpty()) return {};
    if (!Effect.bPreciseDetailsVisible)
    {
        Detail=TEXT("Precise effects are not known.");
        return TEXT("Observed effect");
    }
    FOGNativeUiLabel Label;
    const bool bLabel=UOGNativeUiContentDefinition::FindLabel(TEXT("effect"),Effect.EffectId,Label);
    FText Resolved;
    if (!Effect.PreciseEffectTextKey.IsEmpty() &&
        FText::FindText(TEXT("OGKnownEffects"),Effect.PreciseEffectTextKey,Resolved) && !Resolved.IsEmpty())
        Detail=Resolved.ToString();
    else if (bLabel) Detail=Label.Description.ToString();
    if (Detail.IsEmpty() || Detail==Effect.PreciseEffectTextKey || Detail==Effect.EffectId.ToString())
        Detail=TEXT("No further description is available.");
    return bLabel?Label.Label.ToString():FString(TEXT("Observed effect"));
}

bool FOGNativeTargetObservation::SameStatus(const FOGHudStatusEffectViewModel& A,
    const FOGHudStatusEffectViewModel& B)
{
    return A.EffectId==B.EffectId && A.Stacks==B.Stacks && A.RemainingTurns==B.RemainingTurns &&
        A.bTapForDetails==B.bTapForDetails && A.bPreciseDetailsVisible==B.bPreciseDetailsVisible &&
        A.PreciseEffectTextKey==B.PreciseEffectTextKey;
}


bool FOGNativeTargetObservation::SameView(const FOGWorldTargetViewModel& A,const FOGWorldTargetViewModel& B)
{
    auto SameFact=[](const FOGKnowledgeFactViewModel& X,const FOGKnowledgeFactViewModel& Y)
    {
        return X.KnowledgeState==Y.KnowledgeState && X.bExactValueVisible==Y.bExactValueVisible &&
            X.SourceEntityId==Y.SourceEntityId && X.SourceEventId==Y.SourceEventId &&
            X.ConfidenceBps==Y.ConfidenceBps && X.ValueJson==Y.ValueJson;
    };
    if (A.TargetEntityId!=B.TargetEntityId || A.bPrincipalTarget!=B.bPrincipalTarget ||
        A.HpDisplay!=B.HpDisplay || !SameFact(A.Phase,B.Phase) || !SameFact(A.ResourceState,B.ResourceState) ||
        A.StatusEffects.Num()!=B.StatusEffects.Num()) return false;
    for (int32 I=0;I<A.StatusEffects.Num();++I)
        if (!SameStatus(A.StatusEffects[I],B.StatusEffects[I])) return false;
    return true;
}
