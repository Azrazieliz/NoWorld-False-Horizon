#include "World/OGStrategicOutcomeScope.h"
#include "Gacha/OGGachaExecutionDefinition.h"

#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGWorldIndividualDefinitions.h"
#include "World/OGKnowledgeExecutionDefinition.h"
#include "World/OGWorldExplorationService.h"
#include "Objects/OGObjectActionDefinition.h"
#include "Misc/ScopeExit.h"

bool FOGStrategicOutcomeScope::ResolveArray(const FString& Json, const FOGStrategicRuleContext& Context,
    TArray<TSharedPtr<FJsonValue>>& Out, FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out))
    { Error = TEXT("Strategic consequences require an authored outcome array."); return false; }
    for (const auto& Value : Out)
    {
        auto Object = Value.IsValid() ? Value->AsObject() : nullptr;
        if (!Object) { Error = TEXT("A strategic outcome must be an object."); return false; }
        for (auto& Field : Object->Values)
        {
            FString Binding;
            if (Field.Value->TryGetString(Binding) && Binding.StartsWith(TEXT("$")))
            {
                const auto Id = FOGStrategicRuleExecution::ResolveEntity(Binding.Mid(1), Context);
                if (!Id.IsValid()) { Error = TEXT("An authored consequence has an unresolved canonical binding."); return false; }
                Field.Value = MakeShared<FJsonValueString>(Id.ToString());
            }
            else if (Field.Value->Type == EJson::Array)
            {
                auto Items = Field.Value->AsArray();
                for (auto& Item : Items)
                    if (Item->TryGetString(Binding) && Binding.StartsWith(TEXT("$")))
                    {
                        const auto Id = FOGStrategicRuleExecution::ResolveEntity(Binding.Mid(1), Context);
                        if (!Id.IsValid()) { Error = TEXT("An authored consequence list has an unresolved identity."); return false; }
                        Item = MakeShared<FJsonValueString>(Id.ToString());
                    }
                Field.Value = MakeShared<FJsonValueArray>(Items);
            }
        }
    }
    return true;
}

bool FOGStrategicOutcomeScope::HasDestructiveOutcome(const FString& Json, bool& Destructive, FString& Error)
{
    Destructive = false;
    TArray<TSharedPtr<FJsonValue>> Rows;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Rows))
    { Error = TEXT("Unreadable strategic consequence array."); return false; }
    for (const auto& Row : Rows)
    {
        auto Object = Row.IsValid() ? Row->AsObject() : nullptr; FString Operation;
        if (!Object || !Object->TryGetStringField(TEXT("operation"), Operation))
        { Error = TEXT("Strategic consequences need explicit operations."); return false; }
        Destructive |= Operation == TEXT("damage") || Operation == TEXT("destroy") || Operation == TEXT("capture") ||
            Operation == TEXT("suppress") || Operation == TEXT("displace") || Operation == TEXT("transfer") ||
            Operation == TEXT("neutralize") || Operation == TEXT("contest");
        const TArray<TSharedPtr<FJsonValue>>* Displaced = nullptr;
        if (Object->TryGetArrayField(TEXT("displaced_claim_ids"), Displaced) && Displaced && !Displaced->IsEmpty()) Destructive = true;
    }
    return true;
}

bool FOGStrategicOutcomeScope::CollectSovereigns(IOGWorldStore& Store,
    const TArray<TSharedPtr<FJsonValue>>& Outcomes, int64 Tick, TSet<FOGEntityId>& Out, FString& Error)
{
    for (const auto& Row : Outcomes)
    {
        const auto Object = Row->AsObject(); FString Id;
        if (!Object) return false;
        if (Object->TryGetStringField(TEXT("territory_id"), Id))
        {
            FOGEntityId Territory;
            if (!FGuid::Parse(Id, Territory.Value) || !Territory.IsValid()) return false;
            FOGTerritoryEffectiveControlResult Control;
            if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Territory, Tick, Control, Error)) return false;
            for (const auto& Ruler : Control.EffectiveRulerIds) Out.Add(Ruler);
        }
        if (Object->TryGetStringField(TEXT("facility_id"), Id))
        {
            FOGEntityId Facility;
            if (!FGuid::Parse(Id, Facility.Value)) return false;
            bool Found = false; FName Kind; FString Json; int64 Revision = 0;
            if (!Store.TryReadEntity(Facility, Found, Kind, Json, Revision, Error)) return false;
            TSharedPtr<FJsonObject> Entity; const TSharedPtr<FJsonObject>* Physical = nullptr;
            if (Found && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Entity) && Entity &&
                Entity->TryGetObjectField(TEXT("physical_state"), Physical) && Physical &&
                (*Physical)->TryGetStringField(TEXT("controller_ruler_id"), Id))
            { FOGEntityId Controller; if (FGuid::Parse(Id, Controller.Value) && Controller.IsValid()) Out.Add(Controller); }
        }
    }
    return true;
}

