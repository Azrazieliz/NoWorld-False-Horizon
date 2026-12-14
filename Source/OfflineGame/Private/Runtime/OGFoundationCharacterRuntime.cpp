#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Misc/LexFromString.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGInventoryEquipmentService.h"
#include "Combat/OGCombatVitalityService.h"

#include "Misc/ScopeExit.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGClassRecognitionService.h"
#include "Progression/OGFactorService.h"
#include "Progression/OGGrandConvergenceService.h"
#include "Progression/OGRankService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"

namespace
{
bool ReadObject(const FString& Json, TSharedPtr<FJsonObject>& Out, FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out) || !Out.IsValid())
    { Error = TEXT("Canonical state is not a JSON object; preserving existing state."); return false; }
    return true;
}
FString WriteObject(const TSharedPtr<FJsonObject>& Object)
{
    FString Json;
    FJsonSerializer::Serialize(Object.ToSharedRef(), TJsonWriterFactory<>::Create(&Json));
    return Json;
}
bool Finish(IOGWorldStore& Store, bool bSuccess, FString& Error)
{
    if (bSuccess && Store.CommitTransaction(Error)) return true;
    FString RollbackError;
    Store.RollbackTransaction(RollbackError);
    return false;
}
void AddHistory(const TSharedPtr<FJsonObject>& Object, const FString& Action,
    const FOGEntityId& Event, int64 Tick)
{
    const TArray<TSharedPtr<FJsonValue>>* Previous = nullptr;
    TArray<TSharedPtr<FJsonValue>> History;
    if (Object->TryGetArrayField(TEXT("foundation_changes"), Previous)) History = *Previous;
    TSharedPtr<FJsonObject> Change = MakeShared<FJsonObject>();
    Change->SetStringField(TEXT("action"), Action);
    Change->SetStringField(TEXT("source_event_id"), Event.ToString());
    // Integer ticks are serialized as strings to preserve 64-bit precision.
    Change->SetStringField(TEXT("world_tick"), LexToString(Tick));
    History.Add(MakeShared<FJsonValueObject>(Change));
    Object->SetArrayField(TEXT("foundation_changes"), History);
}
bool FactMatches(const FOGKnowledgeFactRecord& Fact, FName Key,
    const FOGEntityId& Subject, int32 Confidence, FName Belief)
{
    return Fact.FactKey == Key && (!Subject.IsValid() || Fact.SubjectEntityId == Subject) &&
        Fact.ConfidenceBps >= Confidence && (Belief.IsNone() || Fact.BeliefState == Belief);
}
}

bool FOGFoundationCharacterRuntime::Resolve(const FOGFoundationCharacterContext& Context,
    FOGFoundationCharacterContext& Out, int64 Tick, FString& Error,
    bool bRequireActivePhysicalSubject) const
{
    Error.Reset();
    Out = Context;
    if (!Store.IsOpen() || !Context.EntityId.IsValid() || Tick < 0)
    { Error = TEXT("Character context requires an open canonical store, entity and valid world tick."); return false; }
    bool Found = false;
    FName Kind;
    FString State;
    int64 Revision = 0;
    if (!Store.TryReadEntity(Context.EntityId, Found, Kind, State, Revision, Error)) return false;
    if (!Found) { Error = TEXT("Character context references an unknown entity."); return false; }
    FOGCharacterManifestationRecord Manifestation;
    if (Context.ManifestationId.IsValid() && Context.ManifestationId != Context.EntityId)
    { Error = TEXT("Selected Manifestation must be the selected canonical entity."); return false; }
    if (!Store.TryReadCharacterManifestation(Context.EntityId, Found, Manifestation, Error)) return false;
    if ((Context.ManifestationId.IsValid() || Kind == TEXT("character_manifestation")) && !Found)
    { Error = TEXT("Character context references an unknown Manifestation."); return false; }
    if (Found)
    {
        if (Kind != TEXT("character_manifestation") || Manifestation.ManifestationId != Context.EntityId)
        { Error = TEXT("The selected canonical entity does not match its stored Manifestation."); return false; }
        if (bRequireActivePhysicalSubject && (!Manifestation.IsLiveLifecycle() ||
                Manifestation.AcquisitionWorldTick < 0 || Manifestation.AcquisitionWorldTick > Tick))
        { Error = TEXT("Physical changes require a live, already acquired Manifestation."); return false; }
        if (Context.OwnerEntityId.IsValid() && Context.OwnerEntityId != Manifestation.OwningRulerId)
        { Error = TEXT("Selected Manifestation does not belong to this owner."); return false; }
        Out.ManifestationId = Manifestation.ManifestationId;
        Out.OwnerEntityId = Manifestation.OwningRulerId;
    }
    else
    {
        if (Out.OwnerEntityId.IsValid() && Out.OwnerEntityId != Out.EntityId)
        { Error = TEXT("Non-Manifestation context must use its own canonical ownership."); return false; }
        Out.OwnerEntityId = Out.EntityId;
    }
    return true;
}

bool FOGFoundationCharacterRuntime::RequireManifestation(const FOGFoundationCharacterContext& Context,
    int64 Tick, FString& Error) const
{
    FOGFoundationCharacterContext Resolved;
    if (!Resolve(Context, Resolved, Tick, Error)) return false;
    if (!Resolved.ManifestationId.IsValid())
    { Error = TEXT("This command requires a canonical Manifestation."); return false; }
    return true;
}

