#include "OGCharacterAdvancementInternal.h"
#include "World/OGStrategicOutcomeScope.h"

using namespace OGAdvancement;

namespace
{
struct FAdvancePlan
{
    UOGCharacterAdvancementDefinition* Rule=nullptr;
    FOGCharacterAdvancementRequest Request;
    TSharedPtr<FJsonObject> Source;
    FOGEntityId Root;
    bool bEncounterDeferred=false;
};
struct FRetainedOpportunity
{
    bool bExists=false,bResolvedRequests=false;
    int64 Attempt=0;
    FOGWorldEvent Source;
    TMap<FOGEntityId,TSharedPtr<FJsonObject>> Pending;
    TMap<FOGEntityId,FOGEntityId> IncompatibleBattle;
};
FOGEntityId OpportunityId(const FOGEntityId& Source)
{ return StableId(TEXT("character_advancement_opportunity"),Source.ToString()); }
bool ReadOpportunity(IOGWorldStore& Store,const FOGEntityId& Source,int64 Tick,
    FRetainedOpportunity& Out,FString& Error)
{
    Out={}; TSharedPtr<FJsonObject> State;
    const auto Record=OpportunityId(Source);
    if (!Load(Store,Record,TEXT("character_advancement_opportunity"),Out.bExists,State,Error)) return false;
    if (!Out.bExists) return true;
    FString Schema,Status; FOGEntityId SavedSource,ReceiptId; int64 Observed=-1;
    const TArray<TSharedPtr<FJsonValue>>* Pending=nullptr;
    if (!State->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.character_advancement_opportunity.v1") ||
        !Id(State,TEXT("source_event_id"),SavedSource) || SavedSource!=Source ||
        !Id(State,TEXT("receipt_id"),ReceiptId) || !Integer(State,TEXT("attempt_ordinal_exact"),Out.Attempt) || Out.Attempt<=0 ||
        !Integer(State,TEXT("observed_world_tick_exact"),Observed,-1) || Observed<0 || Observed>Tick ||
        !State->TryGetStringField(TEXT("state"),Status) || (Status!=TEXT("pending") && Status!=TEXT("resolved")) ||
        !State->TryGetArrayField(TEXT("pending_requests"),Pending))
    { Error=TEXT("Retained character opportunity has lost its actual source, attempt or chronology."); return false; }
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
    TSharedPtr<FJsonObject> Proof;
    if (!Found || Receipt.EventType!=TEXT("character.advancement_opportunity_updated") || Receipt.PrimaryEntity!=Record ||
        Receipt.WorldTick!=Observed || !Receipt.RelatedEntities.Contains(Source) ||
        !Read(Receipt.PayloadJson,Proof,Error) || Write(Proof)!=Write(State))
    { Error=TEXT("Retained character opportunity has no matching immutable observation receipt."); return false; }
    for (const auto& Value:*Pending)
    {
        const auto Row=Value.IsValid() && Value->Type==EJson::Object?Value->AsObject():nullptr;
        FOGEntityId RequestId; const TSharedPtr<FJsonObject>* Request=nullptr;
        if (!Row || !Id(Row,TEXT("request_id"),RequestId) || Out.Pending.Contains(RequestId) ||
            !Row->TryGetObjectField(TEXT("request"),Request))
        { Error=TEXT("Retained character opportunity has an invalid or repeated original request."); return false; }
        if (Row->HasField(TEXT("incompatible_battle_id")))
        {
            FOGEntityId Battle;
            if (!Id(Row,TEXT("incompatible_battle_id"),Battle) || !Battle.IsValid())
            { Error=TEXT("A deferred body change has lost the encounter it could not enter."); return false; }
            Out.IncompatibleBattle.Add(RequestId,Battle);
        }
        Out.Pending.Add(RequestId,*Request);
    }
    if ((Status==TEXT("pending"))!=!Out.Pending.IsEmpty())
    { Error=TEXT("Retained character opportunity state contradicts its unresolved requests."); return false; }
    return true;
}
bool SaveOpportunity(IOGWorldStore& Store,const FOGEntityId& Source,int64 Tick,
    FRetainedOpportunity& Opportunity,FString& Error)
{
    if (!Opportunity.bExists && Opportunity.Pending.IsEmpty()) return true;
    if (!Store.IsWriteTransactionActive() || Opportunity.Attempt==MAX_int64)
    { Error=TEXT("Character opportunity observation requires its canonical transaction and exact attempt ordinal."); return false; }
    const auto Record=OpportunityId(Source); ++Opportunity.Attempt;
    const auto ReceiptId=StableId(TEXT("character_advancement_opportunity_observation"),Source.ToString()+TEXT(":")+LexToString(Opportunity.Attempt));
    auto State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("schema"),TEXT("noworld.character_advancement_opportunity.v1"));
    State->SetStringField(TEXT("source_event_id"),Source.ToString()); State->SetStringField(TEXT("receipt_id"),ReceiptId.ToString());
    State->SetStringField(TEXT("state"),Opportunity.Pending.IsEmpty()?TEXT("resolved"):TEXT("pending"));
    PutInteger(State,TEXT("attempt_ordinal_exact"),Opportunity.Attempt); PutInteger(State,TEXT("observed_world_tick_exact"),Tick);
    TArray<FOGEntityId> Requests; Opportunity.Pending.GetKeys(Requests);
    Requests.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> Pending;
    for (const auto& RequestId:Requests)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("request_id"),RequestId.ToString());
        if (const auto* Battle=Opportunity.IncompatibleBattle.Find(RequestId))
            Row->SetStringField(TEXT("incompatible_battle_id"),Battle->ToString());
        Row->SetObjectField(TEXT("request"),Opportunity.Pending.FindChecked(RequestId)); Pending.Add(MakeShared<FJsonValueObject>(Row));
    }
    State->SetArrayField(TEXT("pending_requests"),Pending);
    return Emit(Store,ReceiptId,TEXT("character.advancement_opportunity_updated"),Record,Tick,State,{Source},Error) &&
        Save(Store,Record,TEXT("character_advancement_opportunity"),Tick,State,Error);
}
bool Definitions(TArray<UOGCharacterAdvancementDefinition*>& Out,FString& Error)
{
    Out.Reset(); auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) { Error=TEXT("Character development needs the published definition library."); return false; }
    TArray<UDataAsset*> Assets; Library->List(UOGCharacterAdvancementDefinition::SystemId(),UOGCharacterAdvancementDefinition::StaticClass(),Assets);
    for (auto* Asset:Assets)
    {
        auto* Rule=Cast<UOGCharacterAdvancementDefinition>(Asset);
        if (!Rule || !Rule->ValidateDefinition(Error)) return false;
        Out.Add(Rule);
    }
    Out.Sort([](const auto& A,const auto& B){return A.DefinitionId.ToString()<B.DefinitionId.ToString();});
    return true;
}
bool Plans(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& SourceId,int64 Tick,
    const FOGCharacterKitMutationBoundary& KitBoundary,TArray<FAdvancePlan>& Out,FRetainedOpportunity& Opportunity,FString& Error)
{
    Out.Reset(); bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(SourceId,Found,Event,Error)) return false;
    if (!Found || Event.WorldTick>Tick) { Error=TEXT("Autonomous development requires its retained canonical source."); return false; }
    if (!ReadOpportunity(Store,SourceId,Tick,Opportunity,Error)) return false;
    Opportunity.Source=Event;
    if (Opportunity.bExists && Opportunity.Pending.IsEmpty()) return true;
    TSharedPtr<FJsonObject> Source;
    if (!Read(Event.PayloadJson,Source,Error)) return false;
    FOGEntityId Root;
    if (!RootCause(Store,Event,Tick,Root,Error)) return false;
    TArray<UOGCharacterAdvancementDefinition*> Rules;
    if (!Definitions(Rules,Error)) return false;
    // A personal witness proves only its actual actor. The related battle
    // and receipt identifiers are evidence, never additional learners.
    TArray<FOGEntityId> Subjects;
    if (Event.EventType!=FOGCombatPersonalExperience::EventType()) Subjects=Event.RelatedEntities;
    Subjects.AddUnique(Event.PrimaryEntity);
    Subjects.RemoveAll([](const auto& Id){return !Id.IsValid();});
    Subjects.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (auto* Rule:Rules)
    {
        if (!Rule->bAutomatic || !Rule->AcceptedSourceEventTypes.Contains(Event.EventType)) continue;
        for (const auto& Subject:Subjects)
        {
            FName Kind; FString State; int64 Revision=0;
            if (!Store.TryReadEntity(Subject,Found,Kind,State,Revision,Error)) return false;
            if (!Found || !Rule->SubjectKinds.Contains(Kind)) continue;
            FAdvancePlan Plan; Plan.Rule=Rule; Plan.Source=Source; Plan.Root=Root;
            Plan.Request.ActorId=Plan.Request.SubjectId=Subject; Plan.Request.DefinitionId=Rule->DefinitionId;
            Plan.Request.SourceEventId=SourceId;
            Plan.Request.RequestId=StableId(TEXT("autonomous_character_advancement"),Rule->DefinitionId.ToString()+TEXT(":")+Subject.ToString()+TEXT(":")+Root.ToString());
            if (Opportunity.bExists && !Opportunity.Pending.Contains(Plan.Request.RequestId)) continue;
            const TSharedPtr<FJsonObject>* Selections=nullptr;
            if (Source->TryGetObjectField(TEXT("advancement_selections"),Selections))
                for (const auto& Pair:(*Selections)->Values)
                {
                    FOGEntityId Selected;
                    if (!Pair.Value || Pair.Value->Type!=EJson::String || !FGuid::Parse(Pair.Value->AsString(),Selected.Value) || !Selected.IsValid())
                    { Error=TEXT("Canonical developmental input selection is malformed."); return false; }
                    Plan.Request.Selections.Add(FName(*Pair.Key),Selected);
                }
            if (!Plan.Request.ReadSkillInputs(Source,TEXT("advancement_skill_inputs"),TEXT("advancement_skill_input_sequences"),Error)) return false;
            if (Opportunity.bExists && Write(Opportunity.Pending.FindChecked(Plan.Request.RequestId))!=Write(SerializeRequest(Plan.Request)))
            { Error=TEXT("A deferred advancement cannot substitute another original source or request selection."); return false; }
            const auto Marker=StableId(TEXT("character_advancement_application"),Rule->DefinitionId.ToString()+TEXT(":")+
                Subject.ToString()+(Rule->bRepeatable?TEXT(":")+Root.ToString():FString()));
            TSharedPtr<FJsonObject> Mark;
            if (!Load(Store,Marker,TEXT("character_advancement_application"),Found,Mark,Error)) return false;
            if (Found)
            {
                Opportunity.bResolvedRequests|=Opportunity.Pending.Remove(Plan.Request.RequestId)>0;
                continue;
            }
            // Retired historical bodies keep their unspent opportunity; they
            // cannot turn its later re-evaluation into an unrelated World error.
            FOGCharacterManifestationRecord Copy;
            if (Opportunity.bExists || Event.EventType==FOGCombatPersonalExperience::EventType())
            {
                if (!Store.TryReadCharacterManifestation(Subject,Found,Copy,Error)) return false;
                if (Found && !Copy.IsLiveLifecycle()) continue;
            }
            FOGCharacterAdvancementQualification Q;
            if (!FOGCharacterAdvancementService(Store,Host).Qualify(Plan.Request,Tick,Q,Error)) return false;
            if (Q.bQualified)
            {
                FOGCharacterKitBoundaryReadiness Boundary;
                if (!ReadAdvancementBoundary(Store,*Rule,Subject,Tick,KitBoundary,Boundary,Error)) return false;
                Plan.bEncounterDeferred=!Boundary.bAvailable || (Boundary.BattleId.IsValid() &&
                    Opportunity.IncompatibleBattle.FindRef(Plan.Request.RequestId)==Boundary.BattleId);
                Out.Add(MoveTemp(Plan));
            }
        }
    }
    return true;
}
bool SubjectOwner(IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,FOGEntityId& Owner,FString& Error)
{
    Owner={}; bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Subject,Found,Kind,State,Revision,Error)) return false;
    if (!Found) { Error=TEXT("Development consequence subject no longer exists."); return false; }
    if (Kind==TEXT("ruler") || Kind==TEXT("protagonist")) { Owner=Subject; return true; }
    FOGWorldIndividualView View;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Subject,Tick,View,Error)) return false;
    Owner=View.ContractRulerId; return true;
}
bool DescribePlan(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FAdvancePlan& Plan,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>(); const auto& Rule=*Plan.Rule;
    auto C=Context(Plan.Request,Tick,Plan.Source,Host); bool Locked=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.CausallyLockedPredicateJson,C,Locked,Error)) return false;
    FOGEntityId Owner;
    if (!SubjectOwner(Store,Plan.Request.SubjectId,Tick,Owner,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> Scopes,Costs;
    bool DirectLoss=Rule.RequestedIrreversibleLossBps>0 || Rule.bProtectedCatastrophicCollapse;
    for (const auto& Op:Rule.Operations)
        DirectLoss|=Op.Kind==EOGCharacterAdvancementOperation::GrandVacancy ||
            (Op.Kind==EOGCharacterAdvancementOperation::Skill && (Op.ResultState==TEXT("lost") || Op.ResultState==TEXT("sealed")));
    TMap<FOGContentId,int64> Totals;
    for (const auto& Cost:Rule.Costs)
    {
        if (Cost.Amount>MAX_int64-Totals.FindRef(Cost.ResourceId))
        { Error=TEXT("Development cost exceeds its exact persisted resource representation."); return false; }
        Totals.FindOrAdd(Cost.ResourceId)+=Cost.Amount;
    }
    for (const auto& Cost:Totals)
    {
        bool Found=false; int64 Amount=0;
        if (!Store.TryReadResourceBalance(Plan.Request.ActorId,Cost.Key,Found,Amount,Error,Tick)) return false;
        if (Amount<Cost.Value) { Out->SetArrayField(TEXT("consequence_scopes"),{}); return true; }
        if (Cost.Value<=0) continue;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("owner_id"),Plan.Request.ActorId.ToString());
        Row->SetStringField(TEXT("resource_id"),Cost.Key.ToString()); PutInteger(Row,TEXT("amount"),Cost.Value);
        PutInteger(Row,TEXT("available"),Amount); Costs.Add(MakeShared<FJsonValueObject>(Row));
    }
    if (Owner.IsValid() && (DirectLoss || !Costs.IsEmpty()))
    {
        bool Found=false; FOGOfflineSimulationStateRecord Offline;
        if (!Store.TryReadOfflineSimulationState(Owner,Found,Offline,Error)) return false;
        FOGWorldEvent Root; bool RootFound=false;
        if (!Store.TryReadWorldEvent(Plan.Root,RootFound,Root,Error)) return false;
        auto Scope=MakeShared<FJsonObject>(); Scope->SetStringField(TEXT("scope_id"),Owner.ToString());
        Scope->SetNumberField(TEXT("requested_loss_bps"),Rule.RequestedIrreversibleLossBps);
        Scope->SetNumberField(TEXT("maximum_loss_bps"),Rule.MaximumOfflineLossBps);
        Scope->SetBoolField(TEXT("protected_collapse"),Rule.bProtectedCatastrophicCollapse);
        Scope->SetBoolField(TEXT("causally_locked"),Locked && RootFound && Found && Root.WorldTick<=Offline.LastActiveWorldTick);
        Scopes.Add(MakeShared<FJsonValueObject>(Scope));
    }
    auto Projected=SerializeRequest(Plan.Request); Projected->SetStringField(TEXT("root_cause_event_id"),Plan.Root.ToString());
    Projected->SetArrayField(TEXT("consumed_resources"),Costs);
    if (!FOGStrategicOutcomeScope::CollectEffectConsequences(Store,Rule.Effects,C,Plan.Request.SubjectId,Projected,
        Rule.RequestedIrreversibleLossBps,Rule.MaximumOfflineLossBps,Rule.bProtectedCatastrophicCollapse,Scopes,Error,Host)) return false;
    Out->SetArrayField(TEXT("consequence_scopes"),Scopes); Out->SetArrayField(TEXT("selected_costs"),Costs);
    Out->SetStringField(TEXT("definition_id"),Rule.DefinitionId.ToString());
    return true;
}
void AppendScopes(const TSharedPtr<FJsonObject>& From,TArray<TSharedPtr<FJsonValue>>& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (From && From->TryGetArrayField(TEXT("consequence_scopes"),Rows)) Out.Append(*Rows);
}
void Aggregate(const TSharedPtr<FJsonObject>& Out,const TArray<TSharedPtr<FJsonValue>>& Rows)
{
    TMap<FString,TSharedPtr<FJsonObject>> Combined;
    for (const auto& V:Rows)
    {
        const auto Row=V->AsObject(); const FString Scope=Row->GetStringField(TEXT("scope_id"));
        auto* Previous=Combined.Find(Scope);
        if (!Previous) { Combined.Add(Scope,Row); continue; }
        const int32 Sum=static_cast<int32>((*Previous)->GetNumberField(TEXT("requested_loss_bps")))+
            static_cast<int32>(Row->GetNumberField(TEXT("requested_loss_bps")));
        (*Previous)->SetNumberField(TEXT("requested_loss_bps"),FMath::Min(10000,Sum));
        const int32 A=static_cast<int32>((*Previous)->GetNumberField(TEXT("maximum_loss_bps")));
        const int32 B=static_cast<int32>(Row->GetNumberField(TEXT("maximum_loss_bps")));
        (*Previous)->SetNumberField(TEXT("maximum_loss_bps"),FMath::Min(A,B));
        (*Previous)->SetBoolField(TEXT("protected_collapse"),(*Previous)->GetBoolField(TEXT("protected_collapse")) || Row->GetBoolField(TEXT("protected_collapse")));
        (*Previous)->SetBoolField(TEXT("causally_locked"),(*Previous)->GetBoolField(TEXT("causally_locked")) && Row->GetBoolField(TEXT("causally_locked")));
    }
    TArray<FString> Keys; Combined.GetKeys(Keys); Keys.Sort(); TArray<TSharedPtr<FJsonValue>> Ordered;
    for (const auto& Key:Keys) Ordered.Add(MakeShared<FJsonValueObject>(Combined.FindChecked(Key)));
    Out->SetArrayField(TEXT("consequence_scopes"),Ordered);
}
}