namespace
{
using FScopeObject=TSharedPtr<FJsonObject>;
bool ScopeRead(const FString& Text,FScopeObject& Out,FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out) return true;
    Error=TEXT("Authored consequence assessment requires its exact object operands."); return false;
}
FOGEntityId ScopeId(const FScopeObject& Object,const TCHAR* Key)
{
    FString Text; FOGEntityId Id;
    if (Object && Object->TryGetStringField(Key,Text)) FGuid::Parse(Text,Id.Value);
    return Id;
}
FOGEntityId ScopeBound(const FScopeObject& Object,const TCHAR* Key,const FOGStrategicRuleContext& Context)
{
    FString Text; if (!Object || !Object->TryGetStringField(Key,Text)) return {};
    return FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,Context);
}
FOGEntityId RuleParticipant(const FString& Binding,const FOGEntityId& SourcePrimary,
    const FScopeObject& Source,const FOGEntityId& Subject)
{
    if (Binding==TEXT("source_primary")) return SourcePrimary;
    if (Binding==TEXT("subject")) return Subject;
    if (!Source || !Binding.StartsWith(TEXT("payload."))) return {};
    TArray<FString> Parts; Binding.Mid(8).ParseIntoArray(Parts,TEXT("."),true); auto Cursor=Source;
    for (int32 Index=0;Index<Parts.Num();++Index)
    {
        if (Index==Parts.Num()-1) return ScopeId(Cursor,*Parts[Index]);
        const FScopeObject* Child=nullptr;
        if (!Cursor->TryGetObjectField(Parts[Index],Child) || !Child || !*Child) return {};
        Cursor=*Child;
    }
    return {};
}
struct FScopeAssessment
{
    int32 Requested=0,Maximum=0;
    bool Protected=false,Locked=false;
};
struct FEffectScopeWalk
{
    IOGWorldStore& Store;
    int64 Tick;
    int32 ParentRequested,ParentMaximum;
    bool ParentProtected;
    FOGOptionalPackageHost* Host;
    TMap<FOGEntityId,FScopeAssessment> Scopes;
    TSet<FString> Rules;
    bool Importing=false;

