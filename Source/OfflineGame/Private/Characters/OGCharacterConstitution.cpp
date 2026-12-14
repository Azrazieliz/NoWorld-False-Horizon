#include "Characters/OGCharacterConstitution.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "OGNativeArticulation.h"
#include "World/OGTraversalFramework.h"
#include "World/OGPhysicalItemStack.h"
#include "Events/OGWorldEvent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Rules/OGRuleResolver.h"
#include "Progression/OGCharacterProgressionService.h"
#include "../Progression/OGAdvancementAnatomy.h"
#include "Progression/OGRankService.h"
#include "Progression/OGClassRecognitionService.h"
#include "Progression/OGPersonalWorldSynthesis.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Engine/GameInstance.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectIterator.h"

namespace
{
bool Fail(FString& Error,const TCHAR* Message) { Error=Message; return false; }
bool UniqueNames(const TArray<FName>& Names)
{
    TSet<FName> Seen;
    for (FName Name:Names)
    { if (Name.IsNone() || Seen.Contains(Name)) return false; Seen.Add(Name); }
    return true;
}
bool PartOrder(const TArray<FOGConstitutionPart>& Parts,TArray<int32>& Out,FString& Error)
{
    Out.Reset();
    TMap<FOGContentId,int32> ById;
    TMap<FOGContentId,TArray<int32>> Children;
    for (int32 I=0;I<Parts.Num();++I)
    {
        const auto& P=Parts[I];
        if (!P.PartId.IsValid() || ById.Contains(P.PartId) ||
            (!P.ParentPartId.IsEmpty() && !P.ParentPartId.IsValid()) ||
            (!P.MaterialId.IsEmpty() && !P.MaterialId.IsValid()) ||
            !UniqueNames(P.ProvidedCapabilities))
            return Fail(Error,TEXT("Constitution parts require unique valid identities and authored capabilities."));
        ById.Add(P.PartId,I);
    }
    for (int32 I=0;I<Parts.Num();++I)
    {
        const auto& P=Parts[I];
        if (P.ParentPartId.IsEmpty()) Out.Add(I);
        else if (!ById.Contains(P.ParentPartId) || P.ParentPartId==P.PartId)
            return Fail(Error,TEXT("Constitution part parent does not resolve."));
        else Children.FindOrAdd(P.ParentPartId).Add(I);
    }
    for (int32 Cursor=0;Cursor<Out.Num();++Cursor)
        if (const auto* Next=Children.Find(Parts[Out[Cursor]].PartId)) Out.Append(*Next);
    if (Out.Num()!=Parts.Num()) return Fail(Error,TEXT("Constitution anatomy contains a parent cycle."));
    return true;
}
bool ValidCondition(const FOGConstitutionCondition& C,FString& Error)
{
    const bool Development=C.Kind==EOGConstitutionConditionKind::EquipmentAffinity ||
        C.Kind==EOGConstitutionConditionKind::EquipmentProficiency;
    if (C.MinimumDevelopmentValue<0 || (!C.DevelopmentStageId.IsEmpty() && !C.DevelopmentStageId.IsValid()) ||
        (!Development && (C.MinimumDevelopmentValue!=0 || !C.DevelopmentStageId.IsEmpty())))
        return Fail(Error,TEXT("Equipment development condition requires its authored threshold or stage."));
    const bool Factor=C.Kind==EOGConstitutionConditionKind::Factor;
    for (int32 V:{C.MinimumPurityBps,C.MinimumMaturityBps,C.MinimumCompletenessBps,C.MinimumExpressionBps})
        if (V < -1 || V>10000 || (!Factor && V!=-1))
            return Fail(Error,TEXT("Factor thresholds must be explicit canonical basis points."));
    if (C.MinimumInjuryBps<0 || C.MaximumInjuryBps>10000 ||
        C.MinimumInjuryBps>C.MaximumInjuryBps ||
        (C.Kind!=EOGConstitutionConditionKind::InjurySeverity &&
         (C.MinimumInjuryBps!=0 || C.MaximumInjuryBps!=10000)))
        return Fail(Error,TEXT("Invalid authored injury interval."));
    const bool Entity=C.Kind==EOGConstitutionConditionKind::EntityState;
    const bool Injury=C.Kind==EOGConstitutionConditionKind::InjurySeverity;
    if (Entity ? (C.EntityField.IsNone() || !C.Id.IsEmpty()) :
        (!C.EntityField.IsNone() || !C.ExpectedValue.IsEmpty()))
        return Fail(Error,TEXT("Entity-state selectors must specify only their exact state field."));
    if (Injury ? !C.Id.IsEmpty() : (!Entity && !C.Id.IsValid()))
        return Fail(Error,TEXT("Constitution source predicate requires its exact source identity."));
    const bool Secondary=C.Kind==EOGConstitutionConditionKind::Equipment || C.Kind==EOGConstitutionConditionKind::EquipmentAffinity ||
        C.Kind==EOGConstitutionConditionKind::WorldFantasm || C.Kind==EOGConstitutionConditionKind::RouteNode;
    if ((!C.SecondaryId.IsEmpty() && (!Secondary || !C.SecondaryId.IsValid())) ||
        (C.Kind==EOGConstitutionConditionKind::RouteNode && !C.SecondaryId.IsValid()))
        return Fail(Error,TEXT("Invalid secondary constitution source identity."));
    const bool Stateful=C.Kind==EOGConstitutionConditionKind::Class ||
        C.Kind==EOGConstitutionConditionKind::Skill || C.Kind==EOGConstitutionConditionKind::Form ||
        C.Kind==EOGConstitutionConditionKind::RouteNode;
    if (!Stateful && !C.State.IsNone()) return Fail(Error,TEXT("Unexpected constitution source state."));
    if ((C.Kind==EOGConstitutionConditionKind::Form || C.Kind==EOGConstitutionConditionKind::RouteNode) && C.State.IsNone())
        return Fail(Error,TEXT("A form or route claim must name its actual required state."));
    return true;
}
FOGConstitutionSkillObserver ObserveSkillAt(IOGWorldStore& Store,int64 Tick)
{
    return [&Store,Tick](const FOGEntitySkillRecord& Skill,FName Required,bool& Matched,FString& Error)
    {
        if (Required.IsNone())
        {
            // Possession-only predicates need acquisition, not current expression.
            Matched=Skill.LearnedWorldTick>=0 && Skill.LearnedWorldTick<=Tick;
            return true;
        }
        return FOGCharacterProgressionService(Store).ReadSkillStateAt(Skill,Required,Tick,Matched,Error);
    };
}
bool ConditionMatches(const FOGConstitutionCondition& C,const FOGFoundationCharacterPhysicalProjection& P,
    const FJsonObject& Entity,bool& Out,FString& Error,const FOGConstitutionSkillObserver* SkillObserver,
    TOptional<int64> AsOfWorldTick,const IOGWorldStore* AsOfStore)
{
    bool Match=false;
    switch (C.Kind)
    {
    case EOGConstitutionConditionKind::Identity:
        Match=P.bHasManifestation && P.Manifestation.IdentityId==C.Id; break;
    case EOGConstitutionConditionKind::Version:
        Match=P.bHasManifestation && P.Manifestation.ActiveVersionId==C.Id; break;
    case EOGConstitutionConditionKind::Factor:
        {
            bool bExpressionIndeterminate=false;
            for (const auto& F:P.Factors)
            {
                if (F.FactorId!=C.Id) continue;
                if (AsOfWorldTick.IsSet())
                {
                    const int64 Tick=AsOfWorldTick.GetValue();
                    if (F.AcquiredWorldTick<0)
                        return Fail(Error,TEXT("Canonical Factor has an invalid acquisition clock."));
                    if (F.AcquiredWorldTick>Tick) continue;
                    if (C.MinimumPurityBps>0 || C.MinimumMaturityBps>0 || C.MinimumCompletenessBps>0)
                    {
                        TSharedPtr<FJsonObject> State; FString Clock; int64 Observed=0;
                        if (!F.StateJson.IsEmpty() && (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(F.StateJson),State) || !State))
                            return Fail(Error,TEXT("Factor development lacks a readable observation."));
                        if (State && State->HasField(TEXT("development_observed_world_tick_exact")) &&
                            (!State->TryGetStringField(TEXT("development_observed_world_tick_exact"),Clock) ||
                                !LexTryParseString(Observed,*Clock) || LexToString(Observed)!=Clock || Observed<F.AcquiredWorldTick || Observed>Tick))
                        { bExpressionIndeterminate=true; continue; }
                    }
                    // Emphasis is mutable, unlike possession. A zero minimum
                    // deliberately leaves other owned Factors causally active.
                    if (C.MinimumExpressionBps>0)
                    {
                        if (!AsOfStore)
                            return Fail(Error,TEXT("Scoped Factor emphasis requires its canonical source."));
                        TArray<FOGWorldEvent> Previous;
                        if (!AsOfStore->ListWorldEvents(F.FactorInstanceId,TEXT("factor.expression_changed"),
                                false,1,Previous,Error)) return false;
                        if (!Previous.IsEmpty() && Previous[0].WorldTick>Tick)
                        { bExpressionIndeterminate=true; continue; }
                    }
                }
                if (F.PurityBps<C.MinimumPurityBps || F.MaturityBps<C.MinimumMaturityBps ||
                    F.CompletenessBps<C.MinimumCompletenessBps) continue;
                Match |= F.ExpressionWeightBps>=C.MinimumExpressionBps;
            }
            if (!Match && bExpressionIndeterminate)
                return Fail(Error,TEXT("Current Factor quality or emphasis cannot establish earlier physical capability."));
        }
        break;
    case EOGConstitutionConditionKind::Class:
        if (const auto* Class=P.Classes.FindByPredicate([&](const auto& R){return R.ClassId==C.Id;}))
        {
            if (AsOfWorldTick.IsSet())
            {
                const int64 Tick=AsOfWorldTick.GetValue();
                if (Class->RecognizedWorldTick<0 || Class->UpdatedWorldTick<Class->RecognizedWorldTick)
                    return Fail(Error,TEXT("Canonical Class observation clocks are invalid."));
                if (Class->RecognizedWorldTick>Tick) break;
                // Recognition is durable. A particular current expression,
                // unlike mastery itself, cannot be projected backwards.
                if (!C.State.IsNone() && Class->UpdatedWorldTick>Tick)
                    return Fail(Error,TEXT("Current Class expression cannot establish earlier physical capability."));
            }
            Match=C.State.IsNone() || Class->CurrentExpressionState==C.State;
        }
        break;
    case EOGConstitutionConditionKind::GrandMandate:
        if (!AsOfStore || !AsOfWorldTick.IsSet())
            return Fail(Error,TEXT("Grand mandate affordance requires scoped canonical source evidence."));
        if (!FOGClassRecognitionService::ReadActiveMandateAt(*AsOfStore,C.Id,P.Context.EntityId,
                AsOfWorldTick.GetValue(),Match,Error)) return false;
        break;
    case EOGConstitutionConditionKind::Skill:
        if (const auto* Skill=P.Skills.FindByPredicate([&](const auto& R){return R.SkillId==C.Id;}))
        {
            if (SkillObserver)
            {
                if (!(*SkillObserver)(*Skill,C.State,Match,Error)) return false;
            }
            else Match=C.State.IsNone() || Skill->CurrentState==C.State;
        }
        break;
    case EOGConstitutionConditionKind::Form:
        if (const auto* Form=P.Forms.FindByPredicate([&](const auto& R){return R.FormId==C.Id;}))
        {
            if (AsOfWorldTick.IsSet())
            {
                if (Form->UnlockedWorldTick<0)
                    return Fail(Error,TEXT("Canonical form has an invalid unlock clock."));
                if (Form->UnlockedWorldTick>AsOfWorldTick.GetValue()) break;
                if (!FOGCharacterProgressionService::ValidateCurrentFormAt(
                        *Form,AsOfWorldTick.GetValue(),Error)) return false;
            }
            Match=Form->State==C.State;
        }
        break;
    case EOGConstitutionConditionKind::Equipment:
        for (const auto& R : P.Equipment)
        {
            if (R.bBroken || R.Item.DefinitionId!=C.Id ||
                (!C.SecondaryId.IsEmpty() && R.Binding.SlotId!=C.SecondaryId)) continue;
            bool Available=true;
            // Do not grant a function using current equipment state from
            // after this action. This projection does not reconstruct old gear.
            if (AsOfWorldTick.IsSet() &&
                !FOGPhysicalItemStack::ReadAvailableAt(R.Item,AsOfWorldTick.GetValue(),Available,Error)) return false;
            Match |= Available;
        }
        break;
    case EOGConstitutionConditionKind::EquipmentAffinity:
        for (const auto& Equipped:P.Equipment)
        {
            if (Equipped.bBroken || Equipped.Item.DefinitionId!=C.Id || !Equipped.bHasAffinity ||
                (!C.SecondaryId.IsEmpty() && Equipped.Binding.SlotId!=C.SecondaryId)) continue;
            bool Available=true;
            if (AsOfWorldTick.IsSet())
            {
                if (!FOGPhysicalItemStack::ReadAvailableAt(Equipped.Item,AsOfWorldTick.GetValue(),Available,Error)) return false;
                if (Equipped.Affinity.UpdatedWorldTick>AsOfWorldTick.GetValue())
                    return Fail(Error,TEXT("Equipment affinity cannot establish an earlier constitutional capability."));
            }
            Match|=Available && Equipped.Affinity.AffinityValue>=C.MinimumDevelopmentValue &&
                (C.DevelopmentStageId.IsEmpty() || Equipped.Affinity.MilestoneId==C.DevelopmentStageId);
        }
        break;
    case EOGConstitutionConditionKind::EquipmentProficiency:
        if (const auto* Practice=P.Proficiencies.FindByPredicate([&](const auto& Row){return Row.ProficiencyId==C.Id;}))
        {
            if (AsOfWorldTick.IsSet() && Practice->UpdatedWorldTick>AsOfWorldTick.GetValue())
                return Fail(Error,TEXT("Equipment proficiency cannot establish an earlier constitutional capability."));
            Match=Practice->ProficiencyValue>=C.MinimumDevelopmentValue &&
                (C.DevelopmentStageId.IsEmpty() || Practice->GradeId==C.DevelopmentStageId);
        }
        break;
    case EOGConstitutionConditionKind::EffectiveRank:
        if (P.bHasRank && AsOfWorldTick.IsSet() &&
            !FOGRankService::ValidateObservationTick(P.Rank,AsOfWorldTick.GetValue(),Error)) return false;
        Match=P.bHasRank && P.EffectiveRank.RankId==C.Id; break;
    case EOGConstitutionConditionKind::RouteNode:
        if (const auto* Node=P.Routes.FindByPredicate([&](const auto& R)
            { return R.RouteId==C.Id && R.NodeId==C.SecondaryId; }))
        {
            if (AsOfWorldTick.IsSet())
            {
                const int64 Tick=AsOfWorldTick.GetValue();
                // Retained entry/completion clocks constrain the current
                // route row, but do not reconstruct an older arbitrary state.
                if (!FOGCharacterProgressionService::ValidateCurrentRouteAt(*Node,Tick,Error)) return false;
            }
            Match=Node->State==C.State;
        }
        break;
    case EOGConstitutionConditionKind::Transcendence:
        if (!P.bHasTranscendence) break;
        if (AsOfWorldTick.IsSet())
        {
            if (P.Transcendence.BreakthroughWorldTick<0)
                return Fail(Error,TEXT("Canonical Transcendence has an invalid breakthrough clock."));
            if (P.Transcendence.BreakthroughWorldTick>AsOfWorldTick.GetValue()) break;
        }
        Match=P.Transcendence.GradeId==C.Id; break;
    case EOGConstitutionConditionKind::WorldFantasm:
        if (!P.bHasWorldFantasm || P.WorldFantasm.GradeId!=C.Id) break;
        if (AsOfWorldTick.IsSet())
        {
            const int64 Tick=AsOfWorldTick.GetValue();
            if (P.WorldFantasm.UnlockedWorldTick<0 ||
                P.WorldFantasm.UpdatedWorldTick<P.WorldFantasm.UnlockedWorldTick)
                return Fail(Error,TEXT("Canonical World Fantasm observation clocks are invalid."));
            if (P.WorldFantasm.UnlockedWorldTick>Tick) break;
            // Direct grade persists. Its independently evolving expression
            // profile cannot be assumed to have been the same earlier.
            if (!C.SecondaryId.IsEmpty() && P.WorldFantasm.UpdatedWorldTick>Tick)
                return Fail(Error,TEXT("Current World Fantasm expression cannot establish earlier physical capability."));
        }
        Match=C.SecondaryId.IsEmpty() || P.WorldFantasm.ExpressionProfileId==C.SecondaryId; break;
    case EOGConstitutionConditionKind::WorldManifestation:
        if (!P.bHasWorldManifestation) break;
        if (AsOfWorldTick.IsSet())
        {
            const int64 Tick=AsOfWorldTick.GetValue();
            if (P.WorldManifestation.UnlockedWorldTick<0 ||
                P.WorldManifestation.UpdatedWorldTick<P.WorldManifestation.UnlockedWorldTick)
                return Fail(Error,TEXT("Canonical personal World Manifestation observation clocks are invalid."));
            if (P.WorldManifestation.UnlockedWorldTick>Tick) break;
            if (P.WorldManifestation.UpdatedWorldTick>Tick)
                return Fail(Error,TEXT("Current personal World expression cannot establish earlier physical capability."));
        }
        Match=P.WorldManifestation.ExpressionProfileId==C.Id; break;
    case EOGConstitutionConditionKind::EntityState:
        if (C.EntityField==TEXT("injury_state") && AsOfWorldTick.IsSet() &&
            !FOGFoundationCharacterRuntime::ValidateInjuryObservationTick(Entity,AsOfWorldTick.GetValue(),Error))
            return false;
        if (Entity.HasField(C.EntityField.ToString()))
        {
            FString Value;
            if (!Entity.TryGetStringField(C.EntityField.ToString(),Value))
                return Fail(Error,TEXT("Canonical constitution state field is not its declared string type."));
            Match=Value.Equals(C.ExpectedValue,ESearchCase::CaseSensitive);
        }
        break;
    case EOGConstitutionConditionKind::InjurySeverity:
        {
            if (AsOfWorldTick.IsSet() && !FOGFoundationCharacterRuntime::ValidateInjuryObservationTick(
                    Entity,AsOfWorldTick.GetValue(),Error)) return false;
            double Severity=0;
            if (Entity.HasField(TEXT("injury_severity_bps")) &&
                (!Entity.TryGetNumberField(TEXT("injury_severity_bps"),Severity) ||
                 !FMath::IsFinite(Severity) || Severity<0 || Severity>10000 || FMath::FloorToDouble(Severity)!=Severity))
                return Fail(Error,TEXT("Invalid canonical injury severity."));
            Match=Severity>=C.MinimumInjuryBps && Severity<=C.MaximumInjuryBps;
        }
        break;
    default: return Fail(Error,TEXT("Unknown constitution source predicate."));
    }
    Out=C.bNegate?!Match:Match;
    return true;
}
const FOGConstitutionClaim* Winner(const TArray<const FOGConstitutionClaim*>& Claims)
{
    TArray<FOGRulePriority> Priorities;
    for (const auto* C:Claims) Priorities.Add(C->Priority);
    const int32 Index=FOGRuleResolver::SelectWinningIndex(Priorities);
    return Claims.IsValidIndex(Index)?Claims[Index]:nullptr;
}
UOGGameCoreSubsystem* CurrentCore(const UActorComponent* Component)
{
    auto* Game=Component->GetWorld()?Component->GetWorld()->GetGameInstance():nullptr;
    return Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
}
}
UOGCharacterConstitutionDefinition::UOGCharacterConstitutionDefinition() { System=TEXT("constitution"); }
bool UOGCharacterConstitutionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("constitution") || !BodyPlanId.IsValid() ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !UniqueNames(IntrinsicCapabilities))
        return Fail(Error,TEXT("Constitution requires a sourced body plan and distinct intrinsic capabilities."));
    if (!MovementHull.Validate(Error)) return false;
    TArray<int32> Order;
    if (!PartOrder(Parts,Order,Error)) return false;
    TSet<FOGContentId> PartIds,ClaimIds;
    TSet<FName> NativeTags;
    for (const auto& Part:Parts)
    {
        PartIds.Add(Part.PartId);
        for (const auto& Tag:Part.NativePartTags)
        {
            if (Tag.IsNone() || NativeTags.Contains(Tag))
                return Fail(Error,TEXT("A modular body requires distinct native part identities."));
            NativeTags.Add(Tag);
        }
        TSet<FOGContentId> Slots;
        for (const auto& Slot:Part.SupportedEquipmentSlots)
        {
            if (!Slot.IsValid() || Slots.Contains(Slot))
                return Fail(Error,TEXT("An anatomical support requires distinct authored slots."));
            Slots.Add(Slot);
        }
    }
    for (const auto& Claim:Claims)
    {
        const auto& Id=Claim.Priority.SourceRuleId;
        if (!Id.IsValid() || ClaimIds.Contains(Id))
            return Fail(Error,TEXT("Constitution claims require distinct stable rule identities."));
        ClaimIds.Add(Id);
        if (Claim.Target==EOGConstitutionClaimTarget::Part)
        {
            if (!PartIds.Contains(Claim.PartId) || !Claim.Capability.IsNone() || !Claim.RequiredParts.IsEmpty())
                return Fail(Error,TEXT("An anatomical claim must target one declared part before functional evaluation."));
        }
        else if (Claim.Target==EOGConstitutionClaimTarget::Capability)
        {
            if (Claim.Capability.IsNone() || !Claim.PartId.IsEmpty())
                return Fail(Error,TEXT("A functional claim must target an authored capability."));
        }
        else return Fail(Error,TEXT("Unknown constitution claim target."));
        TSet<FOGContentId> Seen;
        for (const auto& Part:Claim.RequiredParts)
        {
            if (!PartIds.Contains(Part) || Seen.Contains(Part))
                return Fail(Error,TEXT("Functional claim has a missing or repeated required part."));
            Seen.Add(Part);
        }
        for (const auto& Condition:Claim.Conditions) if (!ValidCondition(Condition,Error)) return false;
    }
    return true;
}
bool UOGCharacterConstitutionDefinition::Evaluate(const FOGFoundationCharacterPhysicalProjection& State,
    FOGCharacterConstitutionProjection& Out,FString& Error,const FOGConstitutionSkillObserver* SkillObserver,
    TOptional<int64> AsOfWorldTick,const IOGWorldStore* AsOfStore) const
{
    Out={}; Error.Reset();
    if (!ValidateDefinition(Error)) return false;
    if (!State.Context.EntityId.IsValid() ||
        (State.bHasManifestation && !State.Manifestation.IsLiveLifecycle()))
        return Fail(Error,TEXT("Constitution requires an active canonical individual."));
    TSharedPtr<FJsonObject> Entity;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State.EntityStateJson),Entity) ||
        !Entity || Entity->HasField(TEXT("diagnosticFixture")))
        return Fail(Error,TEXT("Constitution requires actual canonical entity state."));
    TMap<FOGContentId,TArray<const FOGConstitutionClaim*>> PartClaims;
    TArray<const FOGConstitutionClaim*> FunctionClaims;
    for (const auto& Claim:Claims)
    {
        bool Applicable=true;
        for (const auto& Condition:Claim.Conditions)
        {
            bool Matches=false;
            if (!ConditionMatches(Condition,State,*Entity,Matches,Error,SkillObserver,AsOfWorldTick,AsOfStore)) return false;
            Applicable &= Matches;
        }
        if (!Applicable) continue;
        if (Claim.Target==EOGConstitutionClaimTarget::Part) PartClaims.FindOrAdd(Claim.PartId).Add(&Claim);
        else FunctionClaims.Add(&Claim);
    }
    FOGCharacterConstitutionProjection Candidate;
    Candidate.BodyPlanId=BodyPlanId;
    TSet<FOGContentId> Present;
    TSet<FName> Capabilities;
    for (FName Id:IntrinsicCapabilities) Capabilities.Add(Id);
    // A personal World contributes actual earned capabilities to the same body
    // projection. Explicit physical/functional claims below still resolve their
    // authored priority and can disable a capability after injury or sealing.
    if (AsOfStore)
    {
        const int64 Tick=AsOfWorldTick.IsSet()?AsOfWorldTick.GetValue():MAX_int64;
        TMap<FName,FOGDefinitionReference> Earned;
        if (!FOGPersonalWorldSynthesisService::ReadCapabilitySources(*AsOfStore,State.Context.EntityId,Tick,Earned,Error)) return false;
        for (const auto& Entry:Earned)
        { Capabilities.Add(Entry.Key); Candidate.CapabilityCauses.Add(Entry.Key,Entry.Value.Id); }
    }
    TArray<int32> Order;
    if (!PartOrder(Parts,Order,Error)) return false;
    for (int32 I:Order)
    {
        const auto& Part=Parts[I];
        const auto* Options=PartClaims.Find(Part.PartId);
        const auto* Claim=Options?Winner(*Options):nullptr;
        if (Claim) Candidate.PartCauses.Add(Part.PartId,Claim->Priority.SourceRuleId);
        if (!(Claim?Claim->bEnable:Part.bInitiallyPresent) ||
            (!Part.ParentPartId.IsEmpty() && !Present.Contains(Part.ParentPartId))) continue;
        Present.Add(Part.PartId);
        for (FName Id:Part.ProvidedCapabilities) Capabilities.Add(Id);
    }
    for (const auto& Part:Parts)
        if (!Present.Contains(Part.PartId))
            for (const auto& Slot:Part.SupportedEquipmentSlots) Candidate.UnavailableEquipmentSlots.Add(Slot);
    TMap<FName,TArray<const FOGConstitutionClaim*>> ByCapability;
    for (const auto* Claim:FunctionClaims)
    {
        bool Complete=true;
        for (const auto& Part:Claim->RequiredParts) if (!Present.Contains(Part)) { Complete=false; break; }
        if (Complete) ByCapability.FindOrAdd(Claim->Capability).Add(Claim);
    }
    for (const auto& Pair:ByCapability)
        if (const auto* Claim=Winner(Pair.Value))
        {
            Candidate.CapabilityCauses.Add(Pair.Key,Claim->Priority.SourceRuleId);
            if (Claim->bEnable) Capabilities.Add(Pair.Key); else Capabilities.Remove(Pair.Key);
        }
    Candidate.PresentParts=Present.Array(); Candidate.PresentParts.Sort([](const auto& A,const auto& B){return A.Value<B.Value;});
    Candidate.Capabilities=Capabilities.Array(); Candidate.Capabilities.Sort(FNameLexicalLess());
    Out=MoveTemp(Candidate); return true;
}

