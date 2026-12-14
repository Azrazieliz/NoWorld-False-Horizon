#pragma once

#include "Progression/OGCharacterAdvancementService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGClassRecognitionService.h"
#include "Progression/OGRankService.h"
#include "World/OGCharacterWorldStateService.h"
#include "Combat/OGCombatVitalityService.h"
#include "../Combat/OGCombatPersonalExperience.h"
#include "../World/OGSovereigntyJson.h"

namespace OGAdvancement
{
using namespace OGSovereigntyJson;
inline bool IsSkillOnlyAdvancement(const UOGCharacterAdvancementDefinition& Rule)
{
    return Rule.Effects.IsEmpty() && !Rule.Operations.IsEmpty() &&
        !Rule.Operations.ContainsByPredicate([](const auto& Op)
        {return Op.Kind!=EOGCharacterAdvancementOperation::Skill && Op.Kind!=EOGCharacterAdvancementOperation::SkillInvention;});
}
inline bool SupportsLiveDevelopment(const UOGCharacterAdvancementDefinition& Rule)
{
    if (!Rule.bAllowLiveDevelopment || !Rule.Effects.IsEmpty() || Rule.Operations.IsEmpty()) return false;
    using E=EOGCharacterAdvancementOperation;
    for (const auto& Op:Rule.Operations)
        switch (Op.Kind)
        {
        case E::Factor: case E::Class: case E::RankDevelopment: case E::RankBreakthrough:
        case E::EffectiveRank: case E::RestoreEffectiveRank: case E::Route: case E::Form:
        case E::Constitution: break;
        case E::Recovery:
            // A positive same-life recovery can be admitted only by the actual
            // owning encounter boundary. Resurrection still requires a different
            // physical/lifecycle transition contract.
            if (Op.bPermitResurrection) return false;
            break;
        default: return false;
        }
    return true;
}
inline bool ReadAdvancementBoundary(IOGWorldStore& Store,const UOGCharacterAdvancementDefinition& Rule,
    const FOGEntityId& Subject,int64 Tick,const FOGCharacterKitMutationBoundary& Boundary,
    FOGCharacterKitBoundaryReadiness& Out,FString& Error)
{
    Out={};
    if (IsSkillOnlyAdvancement(Rule) && Boundary) return Boundary(Subject,Tick,Out,Error);
    if (SupportsLiveDevelopment(Rule) && Boundary)
    {
        if (!Boundary(Subject,Tick,Out,Error)) return false;
        if (!Out.bAvailable) return true;
        bool Outside=false;
        if (!FOGCombatVitalityService(Store).IsOutsideCommittedEncounter(Subject,Outside,Error)) return false;
        if (Outside && !Out.BattleId.IsValid()) return true;
        if (Outside || !Out.BattleId.IsValid() || !Out.CombatReceiptId.IsValid() || !Out.InspectDevelopment)
        {
            Out.bAvailable=false;
            Out.Reason=TEXT("Live development requires the exact reserved body and its encounter projection.");
        }
        return true;
    }
    if (!FOGCombatVitalityService(Store).IsOutsideCommittedEncounter(Subject,Out.bAvailable,Error)) return false;
    if (!Out.bAvailable)
        Out.Reason=TEXT("This participant belongs to an unsettled canonical encounter; finish or recover it before an independent permanent mutation.");
    return true;
}
inline bool MarkerAlreadyApplied(IOGWorldStore& Store,const UOGCharacterAdvancementDefinition& Rule,
    const FOGEntityId& Subject,const FOGEntityId& Root,bool& Applied,FOGEntityId& Marker,FString& Error)
{
    Marker=StableId(TEXT("character_advancement_application"),Rule.DefinitionId.ToString()+TEXT(":")+
        Subject.ToString()+(Rule.bRepeatable?TEXT(":")+Root.ToString():FString()));
    TSharedPtr<FJsonObject> State;
    return Load(Store,Marker,TEXT("character_advancement_application"),Applied,State,Error);
}
inline bool Mentions(const FOGWorldEvent& Event,const FOGEntityId& Id)
{ return Id.IsValid() && (Event.PrimaryEntity==Id || Event.RelatedEntities.Contains(Id)); }
inline bool ReadSource(IOGWorldStore& Store,const FOGCharacterAdvancementRequest& Request,int64 Tick,
    FOGWorldEvent& Event,TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    bool Found=false;
    if (!Request.SubjectId.IsValid() || !Request.SourceEventId.IsValid() || Tick<0 ||
        !Store.TryReadWorldEvent(Request.SourceEventId,Found,Event,Error)) return false;
    if (!Found || Event.WorldTick<0 || Event.WorldTick>Tick || !Mentions(Event,Request.SubjectId))
    { Error=TEXT("Character development requires an actual canonical source involving this individual at the current chronology."); return false; }
    return Read(Event.PayloadJson,Payload,Error) &&
        FOGCombatPersonalExperience::Verify(Store,Event,Request.SubjectId,Payload,Error);
}
inline bool RootCause(IOGWorldStore& Store,const FOGWorldEvent& Source,int64 Tick,FOGEntityId& Out,FString& Error)
{
    auto Event=Source; TSet<FOGEntityId> Seen;
    for (;;)
    {
        if (Seen.Contains(Event.EventId)) { Error=TEXT("Character development evidence contains a causal cycle."); return false; }
        Seen.Add(Event.EventId);
        TSharedPtr<FJsonObject> Payload;
        if (!Read(Event.PayloadJson,Payload,Error)) return false;
        FOGEntityId Parent;
        if (!Id(Payload,TEXT("root_cause_event_id"),Parent,false) ||
            (!Parent.IsValid() && !Id(Payload,TEXT("source_event_id"),Parent,false)))
        { Error=TEXT("Development source has malformed retained causality."); return false; }
        if (!Parent.IsValid() || Parent==Event.EventId) { Out=Event.EventId; return true; }
        bool Found=false; FOGWorldEvent Previous;
        if (!Event.RelatedEntities.Contains(Parent) || !Store.TryReadWorldEvent(Parent,Found,Previous,Error))
        { if (Error.IsEmpty()) Error=TEXT("Development source does not retain its declared causal parent."); return false; }
        if (!Found || Previous.WorldTick>Event.WorldTick || Previous.WorldTick>Tick)
        { Error=TEXT("Development source claims unavailable or future causal evidence."); return false; }
        Event=MoveTemp(Previous);
    }
}
inline FOGStrategicRuleContext Context(const FOGCharacterAdvancementRequest& R,int64 Tick,
    const TSharedPtr<FJsonObject>& Payload,FOGOptionalPackageHost* Host)
{
    FOGStrategicRuleContext C; C.ActorId=R.ActorId; C.SubjectId=R.SubjectId; C.WorldTick=Tick;
    C.PackageHost=Host; C.Facts=Payload; C.Evidence=MakeShared<FJsonObject>();
    C.Bindings=R.Selections; C.Bindings.Add(TEXT("source_event"),R.SourceEventId);
    return C;
}
inline TSharedPtr<FJsonObject> SerializeRequest(const FOGCharacterAdvancementRequest& R)
{
    auto P=MakeShared<FJsonObject>();
    P->SetStringField(TEXT("actor_id"),R.ActorId.ToString()); P->SetStringField(TEXT("subject_id"),R.SubjectId.ToString());
    P->SetStringField(TEXT("definition_id"),R.DefinitionId.ToString()); P->SetStringField(TEXT("source_event_id"),R.SourceEventId.ToString());
    auto Inputs=MakeShared<FJsonObject>(); TArray<FName> Names; R.Selections.GenerateKeyArray(Names);
    Names.Sort([](FName A,FName B){return A.ToString()<B.ToString();});
    for (FName Name:Names) Inputs->SetStringField(Name.ToString(),R.Selections.FindChecked(Name).ToString());
    P->SetObjectField(TEXT("selections"),Inputs);
    auto SkillInputs=MakeShared<FJsonObject>(); Names.Reset(); R.SkillInputs.GenerateKeyArray(Names);
    Names.Sort([](FName A,FName B){return A.ToString()<B.ToString();});
    for (FName Name:Names) SkillInputs->SetStringField(Name.ToString(),R.SkillInputs.FindChecked(Name).ToString());
    P->SetObjectField(TEXT("skill_inputs"),SkillInputs);
    if (!R.SkillInputSequences.IsEmpty())
    {
        auto Sequences=MakeShared<FJsonObject>(); Names.Reset(); R.SkillInputSequences.GenerateKeyArray(Names);
        Names.Sort([](FName A,FName B){return A.ToString()<B.ToString();});
        for (FName Name:Names)
        {
            TArray<TSharedPtr<FJsonValue>> Values;
            for (const auto& Input:R.SkillInputSequences.FindChecked(Name)) Values.Add(MakeShared<FJsonValueString>(Input.ToString()));
            Sequences->SetArrayField(Name.ToString(),Values);
        }
        P->SetObjectField(TEXT("skill_input_sequences"),Sequences);
    }
    return P;
}
inline bool CurrentIndividual(IOGWorldStore& Store,const FOGCharacterAdvancementRequest& R,int64 Tick,
    FName& Kind,FString& Error)
{
    bool Found=false; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(R.SubjectId,Found,Kind,Json,Revision,Error)) return false;
    if (!Found) { Error=TEXT("Development cannot create its own learner or independent Manifestation."); return false; }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(R.SubjectId,Found,Copy,Error)) return false;
    if (Found!=(Kind==TEXT("character_manifestation")) ||
        (Found && (!Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick>Tick)))
    { Error=TEXT("Development requires this individual's live continuing existence."); return false; }
    if (Found && !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;
    if (R.ActorId!=R.SubjectId)
    {
        bool Allowed=Found && Copy.OwningRulerId==R.ActorId;
        if (!Allowed && !FOGCharacterWorldStateService(Store).CanManageIndividual(R.ActorId,R.SubjectId,Tick,
            TEXT("development"),Allowed,Error)) return false;
        if (!Allowed) { Error=TEXT("The requesting actor cannot direct this individual's development."); return false; }
    }
    return true;
}
inline bool DevelopmentObject(const FString& Json,TSharedPtr<FJsonObject>& Out,FString& Error)
{ return Read(Json.IsEmpty()?TEXT("{}"):Json,Out,Error); }
inline bool Practice(const TSharedPtr<FJsonObject>& State,FName Dimension,FOGLargeNumber& Out,FString& Error)
{
    Out=FOGLargeNumber(); const TSharedPtr<FJsonObject>* Values=nullptr;
    if (!State->TryGetObjectField(TEXT("practice"),Values))
    {
        if (!State->HasField(TEXT("practice"))) return true;
        Error=TEXT("Retained skill practice is not an exact dimension map."); return false;
    }
    FString Exact;
    if (!(*Values)->HasField(Dimension.ToString())) return true;
    if (!(*Values)->TryGetStringField(Dimension.ToString(),Exact) || !FOGLargeNumber::TryParseExactString(Exact,Out) || Out.GetSign()<0)
    { Error=TEXT("Retained skill practice has an invalid exact quantity."); return false; }
    return true;
}
inline bool MergeState(const FString& Before,const FString& Patch,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    TSharedPtr<FJsonObject> Changes;
    if (!DevelopmentObject(Before,Out,Error) || !DevelopmentObject(Patch,Changes,Error)) return false;
    for (const auto& Pair:Changes->Values) Out->SetField(Pair.Key,Pair.Value);
    return true;
}
inline void RecordProvenance(const TSharedPtr<FJsonObject>& State,const FOGContentId& Rule,
    const FOGEntityId& Source,const FOGEntityId& ReceiptId,int64 Tick)
{
    auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("definition_id"),Rule.ToString());
    Entry->SetStringField(TEXT("source_event_id"),Source.ToString()); Entry->SetStringField(TEXT("receipt_id"),ReceiptId.ToString());
    PutInteger(Entry,TEXT("world_tick"),Tick);
    TArray<TSharedPtr<FJsonValue>> History; const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
    if (State->TryGetArrayField(TEXT("development_provenance"),Existing)) History=*Existing;
    History.Add(MakeShared<FJsonValueObject>(Entry)); State->SetArrayField(TEXT("development_provenance"),History);
}
inline UOGCharacterAdvancementDefinition* Definition(const FOGContentId& Id,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* D=Library?Cast<UOGCharacterAdvancementDefinition>(Library->Resolve(UOGCharacterAdvancementDefinition::SystemId(),Id)):nullptr;
    if (!D || D->DefinitionId!=Id || !D->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The exact authored character advancement is not installed."); return nullptr; }
    return D;
}
struct FResolvedFactorSource
{
    FOGFactorInstanceRecord Factor;
    int32 DonorCompletenessCostBps=0;
    FOGEntityId DispositionReceipt;
    FName RelationKind;
    TSharedPtr<FJsonObject> Evidence;
};
bool ResolveFactorSources(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGCharacterAdvancementRequest& Request,const FOGWorldEvent& Source,const TSharedPtr<FJsonObject>& Payload,
    const FOGCharacterAdvancementOperation& Operation,bool& Satisfied,
    TArray<FResolvedFactorSource>& Out,FString& Reason,FString& Error);
}