bool FOGCharacterAdvancementService::WatchesEventType(FName EventType,bool& Watches,FString& Error)
{
    Watches=false; TArray<UOGCharacterAdvancementDefinition*> Rules;
    if (!Definitions(Rules,Error)) return false;
    for (const auto* Rule:Rules) Watches|=Rule->bAutomatic && Rule->AcceptedSourceEventTypes.Contains(EventType);
    return true;
}

bool FOGCharacterAdvancementService::DescribeCanonicalEvent(const FOGEntityId& Source,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>(); TArray<FAdvancePlan> Selected; FRetainedOpportunity Opportunity;
    if (!Plans(Store,Host,Source,Tick,KitBoundary,Selected,Opportunity,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> Scopes;
    for (const auto& Plan:Selected)
    {
        if (Plan.bEncounterDeferred) continue;
        TSharedPtr<FJsonObject> Description;
        if (!DescribePlan(Store,Host,Plan,Tick,Description,Error)) return false;
        AppendScopes(Description,Scopes);
    }
    Aggregate(Out,Scopes); return true;
}

bool FOGCharacterAdvancementService::ListReadyOpportunities(int64 Tick,
    TArray<FOGCharacterAdvancementOpportunity>& Out,FString& Error) const
{
    Out.Reset(); TArray<FOGEntityId> Records;
    if (Tick<0 || !Store.ListEntityIdsByKind(TEXT("character_advancement_opportunity"),Records,Error)) return false;
    for (const auto& Record:Records)
    {
        bool Found=false; TSharedPtr<FJsonObject> State;
        if (!Load(Store,Record,TEXT("character_advancement_opportunity"),Found,State,Error)) return false;
        if (!Found) continue;
        FString Status; FOGEntityId Source; int64 Observed=-1;
        if (!State->TryGetStringField(TEXT("state"),Status) || !Id(State,TEXT("source_event_id"),Source) || Record!=OpportunityId(Source))
        { Error=TEXT("Character opportunity discovery lost its retained source identity."); return false; }
        if (Status==TEXT("resolved")) continue;
        if (!Integer(State,TEXT("observed_world_tick_exact"),Observed,-1) || Observed<0)
        { Error=TEXT("Character opportunity discovery lost its actual observation chronology."); return false; }
        if (Observed>Tick) continue;
        TArray<FAdvancePlan> Selected; FRetainedOpportunity Opportunity;
        if (!Plans(Store,Host,Source,Tick,KitBoundary,Selected,Opportunity,Error)) return false;
        if (!Opportunity.bResolvedRequests &&
            !Selected.ContainsByPredicate([](const auto& Plan){return !Plan.bEncounterDeferred;})) continue;
        FOGCharacterAdvancementOpportunity Ready;
        Ready.SourceEventId=Source; Ready.AttemptOrdinal=Opportunity.Attempt;
        Ready.OwnerId=Opportunity.Source.PrimaryEntity.IsValid()?Opportunity.Source.PrimaryEntity:Record;
        Out.Add(Ready);
    }
    Out.Sort([](const auto& A,const auto& B){return A.SourceEventId.ToString()<B.SourceEventId.ToString();});
    return true;
}

bool FOGCharacterAdvancementService::ObserveCanonicalEvent(const FOGEntityId& Source,int64 Tick,
    const FOGWorldStrategicEffectExecutor& Effects,FString& Error,bool* OutApplied,TSharedPtr<FJsonObject>* OutConsequences)
{
    if (OutApplied) *OutApplied=false;
    if (OutConsequences) *OutConsequences=MakeShared<FJsonObject>();
    TArray<FAdvancePlan> Selected; FRetainedOpportunity Opportunity;
    if (!Plans(Store,Host,Source,Tick,KitBoundary,Selected,Opportunity,Error)) return false;
    // Freeze candidate admission before mutations. One rule cannot enlarge this
    // event's preassessed consequences by qualifying another in the same loop.
    TArray<TSharedPtr<FJsonObject>> Descriptions;
    for (const auto& Plan:Selected)
    {
        TSharedPtr<FJsonObject> Description;
        if (!Plan.bEncounterDeferred && !DescribePlan(Store,Host,Plan,Tick,Description,Error)) return false;
        Descriptions.Add(Description);
    }
    TArray<TSharedPtr<FJsonValue>> Scopes;
    for (int32 Index=0;Index<Selected.Num();++Index)
    {
        const auto& Plan=Selected[Index];
        if (Plan.bEncounterDeferred)
        {
            Opportunity.Pending.Add(Plan.Request.RequestId,SerializeRequest(Plan.Request));
            continue;
        }
        bool Applied=false;
        // An earlier rule may have created an encounter in this same source
        // observation. Recheck the existing boundary before spending anything.
        FOGCharacterKitBoundaryReadiness Boundary;
        if (!ReadAdvancementBoundary(Store,*Plan.Rule,Plan.Request.SubjectId,Tick,KitBoundary,Boundary,Error)) return false;
        if (!Boundary.bAvailable)
        { Opportunity.Pending.Add(Plan.Request.RequestId,SerializeRequest(Plan.Request)); continue; }
        FOGEntityId DeferredBattle;
        if (!ExecuteScoped(Plan.Request,Tick,Effects,Applied,Error,&DeferredBattle)) return false;
        if (DeferredBattle.IsValid())
        {
            Opportunity.Pending.Add(Plan.Request.RequestId,SerializeRequest(Plan.Request));
            Opportunity.IncompatibleBattle.Add(Plan.Request.RequestId,DeferredBattle);
            continue;
        }
        if (Applied)
        {
            Opportunity.Pending.Remove(Plan.Request.RequestId);
            if (OutApplied) *OutApplied=true;
            AppendScopes(Descriptions[Index],Scopes);
        }
    }
    if (!SaveOpportunity(Store,Source,Tick,Opportunity,Error)) return false;
    if (OutConsequences)
    {
        Aggregate(*OutConsequences,Scopes);
        (*OutConsequences)->SetBoolField(TEXT("has_deferred_opportunities"),!Opportunity.Pending.IsEmpty());
    }
    return true;
}

bool FOGCharacterAdvancementService::ReadNativeSkillIntegration(const IOGWorldStore& Store,
    const FOGEntitySkillRecord& Skill,int64 Tick,FOGNativeLearnedSkillIntegration& Out,FString& Error)
{
    Out={}; TSharedPtr<FJsonObject> State;
    if (!DevelopmentObject(Skill.DevelopmentStateJson,State,Error)) return false;
    const TSharedPtr<FJsonObject>* Integration=nullptr;
    if (!State->TryGetObjectField(TEXT("native_integration"),Integration)) return true;
    // Sealing/loss suspends the actual capability while preserving learned history.
    // Restoring a different state requires an explicit authored integration row.
    bool Suspended=false; State->TryGetBoolField(TEXT("native_integration_suspended"),Suspended);
    if (Suspended || Skill.CurrentState==TEXT("sealed") || Skill.CurrentState==TEXT("lost")) return true;
    FString Required; bool Selected=false;
    if (!(*Integration)->TryGetStringField(TEXT("required_skill_state"),Required) ||
        !(*Integration)->TryGetBoolField(TEXT("selected"),Selected))
    { Error=TEXT("Learned native integration has no exact authored skill state and selection."); return false; }
    bool Current=false;
    if (!FOGCharacterProgressionService::ReadSkillStateAt(Store,Skill,FName(*Required),Tick,Current,Error)) return false;
    if (!Current) return true;
    FString Receipt,Definition,System,Role,Source,Replacement;
    if (!(*Integration)->TryGetStringField(TEXT("source_receipt_id"),Receipt) || !FGuid::Parse(Receipt,Out.SourceReceiptId.Value) ||
        !(*Integration)->TryGetStringField(TEXT("source_definition_id"),Source) ||
        !(*Integration)->TryGetStringField(TEXT("definition_id"),Definition) ||
        !(*Integration)->TryGetStringField(TEXT("definition_system"),System) ||
        !(*Integration)->TryGetStringField(TEXT("role"),Role))
    { Error=TEXT("Learned native integration is missing its exact source authority."); return false; }
    Out.SourceDefinitionId=FOGContentId(Source); Out.Definition.Id=FOGContentId(Definition); Out.Definition.System=FName(*System); Out.Role=FName(*Role);
    int32 MinimumVersion=0;
    if (!(*Integration)->TryGetNumberField(TEXT("minimum_version"),MinimumVersion) || MinimumVersion<1 ||
        !Out.SourceReceiptId.IsValid() || !Out.SourceDefinitionId.IsValid() || !Out.Definition.Id.IsValid() ||
        Out.Definition.System.IsNone() || (Out.Role!=TEXT("active") && Out.Role!=TEXT("passive") && Out.Role!=TEXT("ultimate")))
    { Error=TEXT("Learned native integration has an invalid installed definition or role."); return false; }
    Out.Definition.MinimumVersion=MinimumVersion;
    if ((*Integration)->TryGetStringField(TEXT("replaces_skill_id"),Replacement))
    {
        Out.ReplacesSkillId=FOGContentId(Replacement);
        if (!Out.ReplacesSkillId.IsValid()) { Error=TEXT("Learned skill replacement has an invalid source skill identity."); return false; }
    }
    bool Found=false; FOGWorldEvent ReceiptEvent;
    if (!Store.TryReadWorldEvent(Out.SourceReceiptId,Found,ReceiptEvent,Error)) return false;
    TSharedPtr<FJsonObject> Payload; FString Rule;
    const TArray<TSharedPtr<FJsonValue>>* Operations=nullptr;
    if (!Found || ReceiptEvent.EventType!=TEXT("character.advancement_applied") ||
        ReceiptEvent.PrimaryEntity!=Skill.OwnerEntityId || ReceiptEvent.WorldTick>Tick ||
        !Read(ReceiptEvent.PayloadJson,Payload,Error) || !Payload->TryGetStringField(TEXT("definition_id"),Rule) ||
        FOGContentId(Rule)!=Out.SourceDefinitionId || !Payload->TryGetArrayField(TEXT("operations"),Operations))
    { Error=TEXT("Learned kit integration does not match an actual committed developmental consequence."); return false; }
    bool Attested=false;
    for (const auto& Value:*Operations)
    {
        auto Op=Value->Type==EJson::Object?Value->AsObject():nullptr;
        FString Kind,Id,ResultState; const TSharedPtr<FJsonObject>* Recorded=nullptr;
        if (Op && Op->TryGetStringField(TEXT("kind"),Kind) && Kind==TEXT("skill") &&
            Op->TryGetStringField(TEXT("skill_id"),Id) && FOGContentId(Id)==Skill.SkillId &&
            Op->TryGetStringField(TEXT("state"),ResultState) && ResultState==Required &&
            Op->TryGetObjectField(TEXT("native_integration"),Recorded) && Write(*Recorded)==Write(*Integration))
        { Attested=true; break; }
    }
    if (!Attested) { Error=TEXT("The learned skill's current native choice differs from its immutable development receipt."); return false; }
    auto* SourceRule=OGAdvancement::Definition(Out.SourceDefinitionId,Error);
    const FOGCharacterAdvancementOperation* Grant=SourceRule?SourceRule->Operations.FindByPredicate([&](const auto& Op)
    {
        return Op.Kind==EOGCharacterAdvancementOperation::Skill && Op.Id==Skill.SkillId && Op.ResultState==FName(*Required) &&
            Op.NativeDefinition.System==Out.Definition.System && Op.NativeDefinition.Id==Out.Definition.Id &&
            Op.NativeDefinition.MinimumVersion==Out.Definition.MinimumVersion && Op.NativeRole==Out.Role &&
            Op.ReplacesSkillId==Out.ReplacesSkillId;
    }):nullptr;
    if (!Grant) { if (Error.IsEmpty()) Error=TEXT("The learned native grant no longer resolves its actual installed authoring source."); return false; }
    bool SelectionAllowed=Grant->bAllowOwnerSelection;
    (*Integration)->TryGetBoolField(TEXT("owner_selection_allowed"),SelectionAllowed);
    Out.bOwnerSelectable=SelectionAllowed && Grant->bAllowOwnerSelection;
    const TSharedPtr<FJsonObject>* Selection=nullptr;
    if (State->TryGetObjectField(TEXT("native_selection"),Selection))
    {
        FOGEntityId SelectionId,LearningId; int64 SelectedAt=-1;
        if (!Id(*Selection,TEXT("selection_receipt_id"),SelectionId) || !Id(*Selection,TEXT("learning_receipt_id"),LearningId) ||
            LearningId!=Out.SourceReceiptId || !Integer(*Selection,TEXT("world_tick"),SelectedAt) || SelectedAt<ReceiptEvent.WorldTick ||
            SelectedAt>Tick || !(*Selection)->TryGetBoolField(TEXT("selected"),Selected))
        { Error=TEXT("The selected learned technique lacks its separate exact learning and selection chronology."); return false; }
        bool SelectionFound=false; FOGWorldEvent SelectionEvent; TSharedPtr<FJsonObject> SelectionPayload;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Store.TryReadWorldEvent(SelectionId,SelectionFound,SelectionEvent,Error)) return false;
        if (!SelectionFound || SelectionEvent.EventType!=TEXT("character.skill_selection_changed") ||
            SelectionEvent.PrimaryEntity!=Skill.OwnerEntityId || SelectionEvent.WorldTick!=SelectedAt ||
            !SelectionEvent.RelatedEntities.Contains(LearningId) || !Read(SelectionEvent.PayloadJson,SelectionPayload,Error) ||
            !SelectionPayload->TryGetArrayField(TEXT("selections"),Rows))
        { Error=TEXT("The selected learned technique has no actual canonical selection receipt."); return false; }
        bool Matches=false;
        for (const auto& Row:*Rows)
        {
            auto Entry=Row && Row->Type==EJson::Object?Row->AsObject():nullptr;
            FString SkillId; const TSharedPtr<FJsonObject>* Recorded=nullptr;
            if (Entry && Entry->TryGetStringField(TEXT("skill_id"),SkillId) && FOGContentId(SkillId)==Skill.SkillId &&
                Entry->TryGetObjectField(TEXT("selection"),Recorded) && Write(*Recorded)==Write(*Selection))
            { Matches=true; break; }
        }
        if (!Matches) { Error=TEXT("The learned skill selection differs from its immutable command result."); return false; }
    }
    else if (State->HasField(TEXT("native_selection")))
    { Error=TEXT("The learned skill selection is not a canonical selection object."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Resources=nullptr;
    if ((*Integration)->TryGetArrayField(TEXT("resources"),Resources))
        for (const auto& Value:*Resources)
        {
            auto R=Value->Type==EJson::Object?Value->AsObject():nullptr;
            FString ResourceId,ResourceSystem; int32 Version=0;
            if (!R || !R->TryGetStringField(TEXT("id"),ResourceId) || !R->TryGetStringField(TEXT("system"),ResourceSystem) ||
                !R->TryGetNumberField(TEXT("minimum_version"),Version) || Version<1 || ResourceSystem!=TEXT("combat_resource") ||
                !FOGContentId(ResourceId).IsValid())
            { Error=TEXT("A learned technique resource has no exact retained native definition."); return false; }
            FOGDefinitionReference Ref; Ref.System=FName(*ResourceSystem); Ref.Id=FOGContentId(ResourceId); Ref.MinimumVersion=Version;
            Out.Resources.Add(Ref);
        }
    Out.bSelected=Selected; return true;
}