bool FOGCharacterConstitutionQuery::ResolveCommitted(IOGWorldStore& Store,
    const FOGFoundationCharacterContext& Context,FOGOptionalPackageHost* Host,
    FOGCommittedCharacterConstitution& Out,FString& Error,TOptional<int64> AsOfWorldTick)
{
    return ResolveScoped(Store,Context,Host,Out,Error,false,AsOfWorldTick);
}
bool FOGCharacterConstitutionQuery::ResolveInActionTransaction(IOGWorldStore& Store,
    const FOGFoundationCharacterContext& Context,FOGOptionalPackageHost* Host,
    FOGCommittedCharacterConstitution& Out,FString& Error,TOptional<int64> AsOfWorldTick)
{
    return ResolveScoped(Store,Context,Host,Out,Error,true,AsOfWorldTick);
}
bool FOGCharacterConstitutionQuery::ResolveScoped(IOGWorldStore& Store,
    const FOGFoundationCharacterContext& Context,FOGOptionalPackageHost* Host,
    FOGCommittedCharacterConstitution& Out,FString& Error,bool bActionTransaction,TOptional<int64> AsOfWorldTick)
{
    Out=FOGCommittedCharacterConstitution(); Error.Reset();
    if (AsOfWorldTick.IsSet() && AsOfWorldTick.GetValue()<0)
        return Fail(Error,TEXT("Constitution observation requires a nonnegative canonical World tick."));
    const FOGConstitutionSkillObserver Observer=AsOfWorldTick.IsSet() ?
        ObserveSkillAt(Store,AsOfWorldTick.GetValue()) : FOGConstitutionSkillObserver();
    if (!IsInGameThread() || !Store.IsOpen() || Store.IsWriteTransactionActive()!=bActionTransaction)
        return Fail(Error,TEXT("Constitution requires its authorized canonical read scope on the game thread."));
    auto* Library=UOGDefinitionLibrary::Get();
    if (Library)
    {
        if (bActionTransaction && (!Library->bDiscovered || Library->bDiscovering || Library->bPublishing))
            return Fail(Error,TEXT("Action constitution requires already published definitions."));
        if (!bActionTransaction) Library->EnsureDiscovered();
    }
    const int64 Revision=Library?Library->GetRevision():-1;
    const auto ReadStamp=[&](FOGCanonicalReadStamp& Value){
        return bActionTransaction?Store.TryGetActiveTransactionReadStamp(Value):Store.TryGetCanonicalReadStamp(Value); };
    FOGCanonicalReadStamp Stamp;
    const bool HasStamp=ReadStamp(Stamp);
    if (bActionTransaction && !HasStamp)
        return Fail(Error,TEXT("The canonical store cannot prove the active action transaction."));
    FOGFoundationCharacterPhysicalProjection Physical;
    FOGCommittedCharacterConstitution Candidate;
    if (!FOGFoundationCharacterRuntime(Store).ProjectPhysicalState(Context,Physical,Error)) return false;
    // Publication/readback authenticates the committed receipt. Its cached
    // capabilities are historical evidence only. Always re-evaluate the
    // current definition and actual facts, including changes since that event.
    FOGEntityId RetainedTransition;
    if (!bActionTransaction && !OGAdvancementAnatomy::VerifyRetained(Store,Physical.Context.EntityId,
        Physical.EntityStateJson,AsOfWorldTick.IsSet()?AsOfWorldTick.GetValue():MAX_int64,RetainedTransition,Error)) return false;
    if (AsOfWorldTick.IsSet() && Physical.bHasManifestation &&
        !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Physical.Manifestation,AsOfWorldTick.GetValue(),Error)) return false;
    Candidate.EntityKind=Physical.EntityKind;
    bool SourceAvailable=false;
    if (!UOGSystemBindingComponent::ResolveCanonicalProfile(Store,Physical.Context.EntityId,
        Physical.EntityStateJson,Candidate.ProfileId,Error,&SourceAvailable)) return false;
    if (!SourceAvailable)
        return Fail(Error,TEXT("Exact canonical character composition source is unavailable."));
    if (Candidate.ProfileId.IsValid())
    {
        if (!Library) return Fail(Error,TEXT("Published constitution library is unavailable."));
        TStrongObjectPtr<UOGSystemBindingDefinition> Profile(
            Cast<UOGSystemBindingDefinition>(Library->Resolve(TEXT("binding"),Candidate.ProfileId)));
        if (!Profile.IsValid() || !Profile->ValidateDefinition(Error))
            return Fail(Error,TEXT("Declared canonical composition is unavailable or invalid."));
        auto ProfileLease=Library->AcquireConsumerInternal(TEXT("binding"),Candidate.ProfileId,
            Profile.Get(),Host,Error,false,bActionTransaction);
        if (!ProfileLease) return false;
        Candidate.Consumers.Add(MoveTemp(ProfileLease));
        TArray<FOGSystemBindingEntry> SelectedBindings;
        if (!UOGSystemBindingComponent::ResolveCanonicalBindings(Store,Physical.Context.EntityId,Physical.EntityStateJson,SelectedBindings,Error)) return false;
        for (const auto& Entry:SelectedBindings)
        {
            if (Entry.Definition.System!=TEXT("constitution")) continue;
            if (Candidate.bHasConstitution || !Entry.ReceiverClass ||
                !Entry.ReceiverClass->IsChildOf(UOGCharacterConstitutionReceiver::StaticClass()))
                return Fail(Error,TEXT("Canonical composition has ambiguous or incompatible constitution authority."));
            TStrongObjectPtr<UOGCharacterConstitutionDefinition> Definition(
                Cast<UOGCharacterConstitutionDefinition>(Library->Resolve(TEXT("constitution"),Entry.Definition.Id)));
            if (!Definition.IsValid())
                return Fail(Error,TEXT("Declared canonical constitution is unavailable."));
            auto Lease=Library->AcquireConsumerInternal(TEXT("constitution"),Entry.Definition.Id,
                Definition.Get(),Host,Error,false,bActionTransaction);
            if (!Lease || !Definition->Evaluate(Physical,Candidate.Projection,Error,
                    AsOfWorldTick.IsSet()?&Observer:nullptr,AsOfWorldTick,&Store)) return false;
            Candidate.Consumers.Add(MoveTemp(Lease));
            Candidate.DefinitionId=Entry.Definition.Id; Candidate.bHasConstitution=true;
        }
    }
    if (Candidate.bHasConstitution)
    {
        const int64 Tick=AsOfWorldTick.IsSet()?AsOfWorldTick.GetValue():MAX_int64;
        TMap<FName,FOGDefinitionReference> Earned; TSet<FString> Retained;
        if (!FOGPersonalWorldSynthesisService::ReadCapabilitySources(Store,Physical.Context.EntityId,Tick,Earned,Error)) return false;
        for (const auto& Entry:Earned)
        {
            const auto& Ref=Entry.Value; const FString Key=Ref.System.ToString()+TEXT(":")+Ref.Id.ToString();
            if (Retained.Contains(Key)) continue;
            TStrongObjectPtr<UOGReusableDefinition> Source(Library?Cast<UOGReusableDefinition>(Library->Resolve(Ref.System,Ref.Id)):nullptr);
            if (!Source.IsValid() || !Source->ValidateDefinition(Error))
                return Fail(Error,TEXT("Earned body capabilities require their exact installed higher-order source."));
            auto Lease=Library->AcquireConsumerInternal(Ref.System,Ref.Id,Source.Get(),Host,Error,false,bActionTransaction);
            if (!Lease) return false;
            Candidate.Consumers.Add(MoveTemp(Lease)); Retained.Add(Key);
        }
    }
    FOGCanonicalReadStamp After;
    if (!Store.IsOpen() || Store.IsWriteTransactionActive()!=bActionTransaction ||
        (Library && Library->GetRevision()!=Revision) ||
        (HasStamp && (!ReadStamp(After) || After!=Stamp)))
        return Fail(Error,TEXT("Canonical state or published definitions changed during constitution evaluation."));
    Out=MoveTemp(Candidate); return true;
}