bool FOGFoundationCharacterRuntime::ProjectPhysicalState(const FOGFoundationCharacterContext& Context,
    FOGFoundationCharacterPhysicalProjection& Out,FString& Error) const
{
    Out=FOGFoundationCharacterPhysicalProjection();
    FOGFoundationCharacterPhysicalProjection P;
    FOGFoundationCharacterContext Canonical=Context;
    bool CopyFound=false; FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Context.EntityId,CopyFound,Copy,Error)) return false;
    if (CopyFound && Context.OwnerEntityId.IsValid() && Context.OwnerEntityId!=Copy.OwningRulerId)
    {
        bool Commandable=false;
        if (!FOGCharacterWorldStateService(Store).CanManageIndividual(Context.OwnerEntityId,Context.EntityId,MAX_int64,NAME_None,Commandable,Error)) return false;
        if (!Commandable) { Error=TEXT("The selected character is outside this Ruler's current contract Authority."); return false; }
        // Projection retains actual ownership for equipment, currencies and
        // provenance; strategic command does not transfer the contract.
        Canonical.OwnerEntityId=Copy.OwningRulerId;
    }
    else if (!CopyFound && Context.OwnerEntityId.IsValid() && Context.OwnerEntityId!=Context.EntityId)
    {
        bool Controlled=false;
        if (!FOGCharacterWorldStateService(Store).CanManageIndividual(Context.OwnerEntityId,Context.EntityId,MAX_int64,NAME_None,Controlled,Error)) return false;
        if (!Controlled) { Error=TEXT("The unique World individual is outside this Ruler's actual contract Authority."); return false; }
        Canonical.OwnerEntityId=Context.EntityId;
    }
    if (!Resolve(Canonical, P.Context, 0, Error)) return false;
    bool Found = false;
    if (!Store.TryReadEntity(P.Context.EntityId, Found, P.EntityKind, P.EntityStateJson, P.EntityRevision, Error)) return false;
    if (!Found) { Error=TEXT("Canonical character entity disappeared during projection."); return false; }
    if (!Store.TryReadCharacterManifestation(P.Context.EntityId, P.bHasManifestation, P.Manifestation, Error) ||
        !Store.TryReadWorldPresence(P.Context.EntityId, P.bHasPresence, P.Presence, Error) ||
        !Store.TryReadEntityRankState(P.Context.EntityId, P.bHasRank, P.Rank, Error) ||
        !FOGRankService(Store).ResolveEffectiveRank(P.Context.EntityId, Found, P.EffectiveRank, Error) ||
        !Store.ListFactorInstancesByOwner(P.Context.EntityId, P.Factors, Error) ||
        !Store.ListEntityClasses(P.Context.EntityId, P.Classes, Error) ||
        !Store.ListEntitySkills(P.Context.EntityId, P.Skills, Error) ||
        !Store.ListEquipmentProficienciesByOwner(P.Context.EntityId, P.Proficiencies, Error) ||
        !Store.TryReadEntityTranscendenceState(P.Context.EntityId,P.bHasTranscendence,P.Transcendence,Error) ||
        !Store.TryReadProtagonistWorldManifestationState(P.Context.EntityId,P.bHasWorldManifestation,P.WorldManifestation,Error)) return false;
    // Both object practice and actual combat use carry causal receipts. Every
    // downstream body, action and equipment query consumes the verified row.
    for (auto& Proficiency:P.Proficiencies)
    {
        FOGEquipmentProficiencyRecord Verified;
        if (!FOGInventoryEquipmentService(Store).ReadVerifiedProficiency(P.Context.EntityId,
            Proficiency.ProficiencyId,Found,Verified,Error) || !Found) return false;
        Proficiency=MoveTemp(Verified);
    }
    if (P.bHasManifestation &&
        (!Store.ListManifestationRouteNodes(P.Context.EntityId,P.Routes,Error) ||
         !Store.ListManifestationForms(P.Context.EntityId,P.Forms,Error) ||
         !Store.TryReadManifestationReinforcement(P.Context.EntityId,P.bHasReinforcement,P.Reinforcement,Error) ||
         !Store.TryReadManifestationWorldFantasmState(P.Context.EntityId,P.bHasWorldFantasm,P.WorldFantasm,Error))) return false;
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(P.Context.EntityId, Bindings, Error)) return false;
    TSet<FOGEntityId> PhysicalItems;
    for (const FOGEquipmentBindingRecord& Binding : Bindings)
    {
        if (Binding.WearerEntityId!=P.Context.EntityId || !Binding.ItemId.IsValid() ||
            PhysicalItems.Contains(Binding.ItemId))
        { Error=TEXT("Canonical equipment has an inconsistent physical binding."); return false; }
        PhysicalItems.Add(Binding.ItemId);
        if (!FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error)) return false;
        FOGFoundationEquippedItemProjection Item;
        Item.Binding = Binding;
        if (!Store.TryReadItemInstance(Binding.ItemId, Found, Item.Item, Error)) return false;
        if (!Found || (Item.Item.OwnerEntityId!=P.Context.EntityId &&
            Item.Item.OwnerEntityId!=P.Context.OwnerEntityId))
        { Error=TEXT("Canonical equipment binding references a missing or foreign item."); return false; }
        if (!Store.ListItemModifiers(Binding.ItemId, Item.Modifiers, Error) ||
            !Store.TryReadItemOwnerAffinity(Binding.ItemId, P.Context.EntityId,
                Item.bHasAffinity, Item.Affinity, Error)) return false;
        FOGItemDurabilityState Durability;
        if (!FOGItemDurabilityState::Read(Item.Item.DurabilityStateJson,Durability,Error)) return false;
        Item.bBroken=!Durability.IsUsable();
        P.Equipment.Add(Item);
    }
    Out=MoveTemp(P); return true;
}