    bool Owners(const FOGEntityId& Entity,TSet<FOGEntityId>& Out,TSet<FOGEntityId>& Path,FString& Error)
    {
        if (!Entity.IsValid()) { Error=TEXT("A destructive consequence has an unresolved canonical affected entity."); return false; }
        if (Path.Contains(Entity)) { Error=TEXT("Canonical affected-owner references contain a cycle."); return false; }
        Path.Add(Entity); ON_SCOPE_EXIT { Path.Remove(Entity); };
        bool Found=false; FName Kind; FString Json; int64 Revision=0;
        if (!Store.TryReadEntity(Entity,Found,Kind,Json,Revision,Error)) return false;
        if (!Found) { Error=TEXT("A destructive consequence refers to an absent actual entity."); return false; }
        if (Kind==TEXT("ruler")) { Out.Add(Entity); return true; }
        if (Kind==TEXT("npc") || Kind==TEXT("character_manifestation"))
        {
            FOGWorldIndividualView View;
            if (!FOGCharacterWorldStateService(Store).ReadIndividual(Entity,Tick,View,Error)) return false;
            // A proven uncontracted World resident has no contract owner to
            // charge. This is different from an unresolved ownership binding.
            return !View.ContractRulerId.IsValid() || Owners(View.ContractRulerId,Out,Path,Error);
        }
        if (Kind==TEXT("territory"))
        {
            FOGTerritoryEffectiveControlResult Control;
            if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Entity,Tick,Control,Error)) return false;
            for (const auto& Ruler:Control.EffectiveRulerIds) if (!Owners(Ruler,Out,Path,Error)) return false;
            return true;
        }
        if (Kind==TEXT("location"))
        {
            TArray<FOGTerritoryClaimRecord> Claims;
            if (!FOGTerritoryControlService(Store).ListActiveClaimsForLocation(Entity,Claims,Error,Tick)) return false;
            TSet<FOGEntityId> Territories;
            for (const auto& Claim:Claims) Territories.Add(Claim.TerritoryId);
            for (const auto& Territory:Territories) if (!Owners(Territory,Out,Path,Error)) return false;
            return true;
        }
        if (Kind==TEXT("faction"))
        {
            FOGFactionRecord Faction;
            if (!Store.TryReadFaction(Entity,Found,Faction,Error) || !Found) return false;
            return !Faction.LeaderRulerId.IsValid() || Owners(Faction.LeaderRulerId,Out,Path,Error);
        }
        if (Kind==TEXT("army"))
        {
            FOGArmyRecord Army; if (!Store.TryReadArmy(Entity,Found,Army,Error) || !Found) return false;
            return Owners(Army.FactionId,Out,Path,Error);
        }
        if (Kind==TEXT("project"))
        {
            FOGProjectRecord Project; if (!Store.TryReadProject(Entity,Found,Project,Error) || !Found) return false;
            return Owners(Project.OwnerEntityId,Out,Path,Error);
        }
        if (Kind==TEXT("dispatch"))
        {
            FOGDispatchRecord Dispatch; if (!Store.TryReadDispatch(Entity,Found,Dispatch,Error) || !Found) return false;
            return Owners(Dispatch.OwnerEntityId,Out,Path,Error);
        }
        if (Kind==TEXT("domain_core"))
        {
            FOGDomainCoreRecord Core; if (!Store.TryReadDomainCore(Entity,Found,Core,Error) || !Found) return false;
            return !Core.ControllerRulerId.IsValid() || Owners(Core.ControllerRulerId,Out,Path,Error);
        }
        FScopeObject State; if (!ScopeRead(Json,State,Error)) return false;
        if (Kind==TEXT("production_facility"))
        {
            const FScopeObject* Physical=nullptr;
            if (!State->TryGetObjectField(TEXT("physical_state"),Physical) || !Physical || !*Physical)
            { Error=TEXT("A facility consequence has no canonical physical controller state."); return false; }
            const auto Owner=ScopeId(*Physical,TEXT("controller_ruler_id"));
            return !Owner.IsValid() || Owners(Owner,Out,Path,Error);
        }
        if (Kind==TEXT("civilization"))
        {
            FOGCivilizationStateRecord Civilization;
            if (!Store.TryReadCivilizationState(Entity,Found,Civilization,Error) || !Found || !ScopeRead(Civilization.StateJson,State,Error)) return false;
            const FScopeObject* Development=nullptr; const TArray<TSharedPtr<FJsonValue>>* Programs=nullptr;
            if (!State->TryGetObjectField(TEXT("development"),Development) || !(*Development)->TryGetArrayField(TEXT("programs"),Programs))
            { Error=TEXT("Civilization resource consequences need their actual territorial development ownership."); return false; }
            for (const auto& Program:*Programs)
                if (!Program || !Program->AsObject() || !Owners(ScopeId(Program->AsObject(),TEXT("territory_id")),Out,Path,Error)) return false;
            return true;
        }
        if (Kind==TEXT("logistics_shipment") || Kind==TEXT("object_work_escrow") || Kind==TEXT("knowledge_runtime") || Kind==TEXT("knowledge_transmission") ||
            Kind==TEXT("exploration_operation") || Kind==TEXT("ecology_recovery"))
            return Owners(ScopeId(State,TEXT("owner_id")),Out,Path,Error);
        if (Kind==TEXT("individual_autonomy")) return Owners(ScopeId(State,TEXT("actor_id")),Out,Path,Error);
        Error=FString::Printf(TEXT("The affected %s entity has no canonical sovereign ownership contract for this consequence."),*Kind.ToString()); return false;
    }
    bool Add(const FOGEntityId& Entity,int32 Requested,int32 Maximum,bool Protected,bool Locked,FString& Error)
    {
        if (Requested<0 || Requested>10000 || Maximum<0 || Maximum>10000)
        { Error=TEXT("Consequence assessments require authored basis-point bounds."); return false; }
        TSet<FOGEntityId> Affected,Path;
        if (!Owners(Entity,Affected,Path,Error)) return false;
        for (const auto& Owner:Affected)
        {
            if (auto* Existing=Scopes.Find(Owner))
            {
                Existing->Requested=FMath::Max(Existing->Requested,Requested);
                Existing->Maximum=FMath::Min(Existing->Maximum,Maximum);
                Existing->Protected|=Protected; if (Importing) Existing->Locked&=Locked;
            }
            else Scopes.Add(Owner,{Requested,Maximum,Protected,Locked});
        }
        return true;
    }
    bool Envelope(int32 Requested,bool Destructive,int32 EnclosingRequested,FString& Error) const
    {
        if (Requested>EnclosingRequested || (Destructive && EnclosingRequested<=0))
        { Error=TEXT("The parent phase must explicitly assess its complete destructive outcome and cover each nested authored loss request."); return false; }
        return true;
    }
    bool Walk(const TArray<FOGWorldStrategicEventEffect>& Effects,const FOGStrategicRuleContext& Context,
        const FOGEntityId& SourcePrimary,const FScopeObject& Source,int32 Requested,int32 Maximum,bool Protected,FString& Error)
    {
        for (const auto& Effect:Effects)
        {
            FScopeObject Payload; if (!ScopeRead(Effect.PayloadJson,Payload,Error)) return false;
            if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes"))
            {
                const TArray<TSharedPtr<FJsonValue>>* Authored=nullptr;
                if (!Payload->TryGetArrayField(TEXT("outcomes"),Authored)) { Error=TEXT("Consequence assessment lost its authored outcome array."); return false; }
                FString Json; FJsonSerializer::Serialize(*Authored,TJsonWriterFactory<>::Create(&Json));
                TArray<TSharedPtr<FJsonValue>> Rows;
                if (!FOGStrategicOutcomeScope::ResolveArray(Json,Context,Rows,Error)) return false;
                for (const auto& Row:Rows)
                {
                    const auto Object=Row->AsObject(); bool Destructive=Effect.Kind==TEXT("geography_outcomes");
                    if (!Object) return false;
                    if (!Destructive)
                    {
                        TArray<TSharedPtr<FJsonValue>> One{Row}; FJsonSerializer::Serialize(One,TJsonWriterFactory<>::Create(&Json));
                        if (!FOGStrategicOutcomeScope::HasDestructiveOutcome(Json,Destructive,Error)) return false;
                    }
                    if (!Envelope(0,Destructive,Requested,Error)) return false;
                    const auto Target=ScopeId(Object,Effect.Kind==TEXT("facility_outcomes")?TEXT("facility_id"):TEXT("territory_id"));
                    bool Found=false; FName Kind; FString State; int64 Revision=0;
                    if (!Store.TryReadEntity(Target,Found,Kind,State,Revision,Error)) return false;
                    if (Found && !Add(Target,ParentRequested,Maximum,Protected,false,Error)) return false;
                    const auto ReceivingRuler=ScopeId(Object,TEXT("ruler_id"));
                    if (ReceivingRuler.IsValid() && ParentRequested>0 && !Add(ReceivingRuler,ParentRequested,Maximum,Protected,false,Error)) return false;
                    if (!Found && Destructive && Effect.Kind!=TEXT("geography_outcomes"))
                    { Error=TEXT("The destructive outcome target does not exist in canonical state."); return false; }
                    if (Effect.Kind==TEXT("geography_outcomes"))
                    {
                        const TArray<TSharedPtr<FJsonValue>>* Members=nullptr;
                        if (Object->TryGetArrayField(TEXT("memberships"),Members))
                            for (const auto& Member:*Members)
                                if (!Member || !Member->AsObject() || !Add(ScopeId(Member->AsObject(),TEXT("location_id")),ParentRequested,Maximum,Protected,false,Error)) return false;
                    }
                    const TArray<TSharedPtr<FJsonValue>>* Displaced=nullptr;
                    if (Object->TryGetArrayField(TEXT("displaced_claim_ids"),Displaced))
                        for (const auto& Value:*Displaced)
                        {
                            FString Text; FOGEntityId ClaimId; FOGTerritoryClaimRecord Claim;
                            if (!Value->TryGetString(Text) || !FGuid::Parse(Text,ClaimId.Value) ||
                                !Store.TryReadTerritoryClaim(ClaimId,Found,Claim,Error) || !Found ||
                                !Add(Claim.RulerId,ParentRequested,Maximum,Protected,false,Error)) return false;
                        }
                }
            }
            else if (Effect.Kind==TEXT("resource_transfer") || Effect.Kind==TEXT("core_outcome") || Effect.Kind==TEXT("project_interrupt"))
            {
                bool Cancel=false; Payload->TryGetBoolField(TEXT("cancel"),Cancel);
                const bool Destructive=Effect.Kind==TEXT("resource_transfer") || (Effect.Kind==TEXT("project_interrupt") && Cancel);
                if (!Envelope(0,Destructive,Requested,Error)) return false;
                const auto Target=ScopeBound(Payload,Effect.Kind==TEXT("resource_transfer")?TEXT("from"):Effect.Kind==TEXT("core_outcome")?TEXT("core_id"):TEXT("project_id"),Context);
                if (!Add(Target,ParentRequested,Maximum,Protected,false,Error)) return false;
            }
            else if (Effect.Kind==TEXT("acquisition"))
            {
                FString Id; if (!Payload->TryGetStringField(TEXT("definition_id"),Id)) return false;
                auto* Library=UOGDefinitionLibrary::Get(); const auto* Rule=Library?Cast<UOGGachaExecutionDefinition>(
                    Library->Resolve(TEXT("gacha_execution"),FOGContentId(Id))):nullptr;
                if (!Rule || !Rule->ValidateDefinition(Error))
                { if (Error.IsEmpty()) Error=TEXT("Acquisition consequence requires the actual installed execution rule."); return false; }
                auto Owner=ScopeBound(Payload,TEXT("ruler_id"),Context); if (!Owner.IsValid()) Owner=Context.ActorId;
                // Currency/tickets are paid by the real owner. The enclosing
                // authored event must budget its spending before offline dispatch.
                if (!Envelope(0,true,Requested,Error) || !Add(Owner,ParentRequested,Maximum,Protected,false,Error)) return false;
            }
            else if (Effect.Kind==TEXT("memory_operation"))
            {
                FString Id; if (!Payload->TryGetStringField(TEXT("definition_id"),Id)) return false;
                auto* Library=UOGDefinitionLibrary::Get(); const auto* Rule=Library?Cast<UOGSemanticMemoryOperationDefinition>(Library->Resolve(UOGSemanticMemoryOperationDefinition::SystemId(),FOGContentId(Id))):nullptr;
                if (!Rule || !Rule->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("Memory consequence assessment requires its installed operation."); return false; }
                const bool Destructive=Rule->Operation==EOGMemoryOperation::Seal || Rule->Operation==EOGMemoryOperation::Destroy || Rule->Operation==EOGMemoryOperation::Revise;
                auto Owner=ScopeBound(Payload,TEXT("owner_id"),Context); if (!Owner.IsValid()) Owner=Context.ActorId;
                if (!Envelope(0,Destructive,Requested,Error) || (Destructive && !Add(Owner,ParentRequested,Maximum,Protected,false,Error))) return false;
            }
            else if (Effect.Kind==TEXT("knowledge_communicate") || Effect.Kind==TEXT("exploration_action"))
            {
                FString Id; if (!Payload->TryGetStringField(TEXT("definition_id"),Id)) return false;
                auto* Library=UOGDefinitionLibrary::Get(); const TArray<FOGProjectResourceCost>* Costs=nullptr;
                FOGEntityId Owner;
                if (Effect.Kind==TEXT("knowledge_communicate"))
                {
                    const auto* Rule=Library?Cast<UOGKnowledgeCommunicationDefinition>(
                        Library->Resolve(UOGKnowledgeCommunicationDefinition::SystemId(),FOGContentId(Id))):nullptr;
                    if (!Rule || !Rule->ValidateDefinition(Error)) return false;
                    Costs=&Rule->Costs; Owner=ScopeBound(Payload,TEXT("sender_id"),Context);
                }
                else
                {
                    const auto* Rule=Library?Cast<UOGWorldExplorationDefinition>(
                        Library->Resolve(UOGWorldExplorationDefinition::SystemId(),FOGContentId(Id))):nullptr;
                    if (!Rule || !Rule->ValidateDefinition(Error)) return false;
                    Costs=&Rule->Costs; Owner=ScopeBound(Payload,TEXT("owner_id"),Context);
                }
                if (!Owner.IsValid()) Owner=Context.ActorId;
                const bool Consumes=Costs->ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;});
                if (Consumes && (!Envelope(0,true,Requested,Error) || !Add(Owner,ParentRequested,Maximum,Protected,false,Error))) return false;
            }
            else if (Effect.Kind==TEXT("object_action") || Effect.Kind==TEXT("object_work"))
            {
                FString Id; if (!Payload->TryGetStringField(TEXT("definition_id"),Id)) return false;
                auto* Library=UOGDefinitionLibrary::Get(); const auto* Operation=Library?Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),FOGContentId(Id))):nullptr;
                if (!Operation || !Operation->ValidateDefinition(Error)) return false;
                const auto* Issued=Operation;
                const bool Upfront=Operation->Work.DurationTicks>0;
                if (Operation->Work.DurationTicks>0)
                {
                    // Reserving actual property is not consuming it. The work's existing future clock boundary assesses its real outcome.
                    if (!Operation->Work.StartActionId.IsValid()) continue;
                    Operation=Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),Operation->Work.StartActionId));
                    if (!Operation || Operation->Work.DurationTicks>0 || !Operation->ValidateDefinition(Error))
                    { Error=TEXT("The actual production upfront action is unavailable or is itself timed."); return false; }
                }
                const FString Key=TEXT("object_action:")+Operation->DefinitionId.ToString();
                if (Rules.Contains(Key)) { Error=TEXT("Immediate object effects contain an authored reference cycle: ")+Key; return false; }
                Rules.Add(Key); ON_SCOPE_EXIT { Rules.Remove(Key); };
                auto Owner=Context.ActorId;
                const auto Authority=Context.Bindings.FindRef(TEXT("effect_authority")); if (Authority.IsValid()) Owner=Authority;
                auto Counterparty=ScopeBound(Payload,TEXT("counterparty_id"),Context);
                const auto Item=ScopeBound(Payload,TEXT("selected_item_id"),Context);
                auto Interactor=ScopeBound(Payload,TEXT("interactor_id"),Context); if (!Interactor.IsValid()) Interactor=Context.ActorId;
                auto Crafter=ScopeBound(Payload,TEXT("crafting_manifestation_id"),Context);
                if (Issued->bCounterpartyPerformsWork) Crafter=Counterparty;
                if (Upfront && !Operation->RequiredCrafterSkillId.IsValid()) Crafter={};
                if (Upfront && !Operation->UsesCounterparty()) Counterparty={};
                FOGStrategicRuleContext Child; Child.ActorId=Crafter.IsValid()?Crafter:(Interactor.IsValid()?Interactor:Owner);
                Child.SubjectId=Item; Child.TargetId=Counterparty.IsValid()?Counterparty:ScopeBound(Payload,TEXT("health_recipient_id"),Context);
                Child.LocationId=Operation->RequiredCraftFacilityLocationId; Child.WorldTick=Tick; Child.PackageHost=Host;
                Child.Bindings.Add(TEXT("ruler"),Owner); Child.Bindings.Add(TEXT("owner"),Owner); Child.Bindings.Add(TEXT("counterparty"),Counterparty);
                Child.Bindings.Add(TEXT("effect_authority"),Owner);
                Child.Bindings.Add(TEXT("item"),Item); Child.Bindings.Add(TEXT("interactor"),Interactor); Child.Bindings.Add(TEXT("crafter"),Crafter);
                if (!Child.LocationId.IsValid())
                { bool Found=false; FOGWorldPresenceRecord Presence; if (!Store.TryReadWorldPresence(Child.ActorId,Found,Presence,Error)) return false;
                  if (Found && Presence.UpdatedWorldTick<=Tick) Child.LocationId=Presence.LocationId; }
                const bool Consumes=Operation->Inputs.ContainsByPredicate([](const auto& Row){return Row.Disposition==EOGObjectInputDisposition::Consume;}) ||
                    Operation->Resources.ContainsByPredicate([](const auto& Row){return Row.Amount<0;});
                if (!Envelope(Operation->RequestedIrreversibleLossBps,Consumes,Requested,Error)) return false;
                const int32 ChildMaximum=FMath::Min(Maximum,Operation->MaximumOfflineLossBps);
                const bool ChildProtected=Protected || Operation->bProtectedCatastrophicOutcome;
                for (const auto& Input:Operation->Inputs)
                    if (Input.Disposition==EOGObjectInputDisposition::Consume && !Add(Input.From==EOGObjectActionParty::Ruler?Owner:Counterparty,
                        ParentRequested,ChildMaximum,ChildProtected,false,Error)) return false;
                for (const auto& Resource:Operation->Resources)
                    if (Resource.Amount<0 && !Add(Resource.Account==EOGObjectActionParty::Ruler?Owner:Counterparty,
                        ParentRequested,ChildMaximum,ChildProtected,false,Error)) return false;
                auto ChildSource=MakeShared<FJsonObject>();
                ChildSource->SetStringField(TEXT("action_id"),Operation->DefinitionId.ToString());
                ChildSource->SetStringField(TEXT("definition_fingerprint"),Operation->Fingerprint());
                ChildSource->SetStringField(TEXT("ruler_id"),Owner.ToString()); ChildSource->SetStringField(TEXT("counterparty_id"),Counterparty.ToString());
                ChildSource->SetStringField(TEXT("selected_item_id"),Item.ToString()); ChildSource->SetStringField(TEXT("interactor_id"),Interactor.ToString());
                ChildSource->SetStringField(TEXT("crafting_manifestation_id"),Crafter.ToString());
                const auto Recipient=ScopeBound(Payload,TEXT("health_recipient_id"),Context);
                if (Recipient.IsValid() && Operation->RestoreHealthBps>0) ChildSource->SetStringField(TEXT("health_recipient_id"),Recipient.ToString());
                ChildSource->SetStringField(TEXT("actor_id"),Child.ActorId.ToString()); ChildSource->SetStringField(TEXT("subject_id"),Child.SubjectId.ToString());
                ChildSource->SetStringField(TEXT("target_id"),Child.TargetId.ToString()); ChildSource->SetStringField(TEXT("location_id"),Child.LocationId.ToString());
                FString RootCause; if (Source && Source->TryGetStringField(TEXT("root_cause_event_id"),RootCause)) ChildSource->SetStringField(TEXT("root_cause_event_id"),RootCause);
                for (const auto& ChildEffect:Operation->GameplayEffects)
                {
                    const FName Field=ChildEffect.Kind==TEXT("individual_origin")?FName(TEXT("individual_origins")):ChildEffect.Kind;
                    if (Field!=TEXT("territorial_outcomes") && Field!=TEXT("facility_outcomes") && Field!=TEXT("geography_outcomes") && Field!=TEXT("individual_origins")) continue;
                    FScopeObject Operands; if (!ScopeRead(ChildEffect.PayloadJson,Operands,Error)) return false;
                    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; TArray<TSharedPtr<FJsonValue>> Singular,Resolved,Combined;
                    if (ChildEffect.Kind==TEXT("individual_origin")) { Singular.Add(MakeShared<FJsonValueObject>(Operands)); Rows=&Singular; }
                    else if (!Operands->TryGetArrayField(TEXT("outcomes"),Rows)) return false;
                    FString Text; FJsonSerializer::Serialize(*Rows,TJsonWriterFactory<>::Create(&Text));
                    if (!FOGStrategicOutcomeScope::ResolveArray(Text,Child,Resolved,Error)) return false;
                    const TArray<TSharedPtr<FJsonValue>>* Prior=nullptr;
                    if (ChildSource->TryGetArrayField(Field.ToString(),Prior)) Combined=*Prior;
                    Combined.Append(Resolved); ChildSource->SetArrayField(Field.ToString(),Combined);
                }
                if (!Walk(Operation->GameplayEffects,Child,Owner,ChildSource,Operation->RequestedIrreversibleLossBps,
                    ChildMaximum,ChildProtected,Error)) return false;
            }
            else if (Effect.Kind==TEXT("individual_rule") || Effect.Kind==TEXT("relationship_rule"))
            {
                FString Id; if (!Payload->TryGetStringField(TEXT("rule_id"),Id) || !FOGContentId(Id).IsValid()) return false;
                const FString Key=Effect.Kind.ToString()+TEXT(":")+Id;
                if (Rules.Contains(Key)) { Error=TEXT("Immediate authored consequence rules contain an effect-reference cycle: ")+Key; return false; }
                Rules.Add(Key); ON_SCOPE_EXIT { Rules.Remove(Key); };
                auto* Library=UOGDefinitionLibrary::Get(); FOGStrategicRuleContext Child;
                Child.WorldTick=Tick; Child.PackageHost=Host; auto ChildSource=MakeShared<FJsonObject>();
                FString RootCause; if (Source && Source->TryGetStringField(TEXT("root_cause_event_id"),RootCause)) ChildSource->SetStringField(TEXT("root_cause_event_id"),RootCause);
                int32 ChildRequested=0,ChildMaximum=Maximum; bool ChildProtected=Protected; FOGEntityId ChildPrimary;
                const TArray<FOGWorldStrategicEventEffect>* ChildEffects=nullptr;
                if (Effect.Kind==TEXT("individual_rule"))
                {
                    const auto* Rule=Library?Cast<UOGIndividualLifecycleRuleDefinition>(Library->Resolve(UOGIndividualLifecycleRuleDefinition::SystemId(),FOGContentId(Id))):nullptr;
                    if (!Rule || !Rule->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("Nested individual consequences require their installed rule."); return false; }
                    const auto Subject=ScopeBound(Payload,TEXT("entity_id"),Context); FOGWorldIndividualView View;
                    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Subject,Tick,View,Error)) return false;
                    Child.ActorId=RuleParticipant(Rule->ActorBinding,SourcePrimary,Source,Subject);
                    if (!Child.ActorId.IsValid()) { Error=TEXT("The projected source cannot resolve the nested individual rule's actual actor."); return false; }
                    Child.SubjectId=Child.TargetId=Subject; Child.LocationId=View.LocationId; ChildPrimary=Subject;
                    ChildMaximum=FMath::Min(Maximum,Rule->MaximumOfflineLossBps); ChildProtected|=Rule->bProtectedCatastrophicCollapse;
                    ChildRequested=Rule->RequestedIrreversibleLossBps;
                    FScopeObject Changes; if (!ScopeRead(Rule->ConditionChangesJson,Changes,Error)) return false;
                    bool Available=true,Incapacitated=false,Captured=false,Missing=false;
                    Changes->TryGetBoolField(TEXT("available"),Available); Changes->TryGetBoolField(TEXT("incapacitated"),Incapacitated);
                    Changes->TryGetBoolField(TEXT("captured"),Captured); Changes->TryGetBoolField(TEXT("missing"),Missing);
                    const bool Loss=Rule->Transition==EOGIndividualLifeTransition::Die || Rule->Transition==EOGIndividualLifeTransition::Release ||
                        Rule->Transition==EOGIndividualLifeTransition::Capture || Rule->Transition==EOGIndividualLifeTransition::Missing ||
                        Rule->Transition==EOGIndividualLifeTransition::Incapacitate || !Available || Incapacitated || Captured || Missing;
                    if (!Envelope(Rule->RequestedIrreversibleLossBps,Loss || !Rule->Costs.IsEmpty(),Requested,Error)) return false;
                    if ((Loss || Rule->RequestedIrreversibleLossBps>0 || Rule->bProtectedCatastrophicCollapse) &&
                        !Add(Subject,ParentRequested,ChildMaximum,ChildProtected,false,Error)) return false;
                    if (!Rule->Costs.IsEmpty() && !Add(Child.ActorId,ParentRequested,ChildMaximum,ChildProtected,false,Error)) return false;
                    if (Rule->Transition==EOGIndividualLifeTransition::Recruit && ParentRequested>0 &&
                        !Add(Child.ActorId,ParentRequested,ChildMaximum,ChildProtected,false,Error)) return false;
                    ChildSource->SetStringField(TEXT("entity_id"),Subject.ToString()); ChildSource->SetStringField(TEXT("actor_id"),Child.ActorId.ToString());
                    ChildSource->SetStringField(TEXT("rule_id"),Id); ChildSource->SetStringField(TEXT("before_life_state"),View.LifeState.ToString());
                    ChildSource->SetStringField(TEXT("after_life_state"),Rule->Transition==EOGIndividualLifeTransition::Die?TEXT("dead"):
                        Rule->Transition==EOGIndividualLifeTransition::Resurrect?TEXT("alive"):View.LifeState.ToString());
                    FScopeObject Biography; if (!ScopeRead(Rule->BiographyFactJson,Biography,Error)) return false;
                    ChildSource->SetObjectField(TEXT("biography_fact"),Biography); ChildSource->SetStringField(TEXT("summary"),Rule->ReportSummary.ToString());
                    ChildEffects=&Rule->Effects;
                }
                else
                {
                    const auto* Rule=Library?Cast<UOGIndividualRelationshipRuleDefinition>(Library->Resolve(UOGIndividualRelationshipRuleDefinition::SystemId(),FOGContentId(Id))):nullptr;
                    if (!Rule || !Rule->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("Nested relationship consequences require their installed rule."); return false; }
                    const auto First=RuleParticipant(Rule->FirstParticipantBinding,SourcePrimary,Source,SourcePrimary);
                    const auto Second=RuleParticipant(Rule->SecondParticipantBinding,SourcePrimary,Source,SourcePrimary);
                    if (!First.IsValid() || !Second.IsValid() || First==Second)
                    { Error=TEXT("The projected source cannot resolve both actual relationship participants."); return false; }
                    FOGWorldIndividualView View; if (!FOGCharacterWorldStateService(Store).ReadIndividual(First,Tick,View,Error)) return false;
                    Child.ActorId=Child.SubjectId=First; Child.TargetId=Second; Child.LocationId=View.LocationId; ChildPrimary=First;
                    ChildMaximum=FMath::Min(Maximum,Rule->MaximumOfflineLossBps); ChildProtected|=Rule->bProtectedCatastrophicCollapse;
                    ChildRequested=Rule->RequestedIrreversibleLossBps;
                    if (!Envelope(Rule->RequestedIrreversibleLossBps,!Rule->Costs.IsEmpty(),Requested,Error)) return false;
                    if ((Rule->RequestedIrreversibleLossBps>0 || Rule->bProtectedCatastrophicCollapse || !Rule->Costs.IsEmpty()) &&
                        (!Add(First,ParentRequested,ChildMaximum,ChildProtected,false,Error) || !Add(Second,ParentRequested,ChildMaximum,ChildProtected,false,Error))) return false;
                    ChildSource->SetStringField(TEXT("rule_id"),Id); ChildSource->SetStringField(TEXT("first_id"),First.ToString());
                    ChildSource->SetStringField(TEXT("second_id"),Second.ToString()); ChildEffects=&Rule->Effects;
                }
                if (Child.LocationId.IsValid())
                {
                    bool Found=false; FOGLocationRecord Location;
                    if (!Store.TryReadLocation(Child.LocationId,Found,Location,Error)) return false;
                    if (Found) Child.TerritoryId=Location.TerritoryId;
                }
                for (const auto& ChildEffect:*ChildEffects)
                {
                    FName Field=ChildEffect.Kind==TEXT("individual_origin")?FName(TEXT("individual_origins")):ChildEffect.Kind;
                    if (Field!=TEXT("territorial_outcomes") && Field!=TEXT("facility_outcomes") && Field!=TEXT("geography_outcomes") && Field!=TEXT("individual_origins")) continue;
                    FScopeObject Operands; if (!ScopeRead(ChildEffect.PayloadJson,Operands,Error)) return false;
                    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; TArray<TSharedPtr<FJsonValue>> Singular,Resolved,Combined;
                    if (ChildEffect.Kind==TEXT("individual_origin")) { Singular.Add(MakeShared<FJsonValueObject>(Operands)); Rows=&Singular; }
                    else if (!Operands->TryGetArrayField(TEXT("outcomes"),Rows)) return false;
                    FString Text; FJsonSerializer::Serialize(*Rows,TJsonWriterFactory<>::Create(&Text));
                    if (!FOGStrategicOutcomeScope::ResolveArray(Text,Child,Resolved,Error)) return false;
                    const TArray<TSharedPtr<FJsonValue>>* Previous=nullptr;
                    if (ChildSource->TryGetArrayField(Field.ToString(),Previous)) Combined=*Previous;
                    Combined.Append(Resolved); ChildSource->SetArrayField(Field.ToString(),Combined);
                }
                if (!Walk(*ChildEffects,Child,ChildPrimary,ChildSource,ChildRequested,ChildMaximum,ChildProtected,Error)) return false;
            }
        }
        return true;
    }
};
}