UOGCharacterConstitutionReceiver::UOGCharacterConstitutionReceiver()
{
    AcceptedSystem=TEXT("constitution"); ExclusiveChannels.Add(TEXT("character.constitution"));
}
bool UOGCharacterConstitutionReceiver::PrepareDefinition_Implementation(UDataAsset* Asset,
    const FOGDefinitionBindingContext& Context,FString& Error)
{
    auto* Definition=Cast<UOGCharacterConstitutionDefinition>(Asset);
    auto* Owner=GetOwner(); auto* Runtime=CurrentCore(this);
    auto* Store=Runtime?Runtime->GetWorldStore():nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error) || !Owner ||
        !Runtime || !Runtime->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive())
        return Fail(Error,TEXT("Constitution preparation requires committed canonical state and its authored definition."));
    TArray<UOGTraversalCapabilityComponent*> Components; Owner->GetComponents(Components);
    if (Components.Num()>1 || (Components.Num()==1 && !IsValid(Components[0])))
        return Fail(Error,TEXT("Constitution receiver cannot choose between ambiguous native traversal consumers."));
    FOGFoundationCharacterContext Selected; Selected.EntityId=Context.EntityId;
    FOGFoundationCharacterPhysicalProjection Physical;
    FOGCharacterConstitutionProjection Projection;
    const int64 Tick=Runtime->GetCanonicalWorldTick();
    if (Tick<0) return Fail(Error,TEXT("Native constitution preparation requires a canonical World tick."));
    const auto Observer=ObserveSkillAt(*Store,Tick);
    if (!FOGFoundationCharacterRuntime(*Store).ProjectPhysicalState(Selected,Physical,Error) ||
        Physical.EntityKind!=Context.EntityKind ||
        (Physical.bHasManifestation && !FOGCharacterProgressionService::ValidateCurrentVersionAt(*Store,Physical.Manifestation,Tick,Error)) ||
        !Definition->Evaluate(Physical,Projection,Error,&Observer,TOptional<int64>(Tick),Store)) return false;
    if (!PrepareParts(*Definition,Error)) return false;
    Prepared=Definition; Core=Runtime; bTraversalExpected=Components.Num()==1;
    Traversal=bTraversalExpected?Components[0]:nullptr;
    BoundContext=Context; Cached=MoveTemp(Projection); bHasCache=false; return true;
}
void UOGCharacterConstitutionReceiver::ActivateDefinition_Implementation()
{
    if (!Prepared || !Core.IsValid() || (bTraversalExpected && !Traversal.IsValid())) return;
    // A previous receiver can still own these components while preparing.
    // Snapshot only after the previous binding has restored its own flags.
    for (auto& Part:NativeParts)
    {
        auto* Primitive=Part.Component.Get();
        if (!Primitive || !Primitive->IsRegistered() || !PermittedNativePhysics(Primitive)) return;
        Part.bVisible=Primitive->GetVisibleFlag();
        Part.Collision=ArticulationOwner(Primitive)?ECollisionEnabled::QueryAndPhysics:Primitive->GetCollisionEnabled();
    }
    bActive=!bTraversalExpected || Traversal->AttachConstitution(this);
    FString Error;
    if (bActive && !RefreshProjection(Error))
    { if (Traversal.IsValid()) Traversal->DetachConstitution(this); bActive=false; }
}
bool UOGCharacterConstitutionReceiver::IsConstitutionActive() const
{ return bActive && IsRegistered() &&
    (!bTraversalExpected || (Traversal.IsValid() && Traversal->OwnsConstitution(this))); }