bool FOGFoundationCharacterRuntime::Project(const FOGFoundationCharacterContext& Context,
    FOGFoundationCharacterProjection& Out,FString& Error) const
{
    Out=FOGFoundationCharacterProjection();
    FOGFoundationCharacterProjection P;
    if (!ProjectPhysicalState(Context,P,Error)) return false;
    // Projection has no caller-supplied timestamp. Read the actual stored
    // frontier when the World has a clock; standalone content/diagnostic
    // stores without one retain their latest-committed projection.
    int64 Frontier=MAX_int64,Revision=0; bool HasClock=false; FName ClockKind; FString ClockJson;
    if (!Store.TryReadEntity(FOGCanonicalClockRuntime::ClockEntityId(),HasClock,ClockKind,ClockJson,Revision,Error)) return false;
    if (HasClock)
    {
        TSharedPtr<FJsonObject> Clock; FString ExactTick;
        if (ClockKind!=TEXT("runtime.canonical_clock") || !ReadObject(ClockJson,Clock,Error) ||
            !Clock->TryGetStringField(TEXT("world_tick"),ExactTick) || !LexTryParseString(Frontier,*ExactTick) ||
            Frontier<0 || LexToString(Frontier)!=ExactTick)
        { Error=TEXT("Individual knowledge requires the exact canonical observation boundary."); return false; }
    }
    if (!Store.ListItemInstancesByOwner(P.Context.OwnerEntityId,P.Inventory,Error) ||
        !Store.TryReadManifestationPresentationState(P.Context.EntityId,P.bHasPresentation,P.Presentation,Error) ||
        !Store.TryReadCharacterAdultRuntimeState(P.Context.EntityId,P.bHasAdultContext,P.AdultContext,Error) ||
        !Store.TryReadNpcPromotionState(P.Context.EntityId,P.bHasNpcPromotion,P.NpcPromotion,Error) ||
        !Store.ListKnowledgeFactsByOwner(P.Context.EntityId,P.Knowledge,Error) ||
        !FOGCharacterWorldStateService::ReadAccessibleMemories(Store,P.Context.EntityId,Frontier,P.Memories,Error)) return false;
    TArray<FOGKnowledgeFactRecord> AvailableKnowledge;
    for (const auto& Fact:P.Knowledge)
    {
        bool Visible=Fact.OwnerEntityId==P.Context.EntityId && Fact.BeliefState!=TEXT("unavailable") &&
            Fact.LearnedWorldTick>=0 && Fact.LearnedWorldTick<=Fact.UpdatedWorldTick && Fact.UpdatedWorldTick<=Frontier &&
            (!Fact.bHasEvidenceWorldTick || (Fact.EvidenceWorldTick>=0 && Fact.EvidenceWorldTick<=Fact.UpdatedWorldTick));
        if (Visible && Fact.SourceEventId.IsValid())
        {
            bool FoundSource=false; FOGWorldEvent Source;
            if (!Store.TryReadWorldEvent(Fact.SourceEventId,FoundSource,Source,Error)) return false;
            if (!FoundSource || Source.WorldTick<0 || Source.WorldTick>Frontier) continue;
            bool ExactKnowledge=FoundSource && (Source.EventType==TEXT("knowledge.belief_resolved") ||
                Source.EventType==TEXT("knowledge.assertion_resolved"));
            if (FoundSource && (Source.EventType==TEXT("interaction.action_completed") || Source.EventType==TEXT("ecology.source_surveyed")))
            {
                TSharedPtr<FJsonObject> Proof; if (!ReadObject(Source.PayloadJson,Proof,Error)) return false;
                ExactKnowledge=Proof->HasField(TEXT("knowledge_facts"));
            }
            if (ExactKnowledge && !FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Frontier,Visible,Error)) return false;
        }
        if (Visible) AvailableKnowledge.Add(Fact);
    }
    P.Knowledge=MoveTemp(AvailableKnowledge);
    for (const FOGEntitySkillRecord& Skill : P.Skills)
    {
        TArray<FOGSkillProvenanceRecord> Sources;
        if (!Store.ListSkillProvenance(P.Context.EntityId, Skill.SkillId, Sources, Error)) return false;
        P.SkillProvenance.Append(Sources);
    }
    if (P.bHasManifestation)
    {
        TArray<FOGCharacterConvergenceRecord> History;
        if (!Store.ListCharacterConvergencesByIdentity(P.Manifestation.IdentityId,History,Error)) return false;
        for (const auto& Row:History)
        {
            bool Found=false; FOGCharacterManifestationRecord Result;
            if (!Store.TryReadCharacterManifestation(Row.ResultManifestationId,Found,Result,Error)) return false;
            if (!Found) { Error=TEXT("Convergence history lost its canonical result."); return false; }
            if (Result.OwningRulerId!=P.Context.OwnerEntityId) continue;
            if (Row.ResultManifestationId==P.Context.EntityId) { P.Convergences.Add(Row); continue; }
            TArray<FOGCharacterConvergenceSourceRecord> Sources;
            if (!Store.ListCharacterConvergenceSources(Row.ConvergenceId,Sources,Error)) return false;
            if (Sources.ContainsByPredicate([&](const auto& S){return S.SourceManifestationId==P.Context.EntityId;}))
                P.Convergences.Add(Row);
        }
    }
    if (!P.bHasManifestation)
    {
        TSharedPtr<FJsonObject> EntityState;
        if (!ReadObject(P.EntityStateJson, EntityState, Error)) return false;
        const TSharedPtr<FJsonObject>* Presentation = nullptr;
        if (EntityState->TryGetObjectField(TEXT("foundation_presentation"), Presentation))
        {
            P.bHasPresentation = true;
            P.Presentation.ManifestationId = P.Context.EntityId;
            FString Skin;
            (*Presentation)->TryGetStringField(TEXT("skin_id"), Skin);
            P.Presentation.SelectedSkinId = FOGContentId(Skin);
            (*Presentation)->TryGetStringField(TEXT("outfit_state_json"), P.Presentation.OutfitStateJson);
            (*Presentation)->TryGetStringField(TEXT("variant_state_json"), P.Presentation.PresentationVariantStateJson);
            FString Tick;
            if ((*Presentation)->TryGetStringField(TEXT("updated_world_tick"), Tick))
                LexTryParseString(P.Presentation.UpdatedWorldTick, *Tick);
        }
    }
    Out=MoveTemp(P); return true;
}

bool FOGFoundationCharacterRuntime::ProjectEquipmentFunctions(const FOGFoundationCharacterContext& Context,
    const FOGFoundationEquipmentResolver& Resolver, FOGFoundationEquipmentFunctions& Out, FString& Error) const
{
    Out = FOGFoundationEquipmentFunctions();
    if (!Resolver) { Error = TEXT("Equipment mechanics require an authored resolver."); return false; }
    FOGFoundationCharacterProjection P;
    if (!Project(Context, P, Error)) return false;
    FOGFoundationEquipmentFunctions Result;
    for (const FOGFoundationEquippedItemProjection& Item : P.Equipment)
    {
        if (Item.bBroken) continue;
        FOGFoundationEquipmentFunctions Contribution;
        if (!Resolver(P, Item, Contribution, Error)) return false;
        for (const auto& Pair : Contribution.StatContributions)
        {
            if (Pair.Key.IsNone() || !Pair.Value.HasValidExactEncoding() ||
                Pair.Value.Significand>FOGLargeNumber::MaxSignificand ||
                Pair.Value.Significand<-FOGLargeNumber::MaxSignificand)
            { Error=TEXT("Authored equipment resolver returned invalid stat data."); return false; }
            FOGLargeNumber& Total=Result.StatContributions.FindOrAdd(Pair.Key);
            FOGLargeNumber Sum;
            if (!FOGLargeNumber::TryAccumulate(Total,Pair.Value,Sum))
            { Error=TEXT("Equipment contributions cannot be retained exactly."); return false; }
            Total=MoveTemp(Sum);
        }
        for (const FOGContentId& Function : Contribution.FunctionIds)
        {
            if (!Function.IsValid()) { Error = TEXT("Authored equipment resolver returned invalid function data."); return false; }
            Result.FunctionIds.AddUnique(Function);
        }
    }
    Out = MoveTemp(Result);
    return true;
}