bool FOGStrategicOutcomeScope::CollectEffectConsequences(IOGWorldStore& Store,const TArray<FOGWorldStrategicEventEffect>& Effects,
    const FOGStrategicRuleContext& Context,const FOGEntityId& SourcePrimary,const TSharedPtr<FJsonObject>& SourcePayload,
    int32 Requested,int32 Maximum,bool Protected,TArray<TSharedPtr<FJsonValue>>& InOut,FString& Error,FOGOptionalPackageHost* Host)
{
    if (Context.WorldTick<0 || Requested<0 || Requested>10000 || Maximum<0 || Maximum>10000)
    { Error=TEXT("Nested consequences require actual canonical time and authored envelope bounds."); return false; }
    FEffectScopeWalk Walker{Store,Context.WorldTick,Requested,Maximum,Protected,Host};
    Walker.Importing=true;
    for (const auto& Value:InOut)
    {
        auto Row=Value.IsValid()?Value->AsObject():nullptr; int32 Req=0,Max=0; bool Guard=false,Locked=false;
        if (!Row || !Row->TryGetNumberField(TEXT("requested_loss_bps"),Req) || !Row->TryGetNumberField(TEXT("maximum_loss_bps"),Max) ||
            !Row->TryGetBoolField(TEXT("protected_collapse"),Guard) || !Row->TryGetBoolField(TEXT("causally_locked"),Locked) ||
            !Walker.Add(ScopeId(Row,TEXT("scope_id")),Req,Max,Guard,Locked,Error)) return false;
    }
    Walker.Importing=false;
    if (!Walker.Walk(Effects,Context,SourcePrimary,SourcePayload,Requested,Maximum,Protected,Error)) return false;
    TArray<FOGEntityId> Owners; Walker.Scopes.GetKeys(Owners); Owners.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    InOut.Reset();
    for (const auto& Owner:Owners)
    {
        const auto& Assessment=Walker.Scopes.FindChecked(Owner); auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("scope_id"),Owner.ToString()); Row->SetNumberField(TEXT("requested_loss_bps"),Assessment.Requested);
        Row->SetNumberField(TEXT("maximum_loss_bps"),Assessment.Maximum); Row->SetBoolField(TEXT("protected_collapse"),Assessment.Protected);
        Row->SetBoolField(TEXT("causally_locked"),Assessment.Locked); InOut.Add(MakeShared<FJsonValueObject>(Row));
    }
    return true;
}