bool UOGCharacterConstitutionReceiver::RefreshProjection(FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !IsConstitutionActive() || !Prepared || Core.Get()!=CurrentCore(this) ||
        !Core.IsValid() || !Core->IsCoreReady())
        return Fail(Error,TEXT("Canonical constitution is not active."));
    auto* Store=Core->GetWorldStore();
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive())
        return Fail(Error,TEXT("Constitution reads require committed canonical state."));
    auto* Library=UOGDefinitionLibrary::Get();
    if (Library) Library->EnsureDiscovered();
    const int64 Revision=Library?Library->GetRevision():-1;
    if (!Library || Revision!=BoundContext.DefinitionLibraryRevision ||
        Library->Resolve(TEXT("constitution"),Prepared->DefinitionId)!=Prepared.Get())
    {
        if (auto* Binding=GetOwner()->FindComponentByClass<UOGSystemBindingComponent>()) Binding->RequestCanonicalRefresh();
        return Fail(Error,TEXT("Constitution definition publication changed; refresh the exact composition."));
    }
    FOGCanonicalReadStamp Stamp;
    const int64 Tick=Core->GetCanonicalWorldTick();
    const bool HasStamp=Store->TryGetCanonicalReadStamp(Stamp);
    if (HasStamp && bHasCache && CachedStore==Store && CachedStamp==Stamp &&
        CachedLibraryRevision==Revision && CachedWorldTick==Tick)
        return PublishParts(Cached,Error);
    bHasCache=false;
    FOGFoundationCharacterContext Selected; Selected.EntityId=BoundContext.EntityId;
    FOGCommittedCharacterConstitution Resolved;
    if (!FOGCharacterConstitutionQuery::ResolveCommitted(*Store,Selected,Core->GetOptionalPackageHost(),Resolved,Error,Tick))
        return false;
    if (!Resolved.bHasConstitution || Resolved.EntityKind!=BoundContext.EntityKind ||
        Resolved.ProfileId!=BoundContext.ProfileId || Resolved.DefinitionId!=Prepared->DefinitionId)
    {
        if (auto* Binding=GetOwner()->FindComponentByClass<UOGSystemBindingComponent>())
            Binding->RequestCanonicalRefresh();
        return Fail(Error,TEXT("Canonical body composition changed; rebind before using its capabilities."));
    }
    Cached=MoveTemp(Resolved.Projection);
    if (!Core.IsValid() || Core->GetWorldStore()!=Store || !Core->IsCoreReady() || Store->IsWriteTransactionActive() ||
        Library->GetRevision()!=Revision || Core->GetCanonicalWorldTick()!=Tick)
        return Fail(Error,TEXT("Canonical constitution changed during projection."));
    FOGCanonicalReadStamp After;
    if (HasStamp && (!Store->TryGetCanonicalReadStamp(After) || After!=Stamp))
        return Fail(Error,TEXT("Canonical state changed during constitution projection."));
    if (!PublishParts(Cached,Error)) return false;
    CachedStore=Store; CachedStamp=Stamp; CachedLibraryRevision=Revision; CachedWorldTick=Tick; bHasCache=HasStamp;
    return true;
}
bool UOGCharacterConstitutionReceiver::ReadProjection(FOGCharacterConstitutionProjection& Out,FString& Error)
{
    Out={};
    if (!RefreshProjection(Error)) return false;
    Out=Cached; return true;
}
bool UOGCharacterConstitutionReceiver::HasProjectedCapability(FName Capability)
{
    FString Error;
    return !Capability.IsNone() && RefreshProjection(Error) && Cached.Capabilities.Contains(Capability);
}
TArray<FName> UOGCharacterConstitutionReceiver::ReadCapabilities()
{
    FString Error;
    return RefreshProjection(Error)?Cached.Capabilities:TArray<FName>();
}
void UOGCharacterConstitutionReceiver::ReleaseDefinition_Implementation()
{
    if (Traversal.IsValid()) Traversal->DetachConstitution(this);
    bActive=false;
    if (bPartsInstalled)
        for (const auto& Part:NativeParts)
            if (auto* Primitive=Part.Component.Get(); Primitive && !Part.bWithheld)
            {
                Primitive->SetVisibility(Part.bVisible,false);
                Primitive->SetCollisionEnabled(Part.Collision);
            }
    NativeParts.Reset(); bPartsInstalled=false;
    bHasCache=false; bTraversalExpected=false; Cached={}; CachedStore=nullptr;
    Prepared=nullptr; Traversal.Reset(); Core.Reset();
}
void UOGCharacterConstitutionReceiver::EndPlay(const EEndPlayReason::Type Reason)
{ ReleaseDefinition(); Super::EndPlay(Reason); }