bool FOGFoundationCharacterRuntime::SetRank(const FOGFoundationCharacterContext& C,
    FOGEntityRankStateRecord State, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    State.EntityId = R.EntityId; State.UpdatedWorldTick = Tick;
    return FOGRankService(Store).SetRankState(State, Error);
}
bool FOGFoundationCharacterRuntime::ProjectIntegratedKit(const FOGFoundationCharacterContext& C,
    const FOGFoundationKitResolver& Resolver, FOGResolvedSkillSet& Out, FString& Error) const
{
    Out = FOGResolvedSkillSet();
    if (!Resolver) { Error = TEXT("Integrated skills require an authored kit resolver."); return false; }
    FOGFoundationCharacterProjection P;
    if (!Project(C, P, Error)) return false;
    FOGResolvedSkillSet Kit;
    if (!Resolver(P, Kit, Error)) return false;
    if (Kit.HasDuplicateSkills()) { Error = TEXT("Integrated kit contains duplicate skills."); return false; }
    for (const auto& Skill : Kit.ActiveSkills)
        if (!Skill.IsValid()) { Error = TEXT("Integrated active skill is invalid."); return false; }
    for (const auto& Skill : Kit.PassiveSkills)
        if (!Skill.IsValid()) { Error = TEXT("Integrated passive skill is invalid."); return false; }
    for (const auto& Ultimate:Kit.GetUltimateSkills())
        if (!Ultimate.IsValid()) { Error=TEXT("Integrated Ultimate is invalid."); return false; }
    if ((!Kit.UltimateSkill.IsEmpty() && !Kit.UltimateSkill.IsValid()) ||
        (!Kit.CurrentForm.IsEmpty() && !Kit.CurrentForm.IsValid()))
    { Error = TEXT("Integrated kit form/ultimate identity is invalid."); return false; }
    Out = MoveTemp(Kit);
    return true;
}
bool FOGFoundationCharacterRuntime::SetPresence(const FOGFoundationCharacterContext& C,
    FOGWorldPresenceRecord State, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error, true)) return false;
    State.EntityId = R.EntityId; State.UpdatedWorldTick = Tick;
    return FOGSharedWorldStateService(Store).UpdatePhysicalPresence(State, Error);
}
bool FOGFoundationCharacterRuntime::AcquireFactor(const FOGFoundationCharacterContext& C,
    FOGFactorInstanceRecord State, const TArray<FOGFactorLineageRecord>& Lineage, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    State.OwnerEntityId = R.EntityId; State.AcquiredWorldTick = Tick;
    return FOGFactorService(Store).AcquireFactor(State, Lineage, Error);
}
bool FOGFoundationCharacterRuntime::RecognizeClass(const FOGFoundationCharacterContext& C,
    FOGEntityClassRecord State, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    State.OwnerEntityId = R.EntityId; State.UpdatedWorldTick = Tick;
    if (State.RecognizedWorldTick == 0) State.RecognizedWorldTick = Tick;
    return FOGClassRecognitionService(Store).RecognizeClass(State, Error);
}
bool FOGFoundationCharacterRuntime::SetFactorExpression(const FOGFoundationCharacterContext& C,
    const FOGEntityId& FactorId, int32 Weight, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    bool Found = false;
    FOGFactorInstanceRecord Factor;
    if (!Store.TryReadFactorInstance(FactorId, Found, Factor, Error)) return false;
    if (!Found || Factor.OwnerEntityId != R.EntityId)
    { Error = TEXT("Factor expression requires an owned causal Factor."); return false; }
    return FOGFactorService(Store).SetExpressionWeight(FactorId, Weight, Tick, Error);
}
bool FOGFoundationCharacterRuntime::LearnSkill(const FOGFoundationCharacterContext& C,
    FOGEntitySkillRecord State, TArray<FOGSkillProvenanceRecord> Sources, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    if (State.OwnerEntityId.IsValid() && State.OwnerEntityId != R.EntityId)
    { Error = TEXT("Skill-learning state belongs to another canonical character."); return false; }
    State.OwnerEntityId = R.EntityId;
    TArray<FOGEntitySkillRecord> Existing;
    if (!Store.ListEntitySkills(R.EntityId, Existing, Error)) return false;
    State.LearnedWorldTick = Tick;
    for (const auto& Skill : Existing)
        if (Skill.SkillId == State.SkillId)
        {
            if (Skill.LearnedWorldTick > Tick)
            { Error = TEXT("Skill learning cannot precede its existing canonical acquisition."); return false; }
            State.LearnedWorldTick = Skill.LearnedWorldTick;
        }
    for (auto& Source : Sources)
    {
        if ((Source.OwnerEntityId.IsValid() && Source.OwnerEntityId != R.EntityId) ||
            (Source.SkillId.IsValid() && Source.SkillId != State.SkillId))
        { Error = TEXT("Skill-learning provenance belongs to another character or technique."); return false; }
        Source.OwnerEntityId = R.EntityId; Source.SkillId = State.SkillId; Source.SourceWorldTick = Tick;
    }
    return FOGCharacterProgressionService(Store).LearnSkill(State, Sources, Error);
}
bool FOGFoundationCharacterRuntime::SetRouteNode(const FOGFoundationCharacterContext& C,
    FOGManifestationRouteNodeRecord State, int64 Tick, FString& Error)
{
    if (!RequireManifestation(C, Tick, Error)) return false;
    State.ManifestationId = C.EntityId;
    return FOGCharacterProgressionService(Store).SetRouteNode(State, Tick, Error);
}
bool FOGFoundationCharacterRuntime::SetForm(const FOGFoundationCharacterContext& C,
    FOGManifestationFormRecord State, int64 Tick, FString& Error)
{
    if (!RequireManifestation(C, Tick, Error)) return false;
    State.ManifestationId = C.EntityId;
    TArray<FOGManifestationFormRecord> Existing;
    if (!Store.ListManifestationForms(C.EntityId, Existing, Error)) return false;
    State.UnlockedWorldTick = Tick;
    for (const auto& Form : Existing)
        if (Form.FormId == State.FormId) State.UnlockedWorldTick = Form.UnlockedWorldTick;
    return FOGCharacterProgressionService(Store).UnlockOrUpdateForm(State, Tick, Error);
}
bool FOGFoundationCharacterRuntime::TransitionVersion(const FOGFoundationCharacterContext& C,
    const FOGContentId& Rule,int64 Tick,FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C,R,Tick,Error) || !R.ManifestationId.IsValid())
    { if (Error.IsEmpty()) Error=TEXT("Version transition requires an owned Manifestation."); return false; }
    return FOGCharacterProgressionService(Store,PackageHost).TransitionVersion(R.OwnerEntityId,R.ManifestationId,Rule,Tick,Error);
}
bool FOGFoundationCharacterRuntime::SetReinforcement(const FOGFoundationCharacterContext& C,
    FOGManifestationReinforcementRecord State, int64 Tick, FString& Error)
{
    if (!RequireManifestation(C, Tick, Error)) return false;
    State.ManifestationId = C.EntityId; State.UpdatedWorldTick = Tick;
    return FOGCharacterProgressionService(Store).SetReinforcement(State, Error);
}
bool FOGFoundationCharacterRuntime::Converge(const FOGFoundationCharacterContext& C,
    FOGCharacterManifestationRecord Result, const TArray<FOGEntityId>& Sources,
    const TArray<FOGContentId>& Lineage, const FOGContentId& Rule, int64 Tick,
    const FString& Json, bool Confirm, FOGEntityId& Out, FString& Error)
{
    Out = FOGEntityId();
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    if (!Sources.Contains(R.EntityId)) { Error = TEXT("Convergence must include the selected source."); return false; }
    Result.OwningRulerId = R.OwnerEntityId;
    return FOGGrandConvergenceService(Store,PackageHost).PerformConvergence(Result, Sources, Lineage, Rule,
        Tick, Json, Confirm, Out, Error);
}