UOGCharacterAppearanceComponent* UOGCharacterConstitutionReceiver::ArticulationOwner(const UPrimitiveComponent* Part)
{
    if (!IsValid(Part) || !IsValid(Part->GetOwner()) || !Cast<USkeletalMeshComponent>(Part)) return nullptr;
    TArray<UOGCharacterAppearanceComponent*> All;
    Part->GetOwner()->GetComponents(All);
    UOGCharacterAppearanceComponent* Match=nullptr;
    for (auto* Body:All) if (IsValid(Body) && Body->OwnsArticulatedPart(Part))
    {
        if (Match) return nullptr;
        Match=Body;
    }
    return Match;
}

bool UOGCharacterConstitutionReceiver::PermittedNativePhysics(const UPrimitiveComponent* Part)
{
    if (!IsValid(Part) || Part->GetGenerateOverlapEvents()) return false;
    const auto Collision=Part->GetCollisionEnabled();
    if (Collision==ECollisionEnabled::QueryAndPhysics) return ArticulationOwner(Part)!=nullptr;
    return !Part->IsSimulatingPhysics() &&
        (Collision==ECollisionEnabled::NoCollision || Collision==ECollisionEnabled::QueryOnly);
}

bool UOGCharacterConstitutionReceiver::PrepareParts(const UOGCharacterConstitutionDefinition& Definition,FString& Error)
{
    TArray<UPrimitiveComponent*> Primitives;
    GetOwner()->GetComponents(Primitives);
    return ResolveNativeParts(Definition,GetOwner(),Primitives,NativeParts,Error);
}
bool UOGCharacterConstitutionReceiver::ResolveNativeParts(const UOGCharacterConstitutionDefinition& Definition,
    AActor* Owner,const TArray<UPrimitiveComponent*>& Primitives,TArray<FBoundPart>& Out,FString& Error)
{
    Out.Reset();
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed())
        return Fail(Error,TEXT("A modular part requires a live native owner."));
    TSet<UPrimitiveComponent*> Seen;
    for (const auto& Part:Definition.Parts)
        for (const auto& Tag:Part.NativePartTags)
        {
            UPrimitiveComponent* Selected=nullptr;
            for (auto* Primitive:Primitives)
            {
                if (!IsValid(Primitive) || !Primitive->ComponentHasTag(Tag)) continue;
                if (Selected) return Fail(Error,TEXT("A modular part tag matches multiple primitives."));
                Selected=Primitive;
            }
            if (!Selected || !Selected->IsRegistered() || Selected==Owner->GetRootComponent() ||
                Selected->GetOwner()!=Owner || !Selected->GetAttachParent() || Seen.Contains(Selected) ||
                !PermittedNativePhysics(Selected))
                return Fail(Error,TEXT("A modular part requires a dedicated visual, query or admitted articulated component."));
            Seen.Add(Selected);
            auto& Bound=Out.AddDefaulted_GetRef();
            Bound.Component=Selected; Bound.Id=Part.PartId; Bound.Tag=Tag;
        }
    return true;
}

bool UOGCharacterConstitutionReceiver::PrepareDevelopment(IOGWorldStore& Store,const FOGEntityId& Subject,
    const FOGEntityId& Transition,const FOGEntityId& Battle,UOGCharacterConstitutionReceiver* Live,
    const FOGCommittedCharacterConstitution& Before,const FOGCommittedCharacterConstitution& After,
    FJsonObject& Proof,FString& Error)
{
    FOGCanonicalReadStamp Begin,End;
    if (!IsInGameThread() || !Subject.IsValid() || !Transition.IsValid() ||
        !Store.TryGetActiveTransactionReadStamp(Begin) || !Before.bHasConstitution || !After.bHasConstitution ||
        Before.ProfileId!=After.ProfileId || Before.DefinitionId!=After.DefinitionId ||
        Before.EntityKind!=After.EntityKind || Before.Projection.BodyPlanId!=After.Projection.BodyPlanId)
        return Fail(Error,TEXT("A composition replacement needs the reviewed body transition, not a part mutation."));
    Proof.SetStringField(TEXT("transition_id"),Transition.ToString());
    Proof.SetStringField(TEXT("entity_id"),Subject.ToString());
    Proof.SetStringField(TEXT("profile_id"),After.ProfileId.ToString());
    Proof.SetStringField(TEXT("definition_id"),After.DefinitionId.ToString());
    Proof.SetStringField(TEXT("body_plan_id"),After.Projection.BodyPlanId.ToString());
    UOGSystemBindingComponent* Binding=nullptr;
    UOGCharacterConstitutionReceiver* Body=nullptr;
    if (Battle.IsValid())
    {
        auto* Runtime=IsValid(Live)?Live->Core.Get():nullptr;
        if (!Runtime || Runtime->GetWorldStore()!=&Store || !Runtime->GetWorld() ||
            UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(Runtime->GetWorld(),Battle,Subject)!=Live->GetOwner() ||
            !IsValid(Live->GetOwner())) return Fail(Error,TEXT("The encounter no longer owns the reviewed body."));
        TArray<UOGSystemBindingComponent*> Bindings;
        Live->GetOwner()->GetComponents(Bindings);
        for (auto* Candidate:Bindings)
        {
            if (!IsValid(Candidate) || Candidate->CanonicalEntityId!=Subject) continue;
            if (Binding) return Fail(Error,TEXT("The encounter body has conflicting canonical bindings."));
            Binding=Candidate;
        }
        Body=Live;
    }
    else
    {
        // Only a physical delta needs this lookup. Do not iterate actors for
        // ordinary skill, Rank or experience changes with unchanged anatomy.
        for (TObjectIterator<UOGSystemBindingComponent> It;It;++It)
        {
            auto* Candidate=*It;
            if (!IsValid(Candidate) || Candidate->CanonicalEntityId!=Subject ||
                !Candidate->bAutoRefreshEnabled || !Candidate->GetWorld()) continue;
            const auto* Runtime=CurrentCore(Candidate);
            if (!Runtime || Runtime->GetWorldStore()!=&Store) continue;
            if (Binding) return Fail(Error,TEXT("The individual has more than one active World composition."));
            Binding=Candidate;
        }
        if (!Binding)
        {
            Proof.SetStringField(TEXT("schema"),TEXT("noworld.deferred_native_anatomy.v1"));
            Proof.SetBoolField(TEXT("resident"),false);
            return Store.TryGetActiveTransactionReadStamp(End) && Begin==End;
        }
        for (const auto& Receiver:Binding->ActiveReceivers)
            if (auto* Candidate=Cast<UOGCharacterConstitutionReceiver>(Receiver.Get()))
            {
                if (Body) return Fail(Error,TEXT("A physical transition requires one exact constitution receiver."));
                Body=Candidate;
            }
    }
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Subject,Found,Kind,State,Revision,Error)) return false;
    if (!Found || Kind!=Before.EntityKind || !IsValid(Binding) || !IsValid(Body) ||
        Body->BoundContext.EntityId!=Subject || !Binding->OwnsDevelopmentReceiver(*Body,Store,State,Error) ||
        !Body->CanPublishPartTransition(Before,After,Proof) ||
        !Store.TryGetActiveTransactionReadStamp(End) || Begin!=End)
        return Fail(Error,TEXT("The current World body cannot safely retain this change. Its previous state remains in place."));
    Proof.SetStringField(TEXT("binding_generation_exact"),LexToString(Binding->BindingGeneration));
    Proof.SetStringField(TEXT("definition_revision_exact"),LexToString(Binding->BoundLibraryRevision));
    Proof.SetBoolField(TEXT("resident"),true);
    return true;
}