bool FOGFoundationCharacterRuntime::AcquireItem(const FOGFoundationCharacterContext& C,
    const FOGContentId& Definition, const FOGContentId& Rank, const FOGContentId& Quality,
    int64 Tick, FOGEntityId& Out, FString& Error)
{
    Out = FOGEntityId();
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    return FOGInventoryEquipmentService(Store).CreateItem(R.OwnerEntityId, Definition, Rank, Quality, Tick, Out, Error);
}
bool FOGFoundationCharacterRuntime::Equip(const FOGFoundationCharacterContext& C,
    const FOGContentId& Slot, const FOGEntityId& ItemId,
    const FOGEquipmentSlotValidator& Validator, FString& Error,TOptional<int64> WorldTick)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, 0, Error)) return false;
    if (!Validator) { Error = TEXT("Equipment compatibility requires authored body/slot rules."); return false; }
    FOGEquipmentSlotValidator Guard = [R, Validator](const FOGEntityId& Wearer,
        const FOGContentId& SlotId, const FOGItemInstanceRecord& Item, FString& E)
    {
        if (Item.OwnerEntityId != R.OwnerEntityId && Item.OwnerEntityId != R.EntityId)
        { E = TEXT("Equipment is not owned by the selected character or its ruler."); return false; }
        FOGItemDurabilityState Durability;
        if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Durability,E)) return false;
        if (!Durability.IsUsable()) { E=TEXT("Broken equipment must be restored before equipping."); return false; }
        return Validator(Wearer, SlotId, Item, E);
    };
    // Validate before modifying any existing bindings.
    bool Found = false;
    FOGItemInstanceRecord Item;
    if (!Store.TryReadItemInstance(ItemId, Found, Item, Error)) return false;
    if (!Found) { Error = TEXT("Equipment references an unknown item."); return false; }
    if (!Guard(R.EntityId, Slot, Item, Error)) return false;
    if (!Store.BeginTransaction(Error)) return false;
    // A generic equip request must not silently detach another wearer's item.
    return Finish(Store, FOGInventoryEquipmentService(Store).EquipItem(R.EntityId, Slot, ItemId, Guard, Error,WorldTick), Error);
}
bool FOGFoundationCharacterRuntime::Unequip(const FOGFoundationCharacterContext& C,
    const FOGContentId& Slot, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, 0, Error)) return false;
    bool Found = false;
    FOGEquipmentBindingRecord Binding;
    if (!Store.TryReadEquipmentBinding(R.EntityId, Slot, Found, Binding, Error)) return false;
    if (!Found) return true;
    FOGEquipmentBindingRecord Exact;
    if (!Store.TryReadEquipmentBindingByItem(Binding.ItemId,Found,Exact,Error)) return false;
    if (!Found || Exact.WearerEntityId!=R.EntityId || Exact.SlotId!=Slot)
    { Error=TEXT("Cannot remove an inconsistent physical binding."); return false; }
    FOGItemInstanceRecord Item;
    if (!Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error)) return false;
    if (!Found) { Error=TEXT("Cannot remove an equipment binding without its actual item."); return false; }
    bool Available=false; FString Reason;
    if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return false;
    if (!Available) { Error=MoveTemp(Reason); return false; }
    return Store.DeleteEquipmentBindingsForItem(Binding.ItemId, Error);
}
bool FOGFoundationCharacterRuntime::SetAffinity(const FOGFoundationCharacterContext& C,
    FOGItemOwnerAffinityRecord State, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    bool Found = false;
    FOGItemInstanceRecord Item;
    if (!Store.TryReadItemInstance(State.ItemId, Found, Item, Error)) return false;
    if (!Found || (Item.OwnerEntityId != R.EntityId && Item.OwnerEntityId != R.OwnerEntityId))
    { Error = TEXT("Affinity command requires an owned item."); return false; }
    State.OwnerEntityId = R.EntityId; State.UpdatedWorldTick = Tick;
    return Store.UpsertItemOwnerAffinity(State, Error);
}
bool FOGFoundationCharacterRuntime::SetProficiency(const FOGFoundationCharacterContext& C,
    FOGEquipmentProficiencyRecord State, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    State.OwnerEntityId = R.EntityId; State.UpdatedWorldTick = Tick;
    return FOGInventoryEquipmentService(Store).SetProficiency(State, Error);
}
bool FOGFoundationCharacterRuntime::ChangeDurability(const FOGFoundationCharacterContext& C,
    const FOGEntityId& ItemId, int32 Amount, bool Restore, const FOGEntityId& Event, int64 Tick, FString& Error,
    const FOGCanonicalReadStamp* CombatAuthority)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    if (Amount <= 0 || Amount > 10000 || !Event.IsValid())
    { Error = TEXT("Equipment durability change requires positive basis points and a source event."); return false; }
    bool Found = false;
    FOGItemInstanceRecord Item;
    if (!Store.TryReadItemInstance(ItemId, Found, Item, Error)) return false;
    if (!Found || (Item.OwnerEntityId != R.EntityId && Item.OwnerEntityId != R.OwnerEntityId))
    { Error = TEXT("Equipment durability change requires an owned item."); return false; }
    if (Restore)
    {
        bool Available=false; FString Reason;
        if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return false;
        if (!Available) { Error=MoveTemp(Reason); return false; }
    }
    bool bAvailable=false;
    if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,bAvailable,Error)) return false;
    if (!bAvailable)
    { Error = TEXT("Equipment condition change cannot precede this item's physical history."); return false; }
    TSharedPtr<FJsonObject> Durability,History;
    FOGItemDurabilityState Condition;
    if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Condition,Error,&Durability) ||
        !ReadObject(Item.HistoryStateJson,History,Error)) return false;
    const int32 Updated=FMath::Clamp(Condition.ConditionBps+(Restore?Amount:-Amount),0,10000);
    const bool bBrokenAfter=Updated==0 || (!Restore && Condition.bBroken);
    Durability->SetNumberField(TEXT("condition_bps"),Updated);
    Durability->SetBoolField(TEXT("broken"),bBrokenAfter);
    AddHistory(History, Restore ? TEXT("restored") : TEXT("damaged"), Event, Tick);
    History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick));
    Item.DurabilityStateJson = WriteObject(Durability);
    Item.HistoryStateJson = WriteObject(History);
    if (CombatAuthority)
    {
        FOGCanonicalReadStamp Current;
        if (!Store.TryGetActiveTransactionReadStamp(Current) || Current!=*CombatAuthority)
        { Error=TEXT("The native durability consequence lost its exact owning transaction observation."); return false; }
    }
    if (!Store.BeginTransaction(Error)) return false;
    FOGCombatVitalityService Vitality(Store); FOGOwnedVitalityTransition Transition;
    if (!CombatAuthority && !Vitality.CaptureEquipmentStatTransition(ItemId,nullptr,Transition,Error,Tick))
        return Finish(Store,false,Error);
    if (!Store.UpsertItemInstance(Item,Tick,Error) ||
        (bBrokenAfter && !Store.DeleteEquipmentBindingsForItem(ItemId,Error)))
        return Finish(Store,false,Error);
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("item_id"),ItemId.ToString());
    Payload->SetStringField(TEXT("source_event_id"),Event.ToString());
    Payload->SetNumberField(TEXT("condition_before_bps"),Condition.ConditionBps);
    Payload->SetNumberField(TEXT("condition_after_bps"),Updated);
    Payload->SetBoolField(TEXT("broken_before"),Condition.bBroken);
    Payload->SetBoolField(TEXT("broken_after"),bBrokenAfter);
    FOGWorldEvent Receipt;
    Receipt.EventId=FOGEntityId::NewId(); Receipt.EventType=TEXT("equipment.durability_changed");
    Receipt.WorldTick=Tick; Receipt.PrimaryEntity=CombatAuthority?R.EntityId:(Transition.Origin?Transition.Entity:ItemId);
    Receipt.RelatedEntities.AddUnique(ItemId); Receipt.RelatedEntities.AddUnique(R.EntityId);
    Receipt.PayloadJson=WriteObject(Payload);
    return Finish(Store,Transition.Origin?
        Vitality.AppendOwnedStatTransitionReceipt(Transition,nullptr,Receipt,Error):
        Store.AppendWorldEvent(Receipt,Error),Error);
}
bool FOGFoundationCharacterRuntime::ChangeDurabilityInOwnedCombat(const FOGFoundationCharacterContext& C,
    const FOGEntityId& ItemId,int32 Amount,bool Restore,const FOGEntityId& Event,int64 Tick,
    const FOGCanonicalReadStamp& Authority,FString& Error)
{
    FOGCanonicalReadStamp Current; FOGCanonicalTransactionFrame Frame;
    if (!IsInGameThread() || Authority.TransactionEpoch==0 || Authority.TransactionDepth<=0 ||
        !Store.IsWriteTransactionActive() || !Store.TryGetActiveTransactionReadStamp(Current) || Current!=Authority ||
        !Store.TryGetActiveTransactionFrame(Frame) || Frame.Depth!=Authority.TransactionDepth)
    { Error=TEXT("Native equipment durability requires the exact Core-owned action transaction."); return false; }
    bool Found=false; FOGEquipmentBindingRecord Binding;
    if (!Store.TryReadEquipmentBindingByItem(ItemId,Found,Binding,Error)) return false;
    if (!Found || Binding.ItemId!=ItemId || Binding.WearerEntityId!=C.EntityId)
    { Error=TEXT("Native equipment durability must affect this actual participant's bound item."); return false; }
    // The accepted native operation reprojects its own candidate and the outer
    // action commits vitality once. This child only writes condition/history.
    const bool Changed=ChangeDurability(C,ItemId,Amount,Restore,Event,Tick,Error,&Authority);
    FOGCanonicalTransactionFrame After;
    if (!Store.TryGetActiveTransactionFrame(After) || After!=Frame)
    { Error=TEXT("Native equipment durability must preserve its owning action transaction."); return false; }
    return Changed;
}
bool FOGFoundationCharacterRuntime::DamageEquipment(const FOGFoundationCharacterContext& C,
    const FOGEntityId& Item, int32 Amount, const FOGEntityId& Event, int64 Tick, FString& Error)
{ return ChangeDurability(C, Item, Amount, false, Event, Tick, Error); }
bool FOGFoundationCharacterRuntime::RestoreEquipment(const FOGFoundationCharacterContext& C,
    const FOGEntityId& Item, int32 Amount, const FOGEntityId& Event, int64 Tick, FString& Error)
{ return ChangeDurability(C, Item, Amount, true, Event, Tick, Error); }
bool FOGFoundationCharacterRuntime::SetPresentation(const FOGFoundationCharacterContext& C,
    FOGManifestationPresentationStateRecord State, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    State.ManifestationId = R.EntityId; State.UpdatedWorldTick = Tick;
    // Outfit layers, damage and skin are presentation data; no Rank/form inference.
    if (R.ManifestationId.IsValid())
        return FOGInventoryEquipmentService(Store).SetPresentationState(State, Error);
    if (!State.SelectedSkinId.IsEmpty() && !State.SelectedSkinId.IsValid())
    { Error = TEXT("Selected skin must be an authored content identity."); return false; }
    TSharedPtr<FJsonObject> Outfit, Variant;
    if (!ReadObject(State.OutfitStateJson, Outfit, Error) ||
        !ReadObject(State.PresentationVariantStateJson, Variant, Error)) return false;
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found = false;
    FName Kind;
    FString Json;
    int64 Revision = 0;
    if (!Store.TryReadEntity(R.EntityId, Found, Kind, Json, Revision, Error)) return false;
    TSharedPtr<FJsonObject> EntityState;
    if (!Found || !ReadObject(Json, EntityState, Error)) return false;
    const TSharedPtr<FJsonObject>* Existing = nullptr;
    if (EntityState->HasField(TEXT("foundation_presentation")) &&
        !EntityState->TryGetObjectField(TEXT("foundation_presentation"), Existing))
    { Error = TEXT("Stored personal presentation is not a canonical object."); return false; }
    if (Existing && (*Existing)->HasField(TEXT("updated_world_tick")))
    {
        FString ExactTick; int64 PriorTick = 0;
        if (!(*Existing)->TryGetStringField(TEXT("updated_world_tick"), ExactTick) ||
            !LexTryParseString(PriorTick, *ExactTick) || ExactTick != LexToString(PriorTick) ||
            PriorTick < 0 || PriorTick > Tick)
        { Error = TEXT("Personal presentation cannot overwrite newer or invalid canonical history."); return false; }
    }
    TSharedPtr<FJsonObject> Presentation = MakeShared<FJsonObject>();
    Presentation->SetStringField(TEXT("skin_id"), State.SelectedSkinId.ToString());
    Presentation->SetStringField(TEXT("outfit_state_json"), State.OutfitStateJson);
    Presentation->SetStringField(TEXT("variant_state_json"), State.PresentationVariantStateJson);
    Presentation->SetStringField(TEXT("updated_world_tick"), LexToString(Tick));
    EntityState->SetObjectField(TEXT("foundation_presentation"), Presentation);
    if (!Store.UpsertEntity(R.EntityId, Kind, Tick, WriteObject(EntityState), Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed = true;
    return true;
}
bool FOGFoundationCharacterRuntime::ValidateInjuryObservationTick(const FJsonObject& State,
    int64 Tick,FString& Error)
{
    if (Tick<0) { Error=TEXT("Injury observation requires a valid World tick."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* History = nullptr;
    if (State.HasField(TEXT("foundation_changes")) &&
        !State.TryGetArrayField(TEXT("foundation_changes"), History))
    { Error = TEXT("Cannot observe injury with unreadable retained character history."); return false; }
    if (History)
        for (const auto& Entry : *History)
        {
            const TSharedPtr<FJsonObject>* Change = nullptr;
            FString Action, ExactTick;
            if (!Entry || !Entry->TryGetObject(Change) || !Change || !*Change ||
                !(*Change)->TryGetStringField(TEXT("action"), Action) ||
                (Action != TEXT("injured") && Action != TEXT("injury_restored"))) continue;
            int64 PriorTick = 0;
            if (!(*Change)->TryGetStringField(TEXT("world_tick"), ExactTick) ||
                !LexTryParseString(PriorTick, *ExactTick) || PriorTick < 0 ||
                LexToString(PriorTick) != ExactTick || PriorTick > Tick)
            { Error = TEXT("Current injury state cannot precede retained injury history or rely on an invalid tick."); return false; }
        }
    return true;
}
bool FOGFoundationCharacterRuntime::SetInjury(const FOGFoundationCharacterContext& C,
    FName Injury, int32 Severity, const FOGEntityId& Event, int64 Tick, FString& Error,bool bOnlyOnStateChange)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error, true)) return false;
    if (Injury.IsNone() || Severity < 0 || Severity > 10000 || !Event.IsValid())
    { Error = TEXT("Injury requires authored state, basis-point severity and source event."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    bool Found = false;
    FName Kind;
    FString Json;
    int64 Revision = 0;
    if (!Store.TryReadEntity(R.EntityId, Found, Kind, Json, Revision, Error)) return false;
    TSharedPtr<FJsonObject> State;
    if (!Found || !ReadObject(Json, State, Error)) return false;
    if (!ValidateInjuryObservationTick(*State,Tick,Error)) return false;
    if (bOnlyOnStateChange)
    {
        FString PreviousState; double PreviousSeverity=0;
        if (State->TryGetStringField(TEXT("injury_state"),PreviousState) &&
            State->HasTypedField<EJson::Number>(TEXT("injury_severity_bps")) &&
            State->TryGetNumberField(TEXT("injury_severity_bps"),PreviousSeverity) &&
            FName(*PreviousState)==Injury && PreviousSeverity==Severity)
        {
            // Validate chronology above even for an idempotent combat
            // operation; its outer writer still retains the actual attempt.
            Committed=Store.CommitTransaction(Error);
            return Committed;
        }
    }
    State->SetStringField(TEXT("injury_state"), Injury.ToString());
    State->SetNumberField(TEXT("injury_severity_bps"), Severity);
    AddHistory(State, Severity == 0 ? TEXT("injury_restored") : TEXT("injured"), Event, Tick);
    if (!Store.UpsertEntity(R.EntityId, Kind, Tick, WriteObject(State), Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed = true;
    return true;
}
bool FOGFoundationCharacterRuntime::RestoreInjury(const FOGFoundationCharacterContext& C,
    const FOGEntityId& Event, int64 Tick, FString& Error)
{ return SetInjury(C, FName(TEXT("restored")), 0, Event, Tick, Error); }

bool FOGFoundationCharacterRuntime::CraftKnown(const FOGFoundationCharacterContext& C,
    const FOGFoundationKnownRecipe& Recipe, int64 Tick, FOGEntityId& Out, FString& Error)
{
    Out = FOGEntityId();
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    if (!Recipe.RecipeId.IsValid() || Recipe.RequiredKnowledgeKey.IsNone() ||
        !Recipe.OutputDefinitionId.IsValid() || Recipe.MinimumConfidenceBps < 0 || Recipe.MinimumConfidenceBps > 10000)
    { Error = TEXT("Known crafting requires a valid authored recipe and knowledge requirement."); return false; }
    TArray<FOGKnowledgeFactRecord> Facts;
    if (!Store.ListKnowledgeFactsByOwner(R.EntityId, Facts, Error)) return false;
    const FOGKnowledgeFactRecord* Evidence = Facts.FindByPredicate([&Recipe](const FOGKnowledgeFactRecord& Fact)
    { return FactMatches(Fact, Recipe.RequiredKnowledgeKey, Recipe.KnowledgeSubjectId,
        Recipe.MinimumConfidenceBps, NAME_None) && Fact.BeliefState != FName(TEXT("refuted")); });
    if (!Evidence) { Error = TEXT("Selected character lacks sufficiently confident recipe knowledge."); return false; }
    TMap<FOGContentId, int64> Costs;
    for (const auto& Cost : Recipe.Costs)
    {
        if (!Cost.ResourceId.IsValid() || Cost.Amount <= 0 || Costs.Contains(Cost.ResourceId))
        { Error = TEXT("Craft recipe costs must be positive and have unique resource IDs."); return false; }
        Costs.Add(Cost.ResourceId, Cost.Amount);
    }
    if (!Store.BeginTransaction(Error)) return false;
    bool Success = true;
    for (const auto& Cost : Costs)
    {
        bool Found = false;
        int64 Balance = 0;
        if (!Store.TryReadResourceBalance(R.OwnerEntityId, Cost.Key, Found, Balance, Error, Tick)) { Success = false; break; }
        if (!Found || Balance < Cost.Value) { Error = TEXT("Insufficient resources for known crafting."); Success = false; break; }
        if (!Store.SetResourceBalance(R.OwnerEntityId, Cost.Key, Balance - Cost.Value, Error, Tick)) { Success = false; break; }
    }
    FOGEntityId Created;
    if (Success) Success = FOGInventoryEquipmentService(Store).CreateItem(R.OwnerEntityId,
        Recipe.OutputDefinitionId, Recipe.OutputRankId, Recipe.OutputQualityId, Tick, Created, Error);
    if (Success)
    {
        bool Found = false;
        FOGItemInstanceRecord Item;
        Success = Store.TryReadItemInstance(Created, Found, Item, Error) && Found;
        if (Success)
        {
            TSharedPtr<FJsonObject> History;
            Success = ReadObject(Item.HistoryStateJson, History, Error);
            if (Success)
            {
                History->SetStringField(TEXT("recipe_id"), Recipe.RecipeId.ToString());
                History->SetStringField(TEXT("crafter_entity_id"), R.EntityId.ToString());
                History->SetStringField(TEXT("knowledge_source_entity_id"), Evidence->SourceEntityId.ToString());
                AddHistory(History, TEXT("crafted_known"), Evidence->SourceEventId, Tick);
                Item.HistoryStateJson = WriteObject(History);
                Success = Store.UpsertItemInstance(Item, Tick, Error);
            }
        }
    }
    if (!Finish(Store, Success, Error)) return false;
    Out = Created;
    return true;
}
bool FOGFoundationCharacterRuntime::PromoteNpc(const FOGFoundationCharacterContext& C,
    const FOGContentId& Tier, const FOGEntityId& Event, const FString& Package, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    return FOGCharacterWorldStateService(Store).PromoteNpc(R.EntityId, Tier, Tick, Event, Package, Error);
}
bool FOGFoundationCharacterRuntime::RecordKnowledge(const FOGFoundationCharacterContext& C,
    FOGKnowledgeFactRecord Fact, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    if ((Fact.bHasEvidenceWorldTick && Fact.EvidenceWorldTick > Tick) ||
        (!Fact.SourceEntityId.IsValid() && !Fact.SourceEventId.IsValid()))
    { Error = TEXT("Knowledge requires received source provenance and nonfuture evidence."); return false; }
    Fact.OwnerEntityId = R.EntityId; Fact.UpdatedWorldTick = Tick;
    bool Found = false;
    FOGKnowledgeFactRecord Previous;
    if (!Store.TryReadKnowledgeFact(R.EntityId, Fact.FactKey, Fact.SubjectEntityId, Found, Previous, Error)) return false;
    Fact.LearnedWorldTick = Found ? Previous.LearnedWorldTick : Tick;
    return FOGCharacterWorldStateService(Store).RecordKnowledge(Fact, Error);
}
bool FOGFoundationCharacterRuntime::RecordMemory(const FOGFoundationCharacterContext& C,
    FOGSemanticMemoryRecord Memory, int64 Tick, FString& Error)
{
    FOGFoundationCharacterContext R;
    if (!Resolve(C, R, Tick, Error)) return false;
    Memory.OwnerEntityId = R.EntityId;
    if (!Memory.MemoryId.IsValid()) Memory.MemoryId = FOGEntityId::NewId();
    return FOGCharacterWorldStateService(Store).RecordSemanticMemory(Memory, Tick, Error);
}

bool FOGFoundationCharacterRuntime::FilterDialogue(const FOGFoundationCharacterContext& C,
    const TArray<FOGFoundationDialogueLine>& Pool, TArray<FOGFoundationDialogueLine>& Eligible,
    FOGFoundationDialogueProjection& Out, FString& Error) const
{
    Eligible.Reset(); Out = FOGFoundationDialogueProjection();
    FOGFoundationCharacterProjection P;
    if (!Project(C, P, Error)) return false;
    TSharedPtr<FJsonObject> State;
    if (!ReadObject(P.EntityStateJson, State, Error)) return false;
    FString Injury;
    State->TryGetStringField(TEXT("injury_state"), Injury);
    TSet<FOGContentId> Seen;
    for (const auto& Line : Pool)
    {
        if (!Line.LineId.IsValid() || Line.Text.IsEmpty() || Seen.Contains(Line.LineId) ||
            Line.MinimumConfidenceBps < 0 || Line.MinimumConfidenceBps > 10000 ||
            Line.MinimumMemorySalienceBps < 0 || Line.MinimumMemorySalienceBps > 10000)
        { Error = TEXT("Dialogue pool requires unique valid IDs, text and confidence bounds."); return false; }
        Seen.Add(Line.LineId);
        if (!Line.RequiredMovementContext.IsNone() &&
            (!P.bHasPresence || P.Presence.MovementContext != Line.RequiredMovementContext)) continue;
        if (Line.RequiredLocationId.IsValid() &&
            (!P.bHasPresence || P.Presence.LocationId != Line.RequiredLocationId)) continue;
        if (!Line.RequiredSimulationTier.IsEmpty() &&
            (!P.bHasNpcPromotion || P.NpcPromotion.SimulationTierId != Line.RequiredSimulationTier)) continue;
        if (!Line.RequiredInjuryState.IsNone() && Line.RequiredInjuryState.ToString() != Injury) continue;
        bool StateMatches = true;
        for (const auto& Requirement : Line.RequiredStateValues)
        {
            FString Value;
            if (!State->TryGetStringField(Requirement.Key.ToString(), Value) || Value != Requirement.Value)
            { StateMatches = false; break; }
        }
        if (!StateMatches) continue;
        if (!Line.RequiredMemoryTypeId.IsEmpty() && !P.Memories.ContainsByPredicate([&Line](const auto& Memory)
            { return Memory.MemoryTypeId == Line.RequiredMemoryTypeId &&
                (!Line.RequiredMemorySubjectId.IsValid() || Memory.SubjectEntityId == Line.RequiredMemorySubjectId) &&
                Memory.SalienceBps >= Line.MinimumMemorySalienceBps; })) continue;
        if (!Line.RequiredKnowledgeKey.IsNone() && !P.Knowledge.ContainsByPredicate([&Line](const FOGKnowledgeFactRecord& Fact)
            { return FactMatches(Fact, Line.RequiredKnowledgeKey, Line.KnowledgeSubjectId,
                Line.MinimumConfidenceBps, Line.RequiredBeliefState); })) continue;
        Eligible.Add(Line);
    }
    Eligible.Sort([](const auto& A, const auto& B) { return A.LineId.ToString() < B.LineId.ToString(); });
    P.Knowledge.Sort([](const auto& A, const auto& B)
    {
        if (A.ConfidenceBps != B.ConfidenceBps) return A.ConfidenceBps > B.ConfidenceBps;
        if (A.UpdatedWorldTick != B.UpdatedWorldTick) return A.UpdatedWorldTick > B.UpdatedWorldTick;
        if (A.FactKey != B.FactKey) return A.FactKey.ToString() < B.FactKey.ToString();
        return A.SubjectEntityId.ToString() < B.SubjectEntityId.ToString();
    });
    P.Memories.Sort([](const auto& A, const auto& B)
    {
        if (A.SalienceBps != B.SalienceBps) return A.SalienceBps > B.SalienceBps;
        return A.MemoryId.ToString() < B.MemoryId.ToString();
    });
    if (P.Knowledge.Num() > 8) P.Knowledge.SetNum(8);
    if (P.Memories.Num() > 8) P.Memories.SetNum(8);
    Out.RetrievedKnowledge = MoveTemp(P.Knowledge);
    Out.RetrievedMemories = MoveTemp(P.Memories);
    return true;
}
bool FOGFoundationCharacterRuntime::SelectDialogue(const FOGFoundationCharacterContext& C,
    const TArray<FOGFoundationDialogueLine>& Pool, uint32 Seed,
    FOGFoundationDialogueProjection& Out, FString& Error) const
{
    TArray<FOGFoundationDialogueLine> Eligible;
    if (!FilterDialogue(C, Pool, Eligible, Out, Error)) return false;
    if (Eligible.IsEmpty())
    {
        // Neutral fallback makes no factual claim or model call.
        Out.Text = TEXT("I have nothing further to add.");
        return true;
    }
    const auto& Line = Eligible[Seed % static_cast<uint32>(Eligible.Num())];
    Out.LineId = Line.LineId; Out.Text = Line.Text;
    return true;
}
bool FOGFoundationCharacterRuntime::SelectGeneratedDialogueLine(const FOGFoundationCharacterContext& C,
    const TArray<FOGFoundationDialogueLine>& Pool, const FOGContentId& Candidate,
    uint32 Seed, FOGFoundationDialogueProjection& Out, FString& Error) const
{
    TArray<FOGFoundationDialogueLine> Eligible;
    if (!FilterDialogue(C, Pool, Eligible, Out, Error)) return false;
    const auto* Line = Eligible.FindByPredicate([&Candidate](const auto& Entry) { return Entry.LineId == Candidate; });
    if (!Line) return SelectDialogue(C, Pool, Seed, Out, Error);
    Out.LineId = Line->LineId; Out.Text = Line->Text; Out.bUsedLocalFallback = false;
    return true;
}