bool UOGCharacterConstitutionReceiver::CanPublishPartTransition(const FOGCommittedCharacterConstitution& Before,
    const FOGCommittedCharacterConstitution& After,FJsonObject& Proof) const
{
    // This is a read of pre-action components inside the owning transaction.
    // It may not read uncommitted state as an ordinary presentation or alter
    // a primitive. Only committed events or the next physical witness publish.
    const auto* Owner=GetOwner();
    const auto* Runtime=Core.Get();
    auto* Library=UOGDefinitionLibrary::Get();
    FString Error;
    if (!IsInGameThread() || !IsValid(Owner) || Owner->IsActorBeingDestroyed() ||
        !IsConstitutionActive() || !Prepared || (!NativeParts.IsEmpty() && !bPartsInstalled) || !BoundContext.EntityId.IsValid() ||
        !Runtime || CurrentCore(this)!=Runtime || !Runtime->IsCoreReady() ||
        !Runtime->GetWorldStore() || !Runtime->GetWorldStore()->IsWriteTransactionActive() ||
        !NativeAssetAuthority || !NativeAssetAuthority->ValidateResidency(Error) ||
        !Library || Library->GetRevision()!=BoundContext.DefinitionLibraryRevision ||
        Library->Resolve(TEXT("constitution"),Prepared->DefinitionId)!=Prepared.Get() ||
        !Before.bHasConstitution || !After.bHasConstitution || BoundDefinition.Get()!=Prepared.Get() ||
        Before.EntityKind!=BoundContext.EntityKind || After.EntityKind!=Before.EntityKind ||
        Before.DefinitionId!=Prepared->DefinitionId || After.DefinitionId!=Before.DefinitionId ||
        Before.ProfileId!=BoundContext.ProfileId || After.ProfileId!=Before.ProfileId ||
        Before.Projection.BodyPlanId!=Prepared->BodyPlanId || After.Projection.BodyPlanId!=Prepared->BodyPlanId ||
        Cached.BodyPlanId!=Before.Projection.BodyPlanId || Cached.PresentParts!=Before.Projection.PresentParts ||
        Cached.Capabilities!=Before.Projection.Capabilities) return false;

    TArray<UPrimitiveComponent*> Primitives;
    Owner->GetComponents(Primitives);
    TArray<TSharedPtr<FJsonValue>> Rows;
    int32 Observed=0;
    for (const auto& Part:Prepared->Parts)
    {
        const bool Present=Before.Projection.PresentParts.Contains(Part.PartId);
        const bool Next=After.Projection.PresentParts.Contains(Part.PartId);
        bool HasMesh=false;
        for (const auto& Tag:Part.NativePartTags)
        {
            const auto* Bound=NativeParts.FindByPredicate([&](const auto& Row){return Row.Id==Part.PartId && Row.Tag==Tag;});
            if (!Bound || Bound->bWithheld) return false;
            const auto* Primitive=Bound->Component.Get();
            if (!Primitive || !Primitive->IsRegistered() || Primitive->GetOwner()!=Owner ||
                !Primitive->ComponentHasTag(Tag) || !Primitive->GetAttachParent() ||
                !PermittedNativePhysics(Primitive) ||
                Primitive->GetVisibleFlag()!=(Present && Bound->bVisible) ||
                Primitive->GetCollisionEnabled()!=(Present?Bound->Collision:ECollisionEnabled::NoCollision) ||
                Primitives.ContainsByPredicate([&](const auto* Candidate)
                    {return IsValid(Candidate) && Candidate!=Primitive && Candidate->ComponentHasTag(Tag);})) return false;
            ++Observed;
            if (Present==Next) continue;
            const auto* Static=Cast<UStaticMeshComponent>(Primitive);
            const auto* Skeletal=Cast<USkeletalMeshComponent>(Primitive);
            const UObject* Mesh=Static?static_cast<const UObject*>(Static->GetStaticMesh()):
                Skeletal?static_cast<const UObject*>(Skeletal->GetSkeletalMeshAsset()):nullptr;
            if ((Static || Skeletal) && !IsValid(Mesh)) return false;
            HasMesh|=Bound->bVisible && IsValid(Mesh);
            if (!Next)
            {
                // A dependent physical child cannot float, keep making
                // contacts, or be silently detached when its support vanishes.
                for (const USceneComponent* Child:Primitive->GetAttachChildren())
                {
                    if (!IsValid(Child)) continue;
                    const auto* Managed=NativeParts.FindByPredicate([&](const auto& Row){return Row.Component.Get()==Child;});
                    if (!Managed || After.Projection.PresentParts.Contains(Managed->Id)) return false;
                }
            }
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("part_id"),Part.PartId.ToString());
            Row->SetStringField(TEXT("native_tag"),Tag.ToString());
            if (IsValid(Mesh)) Row->SetStringField(TEXT("native_asset"),Mesh->GetPathName());
            if (!Primitive->GetAttachSocketName().IsNone())
                Row->SetStringField(TEXT("socket"),Primitive->GetAttachSocketName().ToString());
            Row->SetBoolField(TEXT("present_before"),Present);
            Row->SetBoolField(TEXT("present_after"),Next);
            Row->SetBoolField(TEXT("visible_when_present"),Bound->bVisible);
            Row->SetBoolField(TEXT("queries_when_present"),Bound->Collision==ECollisionEnabled::QueryOnly ||
                Bound->Collision==ECollisionEnabled::QueryAndPhysics);
            if (Bound->Collision==ECollisionEnabled::QueryAndPhysics)
                Row->SetBoolField(TEXT("articulated_when_present"),true);
            Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        if (Present!=Next && !HasMesh) return false;
    }
    if ((Rows.IsEmpty() && Before.Projection.PresentParts!=After.Projection.PresentParts) ||
        Observed!=NativeParts.Num()) return false;
    TArray<TSharedPtr<FJsonValue>> Capabilities;
    for (const auto& Name:After.Projection.Capabilities)
        Capabilities.Add(MakeShared<FJsonValueString>(Name.ToString()));
    Proof.SetArrayField(TEXT("capabilities"),MoveTemp(Capabilities));
    Proof.SetStringField(TEXT("schema"),TEXT("noworld.prepared_native_anatomy.v2"));
    Proof.SetStringField(TEXT("entity_id"),BoundContext.EntityId.ToString());
    Proof.SetStringField(TEXT("definition_id"),Prepared->DefinitionId.ToString());
    Proof.SetStringField(TEXT("body_plan_id"),Prepared->BodyPlanId.ToString());
    Proof.SetArrayField(TEXT("parts"),MoveTemp(Rows));
    return true;
}

bool UOGCharacterConstitutionReceiver::PublishParts(const FOGCharacterConstitutionProjection& Projection,FString& Error)
{
    if (NativeParts.IsEmpty()) return true;
    for (const auto& Bound:NativeParts)
    {
        const auto* Primitive=Bound.Component.Get();
        if (!Primitive || !Primitive->IsRegistered() || Primitive->GetOwner()!=GetOwner() ||
            !Primitive->GetAttachParent() || !Primitive->ComponentHasTag(Bound.Tag) ||
            !PermittedNativePhysics(Primitive))
            return Fail(Error,TEXT("A native modular body has lost an exact part binding."));
    }
    bPartsInstalled=true;
    for (const auto& Bound:NativeParts)
    {
        auto* Primitive=Bound.Component.Get();
        const bool Present=!Bound.bWithheld && Projection.PresentParts.Contains(Bound.Id);
        const auto Collision=Present?Bound.Collision:ECollisionEnabled::NoCollision;
        if (!Present && Bound.Collision==ECollisionEnabled::QueryAndPhysics)
            if (auto* Body=ArticulationOwner(Primitive)) Body->ActiveArticulation->Stop(Primitive);
        if (Primitive->GetCollisionEnabled()!=Collision) Primitive->SetCollisionEnabled(Collision);
        if (Primitive->GetVisibleFlag()!=(Present && Bound.bVisible)) Primitive->SetVisibility(Present && Bound.bVisible,false);
    }
    return true;
}

// Transfer the exact existing tagged constitution bindings to hidden prepared
// components. A new body plan/profile is deliberately not admitted here.
bool UOGCharacterConstitutionReceiver::StageNativePartHandoff(const FOGEntityId& Entity,
    const TSet<UPrimitiveComponent*>& Retiring,
    const TMap<UPrimitiveComponent*,ECollisionEnabled::Type>& Candidates,
    FNativePartHandoff& Out,FString& Error)
{
    Out={};
    if (!IsInGameThread() || !IsConstitutionActive() || !Prepared || !bPartsInstalled ||
        BoundContext.EntityId!=Entity || !Core.IsValid() || Core.Get()!=CurrentCore(this))
        return Fail(Error,TEXT("Native reconstitution needs the exact active committed constitution."));
    auto* Store=Core->GetWorldStore(); auto* Library=UOGDefinitionLibrary::Get();
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive() || !Library ||
        Library->GetRevision()!=BoundContext.DefinitionLibraryRevision ||
        Library->Resolve(TEXT("constitution"),Prepared->DefinitionId)!=Prepared.Get() ||
        !Store->TryGetCanonicalReadStamp(Out.Stamp))
        return Fail(Error,TEXT("Native reconstitution cannot prove its committed constitution read boundary."));
    Out.Store=Store; Out.LibraryRevision=Library->GetRevision(); Out.WorldTick=Core->GetCanonicalWorldTick();
    FOGFoundationCharacterContext Selected; Selected.EntityId=Entity;
    FOGCommittedCharacterConstitution Resolved;
    if (!FOGCharacterConstitutionQuery::ResolveCommitted(*Store,Selected,Core->GetOptionalPackageHost(),
        Resolved,Error,Out.WorldTick)) return false;
    if (!Resolved.bHasConstitution || Resolved.EntityKind!=BoundContext.EntityKind ||
        Resolved.ProfileId!=BoundContext.ProfileId || Resolved.DefinitionId!=Prepared->DefinitionId)
        return Fail(Error,TEXT("A different constitution requires canonical transition authority before native replacement."));
    Out.Projection=MoveTemp(Resolved.Projection);
    TArray<UPrimitiveComponent*> Primitives; GetOwner()->GetComponents(Primitives);
    TSet<UPrimitiveComponent*> Used;
    for (const auto& Old:NativeParts)
    {
        auto* Previous=Old.Component.Get();
        if (!IsValid(Previous) || !Previous->IsRegistered() || !Previous->ComponentHasTag(Old.Tag))
            return Fail(Error,TEXT("The prior constitution part binding is no longer exact."));
        UPrimitiveComponent* Match=nullptr;
        for (auto* Primitive:Primitives)
        {
            if (!IsValid(Primitive) || Retiring.Contains(Primitive) || !Primitive->ComponentHasTag(Old.Tag)) continue;
            if (Match) return Fail(Error,TEXT("Replacement anatomy tag is ambiguous."));
            Match=Primitive;
        }
        if (!Match || Used.Contains(Match) || Match==GetOwner()->GetRootComponent() ||
            (!Retiring.Contains(Previous) && Match!=Previous) ||
            (Retiring.Contains(Previous) && !Candidates.Contains(Match)))
            return Fail(Error,TEXT("Replacement anatomy cannot resolve the existing canonical part to an exact native component."));
        FBoundPart Next=Old; Next.Component=Match;
        if (const auto* Collision=Candidates.Find(Match))
        {
            if (Match->GetVisibleFlag() || Match->GetCollisionEnabled()!=ECollisionEnabled::NoCollision)
                return Fail(Error,TEXT("A prepared replacement must still be hidden and noncolliding."));
            Next.bVisible=true; Next.Collision=*Collision; Next.bWithheld=false;
        }
        Used.Add(Match); Out.Parts.Add(MoveTemp(Next));
    }
    return ValidateNativePartHandoff(Out,Error);
}
bool UOGCharacterConstitutionReceiver::ValidateNativePartHandoff(const FNativePartHandoff& Handoff,FString& Error) const
{
    auto* Library=UOGDefinitionLibrary::Get();
    FOGCanonicalReadStamp Stamp;
    if (!IsConstitutionActive() || !Prepared || !Core.IsValid() || Core.Get()!=CurrentCore(this) ||
        !Core->IsCoreReady() || !Handoff.Store || Core->GetWorldStore()!=Handoff.Store ||
        !Handoff.Store->IsOpen() || Handoff.Store->IsWriteTransactionActive() ||
        !Handoff.Store->TryGetCanonicalReadStamp(Stamp) || Stamp!=Handoff.Stamp ||
        !Library || Library->GetRevision()!=Handoff.LibraryRevision ||
        Library->Resolve(TEXT("constitution"),Prepared->DefinitionId)!=Prepared.Get() ||
        Core->GetCanonicalWorldTick()!=Handoff.WorldTick || Handoff.Parts.Num()!=NativeParts.Num())
        return Fail(Error,TEXT("The staged native anatomy handoff lost its committed read boundary."));
    for (int32 I=0;I<Handoff.Parts.Num();++I)
    {
        const auto& Part=Handoff.Parts[I]; auto* Primitive=Part.Component.Get();
        if (Part.Id!=NativeParts[I].Id || Part.Tag!=NativeParts[I].Tag ||
            !IsValid(Primitive) || !Primitive->IsRegistered() || Primitive->GetOwner()!=GetOwner() ||
            !Primitive->GetAttachParent() || !Primitive->ComponentHasTag(Part.Tag) ||
            !PermittedNativePhysics(Primitive) ||
            (Part.Collision!=ECollisionEnabled::NoCollision && Part.Collision!=ECollisionEnabled::QueryOnly &&
                !(Part.Collision==ECollisionEnabled::QueryAndPhysics && Cast<USkeletalMeshComponent>(Primitive) &&
                    (Primitive!=NativeParts[I].Component.Get() || ArticulationOwner(Primitive)))) ||
            (Primitive!=NativeParts[I].Component.Get() &&
                (Primitive->GetVisibleFlag() || Primitive->GetCollisionEnabled()!=ECollisionEnabled::NoCollision)))
            return Fail(Error,TEXT("The staged native anatomy binding changed before publication."));
    }
    return true;
}
void UOGCharacterConstitutionReceiver::CommitNativePartHandoff(FNativePartHandoff&& Handoff)
{
    NativeParts=MoveTemp(Handoff.Parts); Cached=MoveTemp(Handoff.Projection);
    CachedStore=Handoff.Store; CachedStamp=Handoff.Stamp; CachedLibraryRevision=Handoff.LibraryRevision;
    CachedWorldTick=Handoff.WorldTick; bHasCache=true; bPartsInstalled=true;
}
bool UOGCharacterConstitutionReceiver::GetNativePartPublication(const UPrimitiveComponent* Component,
    bool& bVisible,ECollisionEnabled::Type& Collision) const
{
    if (!IsConstitutionActive() || !bPartsInstalled || !Component) return false;
    for (const auto& Bound:NativeParts) if (Bound.Component.Get()==Component)
    {
        const bool Present=!Bound.bWithheld && Cached.PresentParts.Contains(Bound.Id);
        bVisible=Present && Bound.bVisible; Collision=Present?Bound.Collision:ECollisionEnabled::NoCollision;
        return true;
    }
    return false;
}
void UOGCharacterConstitutionReceiver::WithholdNativePart(UPrimitiveComponent* Component)
{
    for (auto& Bound:NativeParts) if (Bound.Component.Get()==Component)
        Bound.bWithheld=true;
}
