#include "Runtime/OGWorldStrategicRuntime.h"
#include "Runtime/OGFoundationStrategicRuntime.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGSettlementCharter.h"
#include "World/OGDomainCoreService.h"
#include "World/OGDomainConceptSynthesis.h"
#include "World/OGFactionWarService.h"
#include "World/OGMilitaryObjectives.h"
#include "World/OGGatheringDispatch.h"
#include "Misc/SecureHash.h"
#include "World/OGProjectService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGTerritoryProjectDefinition.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGWorldConstruction.h"
#include "Objects/OGObjectActionService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGIndividualAutonomyService.h"
#include "World/OGSovereigntyService.h"
#include "Progression/OGCharacterSkillSelectionService.h"
#include "Gacha/OGGachaService.h"

namespace
{
FString Json(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { if (Error.IsEmpty()) Error=TEXT("Authored strategic effect must be an unambiguous object."); return false; }
    return true;
}
FOGEntityId Entity(const TSharedPtr<FJsonObject>& P,const TCHAR* Key,const FOGStrategicRuleContext& C)
{
    FString Text; if (!P->TryGetStringField(Key,Text)) return {};
    return FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,C);
}
bool Exact(const TSharedPtr<FJsonObject>& P,const TCHAR* K,int64& V,FString& Error)
{
    FString S; if (P->TryGetStringField(K,S) && LexTryParseString(V,*S) && S==LexToString(V)) return true;
    Error=FString::Printf(TEXT("Authored effect requires exact integer %s."),K); return false;
}
bool Entities(const TSharedPtr<FJsonObject>& P,const TCHAR* K,const FOGStrategicRuleContext& C,
    TArray<FOGEntityId>& Out,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!P->TryGetArrayField(K,Items)) return true;
    for (const auto& Item:*Items)
    {
        FString Text; if (!Item || !Item->TryGetString(Text)) { Error=TEXT("Effect participant must be a canonical binding."); return false; }
        const auto Id=FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,C);
        if (!Id.IsValid()) { Error=TEXT("Effect participant binding is unavailable."); return false; } Out.AddUnique(Id);
    }
    return true;
}
bool Costs(const TSharedPtr<FJsonObject>& P,const TCHAR* K,TArray<FOGProjectResourceCost>& Out,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr; if (!P->TryGetArrayField(K,Items)) return true;
    for (const auto& Item:*Items)
    {
        if (!Item || Item->Type!=EJson::Object) return false;
        const auto O=Item->AsObject(); FString Resource; FOGProjectResourceCost Cost;
        if (!O->TryGetStringField(TEXT("resource_id"),Resource) || !FOGContentId(Resource).IsValid() ||
            !Exact(O,TEXT("amount"),Cost.Amount,Error) || Cost.Amount<=0) return false;
        Cost.ResourceId=FOGContentId(Resource); Out.Add(Cost);
    }
    return true;
}
bool PhysicalCargo(const TSharedPtr<FJsonObject>& P,const FOGStrategicRuleContext& C,
    TArray<FOGShipmentPhysicalCargo>& Out,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!P->TryGetArrayField(TEXT("physical_cargo"),Items)) return true;
    for (const auto& Item:*Items)
    {
        if (!Item || Item->Type!=EJson::Object) { Error=TEXT("Physical cargo needs exact existing item rows."); return false; }
        const auto Row=Item->AsObject(); int64 Units=0;
        FOGShipmentPhysicalCargo Cargo; Cargo.ItemId=Entity(Row,TEXT("item_id"),C);
        if (!Cargo.ItemId.IsValid() || !Exact(Row,TEXT("units_exact"),Units,Error) || Units<=0 || Units>MAX_int32) return false;
        Cargo.Units=static_cast<int32>(Units); Out.Add(Cargo);
    }
    return true;
}
FOGEntityId Stable(const FString& Key)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
FName ReceiptKind(FName Kind)
{
    if (Kind==TEXT("individual_origin")) return TEXT("individual_origins");
    return Kind==TEXT("territorial_outcomes") || Kind==TEXT("facility_outcomes") || Kind==TEXT("geography_outcomes") ||
        Kind==TEXT("individual_origins")?Kind:NAME_None;
}
bool ActualProducer(FName Type)
{
    static const TSet<FName> Types={TEXT("world.strategic_resolved"),TEXT("noworld.narrative.command_applied"),
        TEXT("individual.generated"),TEXT("individual.promoted"),TEXT("individual.state_changed"),TEXT("individual.died"),
        TEXT("individual.revived"),TEXT("individual.recruited"),TEXT("individual.released"),TEXT("individual.heroified"),
        TEXT("individual.existentially_destroyed"),TEXT("individual.regressed"),TEXT("individual.reincarnated"),TEXT("individual.terminated"),
        TEXT("relationship.resolved"),TEXT("individual.action_resolved"),TEXT("world.exploration_resolved"),TEXT("object_action_applied"),
        TEXT("character.advancement_applied"),TEXT("world.construction_completed")};
    return Types.Contains(Type);
}
}

bool FOGWorldStrategicRuntime::ApplyEffects(const TArray<FOGWorldStrategicEventEffect>& Effects,
    const FOGStrategicRuleContext& Context,const FOGEntityId& Cause,bool& Succeeded,FString& FailureReason,FString& Error)
{
    Succeeded=false; FailureReason.Reset();
    FOGCanonicalReadStamp Stamp;
    if (!Clock.IsResolvingGameplayAction() || !Store.TryGetActiveTransactionReadStamp(Stamp) || Stamp.TransactionDepth<2)
    { Error=TEXT("Strategic effect batches require the event phase savepoint below the clock transaction."); return false; }
    auto PendingBefore=Clock.PendingGameplayDueActions;
    struct FAppliedBatch { FOGEntityId RequestId; TArray<FOGEntityId> Created; };
    TMap<FName,FAppliedBatch> AppliedReceiptKinds;
    FOGStrategicRuleContext BatchContext=Context;
    int32 OriginOffset=0;
    for (int32 Index=0;Index<Effects.Num();++Index)
    {
        const auto& Effect=Effects[Index];
        const auto EffectId=Stable(Cause.ToString()+TEXT(":effect:")+LexToString(Index));
        FOGEntityId Request=Stable(EffectId.ToString()+TEXT(":request"));
        FOGStrategicRuleContext C=BatchContext; C.Bindings.Add(TEXT("effect"),Request);
        TArray<FOGEntityId> Created;
        bool Found=false; FOGWorldEvent Previous;
        if (!Store.TryReadWorldEvent(EffectId,Found,Previous,Error)) return false;
        const FName BatchKind=ReceiptKind(Effect.Kind);
        int32 OriginCount=0;
        if (BatchKind==TEXT("individual_origins"))
        {
            TSharedPtr<FJsonObject> Payload; if (!Parse(Effect.PayloadJson,Payload,Error)) return false;
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if (Effect.Kind==TEXT("individual_origin")) OriginCount=1;
            else if (Payload->TryGetArrayField(TEXT("outcomes"),Rows)) OriginCount=Rows->Num();
            else { Error=TEXT("Individual origin effects require their authored outcome rows."); return false; }
        }
        if (Found)
        {
            TSharedPtr<FJsonObject> Saved; FString SavedCause,SavedKind,SavedPayload; int64 SavedIndex=-1;
            if (Previous.EventType!=TEXT("world.strategic_effect_resolved") || Previous.PrimaryEntity!=C.ActorId || Previous.WorldTick!=C.WorldTick ||
                !Parse(Previous.PayloadJson,Saved,Error) || !Saved->TryGetStringField(TEXT("cause_event_id"),SavedCause) || SavedCause!=Cause.ToString() ||
                !Saved->TryGetStringField(TEXT("effect_kind"),SavedKind) || SavedKind!=Effect.Kind.ToString() ||
                !Saved->TryGetStringField(TEXT("authored_payload"),SavedPayload) || SavedPayload!=Effect.PayloadJson ||
                !Exact(Saved,TEXT("effect_index_exact"),SavedIndex,Error) || SavedIndex!=Index ||
                !Entities(Saved,TEXT("created_entity_ids"),C,Created,Error))
            { if (Error.IsEmpty()) Error=TEXT("The effect result identity belongs to a different canonical operation."); return false; }
            Request=Entity(Saved,TEXT("request_id"),C);
            if (!Request.IsValid()) { Error=TEXT("The effect result has no canonical request identity."); return false; }
        }
        else
        {
        FString EffectError;
        const FAppliedBatch* Applied=BatchKind.IsNone()?nullptr:AppliedReceiptKinds.Find(BatchKind);
        if (Applied) { Request=Applied->RequestId; Created=Applied->Created; }
        else if (!ApplyEffect(Effect,C,Cause,Created,EffectError))
        {
            Clock.PendingGameplayDueActions=MoveTemp(PendingBefore);
            FailureReason=FString::Printf(TEXT("%s: %s"),*Effect.Kind.ToString(),
                EffectError.IsEmpty()?TEXT("The canonical gameplay prerequisites could not be satisfied."):*EffectError);
            return true;
        }
        if (BatchKind==TEXT("individual_origins"))
        {
            if (OriginOffset>Created.Num() || OriginCount>Created.Num()-OriginOffset)
            { Error=TEXT("Individual effect results differ from the actual source origin ordinals."); return false; }
            if (!Applied) AppliedReceiptKinds.Add(BatchKind,{Request,Created});
            TArray<FOGEntityId> Selected;
            for (int32 OriginIndex=0;OriginIndex<OriginCount;++OriginIndex) Selected.Add(Created[OriginOffset+OriginIndex]);
            Created=MoveTemp(Selected);
        }
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("cause_event_id"),Cause.ToString());
        Payload->SetStringField(TEXT("effect_index_exact"),LexToString(Index)); Payload->SetStringField(TEXT("effect_kind"),Effect.Kind.ToString());
        Payload->SetStringField(TEXT("request_id"),Request.ToString()); Payload->SetStringField(TEXT("authored_payload"),Effect.PayloadJson);
        TArray<TSharedPtr<FJsonValue>> Entities;
        for (const auto& Entity:Created) Entities.Add(MakeShared<FJsonValueString>(Entity.ToString()));
        Payload->SetArrayField(TEXT("created_entity_ids"),Entities);
        if (Effect.Kind==TEXT("world_construction") && !Created.IsEmpty())
        {
            bool WorkFound=false; FName WorkKind; FString WorkState; int64 WorkRevision=0;
            if (!Store.TryReadEntity(Created[0],WorkFound,WorkKind,WorkState,WorkRevision,Error)) return false;
            Payload->SetStringField(TEXT("execution_state"),WorkFound && WorkKind==TEXT("world_construction_work")?TEXT("planning"):TEXT("completed"));
        }
        FOGWorldEvent Result; Result.EventId=EffectId; Result.EventType=TEXT("world.strategic_effect_resolved");
        Result.PrimaryEntity=C.ActorId; Result.WorldTick=C.WorldTick; Result.RelatedEntities.Add(Cause);
        if (C.ActorId.IsValid()) Result.RelatedEntities.AddUnique(C.ActorId);
        for (const auto& Entity:Created) Result.RelatedEntities.AddUnique(Entity);
        Result.PayloadJson=Json(Payload);
        if (!Store.AppendWorldEvent(Result,Error)) return false;
        }
        if (!BatchKind.IsNone() && BatchKind!=TEXT("individual_origins")) AppliedReceiptKinds.Add(BatchKind,{Request,Created});
        OriginOffset+=OriginCount;
        const FString Prefix=TEXT("effect_")+LexToString(Index);
        BatchContext.Bindings.Add(FName(*Prefix),EffectId);
        BatchContext.Bindings.Add(FName(*(Prefix+TEXT("_receipt"))),EffectId);
        bool PendingGeography=false;
        if (Effect.Kind==TEXT("world_construction") && !Created.IsEmpty())
        {
            bool WorkFound=false; FName WorkKind; FString WorkState; int64 WorkRevision=0;
            if (!Store.TryReadEntity(Created[0],WorkFound,WorkKind,WorkState,WorkRevision,Error)) return false;
            PendingGeography=WorkFound && WorkKind==TEXT("world_construction_work");
            if (PendingGeography) BatchContext.Bindings.Add(FName(*(Prefix+TEXT("_work"))),Created[0]);
        }
        // A pending plan is not a Location. Source continuations consume the
        // actual world.construction_completed receipt after atomic publication.
        if (PendingGeography) continue;
        if (!Created.IsEmpty()) BatchContext.Bindings.Add(FName(*(Prefix+TEXT("_result"))),Created[0]);
        for (int32 ResultIndex=0;ResultIndex<Created.Num();++ResultIndex)
        {
            BatchContext.Bindings.Add(FName(*(Prefix+TEXT("_result_")+LexToString(ResultIndex))),Created[ResultIndex]);
            BatchContext.Bindings.Add(FName(*(Prefix+TEXT("_entity_")+LexToString(ResultIndex))),Created[ResultIndex]);
        }
    }
    Succeeded=true; return true;
}

bool FOGWorldStrategicRuntime::ApplyEffect(const FOGWorldStrategicEventEffect& Effect,
    const FOGStrategicRuleContext& C,const FOGEntityId& Cause,TArray<FOGEntityId>& Created,FString& Error)
{
    Created.Reset();
    if (!Clock.IsResolvingGameplayAction() || !Store.IsWriteTransactionActive() || C.WorldTick!=Clock.GetGameplayObservationTick())
    { Error=TEXT("Strategic effects require their exact canonical gameplay transaction."); return false; }
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Cause,Found,Event,Error) || !Found ||
        !ActualProducer(Event.EventType) || Event.WorldTick!=C.WorldTick)
    { if (Error.IsEmpty()) Error=TEXT("Strategic effect has no canonical authored phase receipt."); return false; }
    TSharedPtr<FJsonObject> P; if (!Parse(Effect.PayloadJson,P,Error)) return false;
    if (Effect.Kind==TEXT("character_advancement"))
    {
        FOGCharacterAdvancementRequest Request; Request.ActorId=C.ActorId;
        Request.SubjectId=Entity(P,TEXT("subject_id"),C); Request.RequestId=C.Bindings.FindRef(TEXT("effect"));
        Request.SourceEventId=Entity(P,TEXT("source_event_id"),C); FString Definition;
        if (!Request.SubjectId.IsValid() || !Request.SourceEventId.IsValid() || !Request.RequestId.IsValid() ||
            !P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid())
        { Error=TEXT("Autonomous development requires its actual individual, source receipt, request and installed definition."); return false; }
        Request.DefinitionId=FOGContentId(Definition);
        const TSharedPtr<FJsonObject>* Inputs=nullptr;
        if (P->HasField(TEXT("selections")))
        {
            if (!P->TryGetObjectField(TEXT("selections"),Inputs))
            { Error=TEXT("Development input selections require named canonical instances."); return false; }
            for (const auto& Pair:(*Inputs)->Values)
            {
                FString Value;
                if (Pair.Key.IsEmpty() || !Pair.Value || !Pair.Value->TryGetString(Value))
                { Error=TEXT("Development input selections require distinct source-owned role names."); return false; }
                const FName Role(*Pair.Key); const auto Id=FOGStrategicRuleExecution::ResolveEntity(Value.StartsWith(TEXT("$"))?Value.Mid(1):Value,C);
                if (Role.IsNone() || !Id.IsValid() || Request.Selections.Contains(Role))
                { Error=TEXT("A development role has no unambiguous canonical input instance."); return false; }
                Request.Selections.Add(Role,Id);
            }
        }
        if (!Request.ReadSkillInputs(P,TEXT("skill_inputs"),TEXT("skill_input_sequences"),Error)) return false;
        // The same service proves actual learned inputs, materials, source
        // event, ownership/delegated development, costs and live kit boundary.
        FOGCharacterAdvancementService Service(Store,Host,KitBoundary);
        FOGCharacterAdvancementQualification Qualification;
        if (!Service.Qualify(Request,C.WorldTick,Qualification,Error)) return false;
        if (!Qualification.bQualified)
        { Error=Qualification.Reason.IsEmpty()?TEXT("Actual development prerequisites have not been fulfilled."):Qualification.Reason; return false; }
        const FOGWorldStrategicEffectExecutor Executor=[this](const auto& Batch,const auto& Context,const auto& Source,
            bool& Applied,FString& Reason,FString& Failure)
        { return ApplyEffects(Batch,Context,Source,Applied,Reason,Failure); };
        bool Applied=false;
        if (!Service.Execute(Request,C.WorldTick,Executor,Applied,Error)) return false;
        if (!Applied)
        { Error=TEXT("The proposed development did not produce a new or replayed canonical learning result."); return false; }
        FOGWorldEvent Receipt;
        if (!Store.TryReadWorldEvent(Request.RequestId,Found,Receipt,Error) || !Found ||
            Receipt.EventType!=TEXT("character.advancement_applied") || Receipt.PrimaryEntity!=Request.SubjectId)
        { if (Error.IsEmpty()) Error=TEXT("The development executor returned no matching actual learning receipt."); return false; }
        Created.Add(Request.SubjectId); return true;
    }
    if (Effect.Kind==TEXT("character_skill_selection"))
    {
        FOGCharacterSkillSelectionRequest Request; Request.ActorId=C.ActorId;
        Request.SubjectId=Entity(P,TEXT("subject_id"),C); Request.RequestId=C.Bindings.FindRef(TEXT("effect"));
        const TSharedPtr<FJsonObject>* Selections=nullptr;
        if (!Request.SubjectId.IsValid() || !Request.RequestId.IsValid())
        { Error=TEXT("Learned technique selection needs an actual subject and source-authored selected states."); return false; }
        if (P->HasField(TEXT("selections")))
        {
            if (!P->TryGetObjectField(TEXT("selections"),Selections))
            { Error=TEXT("Learned selection maps actual skill IDs to explicit boolean states."); return false; }
            for (const auto& Pair:(*Selections)->Values)
            {
                bool Selected=false;
                if (!FOGContentId(Pair.Key).IsValid() || !Pair.Value || !Pair.Value->TryGetBool(Selected))
                { Error=TEXT("Learned selection maps actual skill IDs to explicit boolean states."); return false; }
                Request.Selections.Add(FOGContentId(Pair.Key),Selected);
            }
        }
        for (const TCHAR* Field:{TEXT("selected_skill_ids"),TEXT("deselected_skill_ids")})
        {
            if (!P->HasField(Field)) continue;
            const TArray<TSharedPtr<FJsonValue>>* Skills=nullptr;
            if (!P->TryGetArrayField(Field,Skills))
            { Error=TEXT("Ordered learned selection requires actual technique identities."); return false; }
            const bool Selected=FCString::Strcmp(Field,TEXT("selected_skill_ids"))==0;
            for (const auto& Value:*Skills)
            {
                FString Id;
                if (!Value || !Value->TryGetString(Id) || !FOGContentId(Id).IsValid() || Request.Selections.Contains(FOGContentId(Id)))
                { Error=TEXT("A technique cannot have duplicated or competing selection decisions."); return false; }
                Request.Selections.Add(FOGContentId(Id),Selected);
            }
        }
        bool Applied=false;
        if (!FOGCharacterSkillSelectionService(Store,Host,KitBoundary).Execute(Request,C.WorldTick,Applied,Error)) return false;
        if (!Applied) { Error=TEXT("The selected learned technique composition was not canonically applied."); return false; }
        Created.Add(Request.SubjectId); return true;
    }
    if (Effect.Kind==TEXT("domain_crystallize") || Effect.Kind==TEXT("domain_operation") || Effect.Kind==TEXT("domain_fusion"))
    {
        FString Definition;
        const auto Request=C.Bindings.FindRef(TEXT("effect"));
        if (!Request.IsValid() || !P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid())
        { Error=TEXT("Domain execution requires an exact installed definition and stable canonical request."); return false; }
        FOGDomainCoreService Service(Store);
        if (Effect.Kind==TEXT("domain_crystallize"))
        {
            FOGEntityId Core;
            if (!Service.Crystallize(C.ActorId,Entity(P,TEXT("territory_id"),C),FOGContentId(Definition),Request,C.WorldTick,Core,Error,Host)) return false;
            if (!Core.IsValid()) { Error=TEXT("The Domain genesis executor returned no actual Core identity."); return false; }
            Created.Add(Core); return true;
        }
        const auto Core=Entity(P,TEXT("core_id"),C),Target=Entity(P,TEXT("target_id"),C);
        if (Effect.Kind==TEXT("domain_operation"))
        {
            if (P->HasField(TEXT("concept_inputs")))
            {
                FOGDomainConceptConstructionRequest Construction; Construction.ActorId=C.ActorId; Construction.CoreId=Core;
                Construction.TargetId=Target; Construction.RequestId=Request; Construction.OperationId=FOGContentId(Definition);
                FOGContentId Concept;
                if (!Construction.ReadInputs(P,Error) || !FOGDomainConceptSynthesisService::Execute(Store,Host,Construction,C.WorldTick,Concept,Error)) return false;
                if (!Concept.IsValid()) { Error=TEXT("The Domain constructor returned no actual owned Concept identity."); return false; }
            }
            else if (!Service.ExecuteOperation(C.ActorId,Core,FOGContentId(Definition),Target,Request,C.WorldTick,Error,Host)) return false;
            Created.Add(Core); return true;
        }
        FOGDomainCoreFusionRecord Fusion;
        if (!Service.ResolveFusion(C.ActorId,Core,Target,FOGContentId(Definition),Request,C.WorldTick,Fusion,Error,Host)) return false;
        if (Fusion.ResultCoreId.IsValid()) Created.Add(Fusion.ResultCoreId);
        if (Fusion.FusionId.IsValid()) Created.Add(Fusion.FusionId);
        return true;
    }
    if (Effect.Kind==TEXT("sovereign_main_territory"))
    {
        const auto Territory=Entity(P,TEXT("territory_id"),C);
        if (!FOGSovereigntyService(Store).SetMainTerritory(C.ActorId,Territory,C.Bindings.FindRef(TEXT("effect")),C.WorldTick,Error)) return false;
        Created.Add(Territory); return true;
    }
    if (Effect.Kind==TEXT("sovereign_delegation"))
    {
        FOGSovereignDelegationRequest Request; Request.RequestId=C.Bindings.FindRef(TEXT("effect")); Request.SuperiorRulerId=C.ActorId;
        Request.SubordinateRulerId=Entity(P,TEXT("subordinate_id"),C); Request.ConsentEventId=Entity(P,TEXT("consent_event_id"),C);
        const TArray<TSharedPtr<FJsonValue>>* TerritoryIds=nullptr;
        if (!Request.RequestId.IsValid() || (P->HasField(TEXT("territory_ids")) && !P->TryGetArrayField(TEXT("territory_ids"),TerritoryIds)))
        { Error=TEXT("Sovereign delegation requires a stable request and an explicit canonical territory array."); return false; }
        if (!Entities(P,TEXT("territory_ids"),C,Request.TerritoryIds,Error)) return false;
        if (P->HasField(TEXT("revoke")) && !P->TryGetBoolField(TEXT("revoke"),Request.bRevoke))
        { Error=TEXT("Delegation revocation must be an explicit authored boolean."); return false; }
        const TArray<TSharedPtr<FJsonValue>>* Permissions=nullptr;
        if (P->HasField(TEXT("permissions")))
        {
            if (!P->TryGetArrayField(TEXT("permissions"),Permissions))
            { Error=TEXT("Delegation requires explicit installed operation permissions."); return false; }
            for (const auto& Value:*Permissions)
            {
                FString Name;
                if (!Value || !Value->TryGetString(Name) || FName(*Name).IsNone())
                { Error=TEXT("A delegated operation permission is invalid."); return false; }
                Request.Permissions.AddUnique(FName(*Name));
            }
        }
        const TSharedPtr<FJsonObject>* Terms=nullptr;
        if (P->HasField(TEXT("authority_terms")))
        {
            if (!P->TryGetObjectField(TEXT("authority_terms"),Terms))
            { Error=TEXT("Delegated authority terms must be the installed source's structured terms."); return false; }
            Request.AuthorityTermsJson=Json(*Terms);
        }
        if (!FOGSovereigntyService(Store).SetDelegation(Request,C.WorldTick,Error)) return false;
        Created.Add(Request.SubordinateRulerId); return true;
    }
    if (!ReceiptKind(Effect.Kind).IsNone())
    {
        TSharedPtr<FJsonObject> Receipt; if (!Parse(Event.PayloadJson,Receipt,Error)) return false;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Receipt->TryGetArrayField(ReceiptKind(Effect.Kind).ToString(),Rows)) { Error=TEXT("Strategic phase did not retain its resolved consequence operands."); return false; }
        for (int32 I=0;I<Rows->Num();++I)
        {
            if (Effect.Kind==TEXT("territorial_outcomes"))
            {
                FOGTerritoryClaimRecord Claim;
                if (!FOGTerritoryControlService(Store).ApplyResolvedOutcome(Cause,I,C.WorldTick,
                    FOGStrategicRuleExecution::CalendarResolver(Clock.GetPolicy().MakeCalendarElapsedResolver()),Claim,Error)) return false;
                if (Claim.ClaimId.IsValid()) Created.AddUnique(Claim.ClaimId);
            }
            else if (Effect.Kind==TEXT("facility_outcomes"))
            { FOGEntityId ReceiptId; if (!FOGProjectService(Store).ApplyFacilityOutcome(Cause,I,C.WorldTick,ReceiptId,Error)) return false; }
            else if (Effect.Kind==TEXT("geography_outcomes"))
            { if (!FOGRealityGraphService(Store).ApplyGeographyOutcome(Cause,I,C.WorldTick,Error)) return false; }
            else
            {
                FOGEntityId Individual;
                if (!FOGCharacterWorldStateService(Store).GenerateIndividual(Cause,I,C.WorldTick,Individual,Error,Host)) return false;
                Created.Add(Individual);
            }
        }
        return true;
    }
    if (Effect.Kind==TEXT("world_construction"))
    {
        FOGWorldConstructionRequest Request; Request.RequestId=C.Bindings.FindRef(TEXT("effect"));
        Request.ParentLocationId=Entity(P,TEXT("parent_location_id"),C);
        Request.RealityId=Entity(P,TEXT("reality_id"),C); Request.TimeDomainId=Entity(P,TEXT("time_domain_id"),C);
        Request.CauseEventId=Cause; FString Definition;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !Exact(P,TEXT("seed"),Request.Seed,Error))
        { if (Error.IsEmpty()) Error=TEXT("Geographic construction requires its exact installed source and stable seed."); return false; }
        Request.DefinitionId=FOGContentId(Definition);
        return FOGWorldConstructionService::Construct(Store,Host,Request,C,Created,Error);
    }
    if (Effect.Kind==TEXT("ecology_population"))
        return FOGWorldExplorationService(Store).ApplyPopulationEffect(P,C,Cause,Created,Error,Host);
    if (Effect.Kind==TEXT("civilization_development"))
    {
        FString Definition; TMap<FName,FOGEntityId> Roles;
        const auto Civilization=Entity(P,TEXT("civilization_id"),C),Territory=Entity(P,TEXT("territory_id"),C);
        if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
            !Civilization.IsValid() || !Territory.IsValid() ||
            !FOGCivilizationLogisticsService::DecodeSettlementRoles(P,&C,Roles,Error))
        { if (Error.IsEmpty()) Error=TEXT("Civilization formation needs actual civilization, Territory, program and settlement roles."); return false; }
        // An admitted source event may establish a society without a player
        // standing order. Enrollment grants no resources or sovereignty.
        if (P->HasField(TEXT("constructed_settlement_roles_v1")))
        {
            if (!OGSettlementCharter::Enroll(Store,C,Cause,P,Civilization,Territory,FOGContentId(Definition),Roles,Error)) return false;
        }
        else if (!FOGCivilizationLogisticsService(Store).BeginCivilizationDevelopment(Civilization,Territory,
            FOGContentId(Definition),C.WorldTick,Error,Roles)) return false;
        Created.Add(Civilization); return true;
    }
    if (Effect.Kind==TEXT("world_surface_alteration"))
    {
        FOGWorldSurfaceAlterationRequest Request; Request.RequestId=C.Bindings.FindRef(TEXT("effect"));
        Request.ConstructionId=Entity(P,TEXT("construction_id"),C);
        Request.LocationId=Entity(P,TEXT("location_id"),C); Request.CauseEventId=Cause;
        FString Definition;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !(Request.DefinitionId=FOGContentId(Definition)).IsValid())
        { Error=TEXT("Terrain alteration requires its exact installed source definition."); return false; }
        FOGEntityId Receipt;
        if (!FOGWorldSurfaceService::Alter(Store,Host,Request,C,Receipt,Error)) return false;
        Created.Add(Request.LocationId); Created.Add(Request.RequestId); return true;
    }
    if (Effect.Kind==TEXT("acquisition"))
    {
        FString Rule; if (!P->TryGetStringField(TEXT("definition_id"),Rule) || !FOGContentId(Rule).IsValid())
        { Error=TEXT("Acquisition consequence requires its exact installed execution definition."); return false; }
        auto Ruler=Entity(P,TEXT("ruler_id"),C); if (!Ruler.IsValid()) Ruler=C.ActorId;
        const auto Request=C.Bindings.FindRef(TEXT("effect")); bool Applied=false;
        TArray<FOGGachaPullResult> Results;
        if (!FOGGachaService(Store,Host).ExecuteAuthored(FOGContentId(Rule),Ruler,Cause,Request,C.WorldTick,Applied,Results,Error)) return false;
        if (!Applied) { Error=TEXT("No configured acquisition is currently legal and affordable for the actual Ruler."); return false; }
        for (const auto& Result:Results) Created.Add(Result.ManifestationId);
        return true;
    }
    if (Effect.Kind==TEXT("resource_transfer"))
    {
        const auto From=Entity(P,TEXT("from"),C),To=Entity(P,TEXT("to"),C);
        FString Resource; int64 Amount=0,Source=0,Destination=0;
        if (!From.IsValid() || !To.IsValid() || !P->TryGetStringField(TEXT("resource_id"),Resource) ||
            !FOGContentId(Resource).IsValid() || !Exact(P,TEXT("amount"),Amount,Error) || Amount<=0) return false;
        if (!Store.TryReadResourceBalance(From,FOGContentId(Resource),Found,Source,Error,C.WorldTick)) return false;
        if (!Found || Source<Amount) { Error=TEXT("Strategic transfer cannot manufacture unavailable stock."); return false; }
        if (From==To) return true;
        if (!Store.TryReadResourceBalance(To,FOGContentId(Resource),Found,Destination,Error,C.WorldTick) || Destination>MAX_int64-Amount) return false;
        return Store.SetResourceBalance(From,FOGContentId(Resource),Source-Amount,Error,C.WorldTick) &&
            Store.SetResourceBalance(To,FOGContentId(Resource),Destination+Amount,Error,C.WorldTick);
    }
    if (Effect.Kind==TEXT("core_outcome"))
    {
        const auto Core=Entity(P,TEXT("core_id"),C); FString Operation;
        if (!Core.IsValid() || !P->TryGetStringField(TEXT("operation_id"),Operation) || !FOGContentId(Operation).IsValid()) return false;
        return FOGDomainCoreService(Store).ExecuteOperation(C.ActorId,Core,FOGContentId(Operation),Entity(P,TEXT("target_id"),C),
            C.Bindings.FindRef(TEXT("effect")),C.WorldTick,Error,Host);
    }
    if (Effect.Kind==TEXT("exploration_action"))
    {
        FOGWorldExplorationRequest Request; Request.RequestId=C.Bindings.FindRef(TEXT("effect"));
        Request.ActorId=Entity(P,TEXT("actor_id"),C); if (!Request.ActorId.IsValid()) Request.ActorId=C.ActorId;
        Request.OwnerId=Entity(P,TEXT("owner_id"),C); if (!Request.OwnerId.IsValid()) Request.OwnerId=C.ActorId;
        Request.TargetId=Entity(P,TEXT("target_id"),C); Request.CauseEventId=Cause;
        FString Definition; if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        Request.DefinitionId=FOGContentId(Definition); FOGEntityId Operation; int64 Due=-1;
        if (!FOGWorldExplorationService(Store).Begin(Request,C.WorldTick,Operation,Due,Error,Host)) return false;
        Created.Add(Operation); return true;
    }
    if (Effect.Kind==TEXT("object_action") || Effect.Kind==TEXT("object_work"))
    {
        FString Definition; if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        auto* Library=UOGDefinitionLibrary::Get(); const auto* D=Library?Cast<UOGObjectActionDefinition>(
            Library->Resolve(TEXT("object_action"),FOGContentId(Definition))):nullptr;
        if (!D || (Effect.Kind==TEXT("object_work") && D->Work.DurationTicks<=0))
        { Error=TEXT("An object work effect requires its exact installed timed recipe or service."); return false; }
        FOGObjectActionContext Object; Object.RulerId=C.Bindings.FindRef(TEXT("effect_authority"));
        if (!Object.RulerId.IsValid()) Object.RulerId=C.ActorId;
        Object.SourceEventId=Cause;
        Object.InteractorEntityId=Entity(P,TEXT("interactor_id"),C);
        if (!Object.InteractorEntityId.IsValid()) Object.InteractorEntityId=C.ActorId;
        Object.CounterpartyId=Entity(P,TEXT("counterparty_id"),C); Object.SelectedItemId=Entity(P,TEXT("selected_item_id"),C);
        Object.HealthRecipientId=Entity(P,TEXT("health_recipient_id"),C);
        Object.PracticingManifestationId=Entity(P,TEXT("practicing_manifestation_id"),C);
        Object.CraftingManifestationId=Entity(P,TEXT("crafting_manifestation_id"),C);
        FOGObjectActionService Service(Store); FOGObjectActionPreview Quote;
        if (!Service.Preview(*D,Object,C.WorldTick,Quote,Error)) return false;
        if (!Quote.bCanApply) { Error=FString::Join(Quote.MissingRequirements,TEXT(" ")); return false; }
        const FOGWorldStrategicEffectExecutor Executor=
            [this](const auto& Batch,const auto& Context,const auto& Source,bool& Applied,FString& Reason,FString& E)
            { return ApplyEffects(Batch,Context,Source,Applied,Reason,E); };
        bool Already=false; FOGEntityId Project;
        if (!Service.Execute(*D,Quote,C.Bindings.FindRef(TEXT("effect")),C.WorldTick,Executor,&Clock,Already,Created,Project,Error)) return false;
        if (Project.IsValid()) Created.Insert(Project,0);
        return true;
    }
    if (Effect.Kind==TEXT("project"))
    {
        FString Definition;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        auto* Library=UOGDefinitionLibrary::Get();
        const auto* D=Library?Cast<UOGTerritoryProjectDefinition>(Library->Resolve(UOGTerritoryProjectDefinition::DefinitionSystem(),FOGContentId(Definition))):nullptr;
        if (!D) { Error=TEXT("Strategic construction requires its exact installed Project definition."); return false; }
        FOGEntityId Project,Schedule; FOGFoundationStrategicRuntime Runtime(Store);
        if (!D->Issue(Store,Runtime,C.ActorId,Entity(P,TEXT("territory_id"),C),C.WorldTick,Project,Schedule,Error,&Clock)) return false;
        Created.Add(Project); return true;
    }
    if (Effect.Kind==TEXT("project_interrupt"))
    {
        bool Cancel=false; FString Reason; P->TryGetBoolField(TEXT("cancel"),Cancel); P->TryGetStringField(TEXT("reason"),Reason);
        return FOGProjectService(Store).InterruptProject(Entity(P,TEXT("project_id"),C),Cause,C.WorldTick,Cancel,Reason,Error);
    }
    if (Effect.Kind==TEXT("military_operation"))
    {
        FOGMilitaryOperationRequest Request; Request.IssuerId=C.ActorId;
        Request.WarId=Entity(P,TEXT("war_id"),C); Request.FrontId=Entity(P,TEXT("front_id"),C);
        Request.TerritoryId=Entity(P,TEXT("territory_id"),C); Request.LocationId=Entity(P,TEXT("location_id"),C);
        Request.OrderId=Entity(P,TEXT("order_id"),C); FString Definition,Objective;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        Request.DefinitionId=FOGContentId(Definition); if (P->TryGetStringField(TEXT("objective_id"),Objective)) Request.ObjectiveId=FOGContentId(Objective);
        if (!OGMilitaryObjectives::ReadIntent(P,Request,Error)) return false;
        if (!Entities(P,TEXT("army_ids"),C,Request.ArmyIds,Error) || !Entities(P,TEXT("opposing_army_ids"),C,Request.OpposingArmyIds,Error) ||
            !Entities(P,TEXT("facility_ids"),C,Request.FacilityIds,Error)) return false;
        FOGEntityId Operation; int64 Due=-1;
        if (!FOGFactionWarService(Store).StartMilitaryOperation(Request,C.WorldTick,Operation,Due,Error)) return false;
        Created.Add(Operation); return true;
    }
    if (Effect.Kind==TEXT("shipment"))
    {
        FOGShipmentRequest Request; Request.OwnerId=C.ActorId;
        Request.ProviderId=Entity(P,TEXT("provider_id"),C); Request.DestinationOwnerId=Entity(P,TEXT("destination_owner_id"),C);
        Request.MovingArmyId=Entity(P,TEXT("moving_army_id"),C); Request.ReinforceArmyId=Entity(P,TEXT("reinforce_army_id"),C);
        Request.SourceOwnerId=Entity(P,TEXT("source_owner_id"),C);
        if (!Entities(P,TEXT("route_ids"),C,Request.RouteIds,Error) || !Costs(P,TEXT("cargo"),Request.Cargo,Error) ||
            !PhysicalCargo(P,C,Request.PhysicalCargo,Error)) return false;
        FOGEntityId Shipment; int64 Due=-1;
        if (!FOGCivilizationLogisticsService(Store).StartShipment(Request,C.WorldTick,Shipment,Due,Error)) return false;
        Created.Add(Shipment); return true;
    }
    if (Effect.Kind==TEXT("dispatch"))
    {
        FString Definition;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        auto* Library=UOGDefinitionLibrary::Get();
        const auto* D=Library?Cast<UOGGatheringDispatchDefinition>(Library->Resolve(TEXT("gathering_dispatch"),FOGContentId(Definition))):nullptr;
        if (!D) { Error=TEXT("Autonomous Dispatch requires its actual installed mission definition."); return false; }
        FOGGatheringDispatch Service(Store); FOGGatheringDispatchQuote Quote;
        TArray<FOGEntityId> Participants;
        if (!Entities(P,TEXT("participants"),C,Participants,Error)) return false;
        const auto Territory=Entity(P,TEXT("territory_id"),C);
        if (P->HasField(TEXT("participants")))
        { if (!Service.PreviewParty(*D,C.ActorId,Territory,Participants,C.WorldTick,Quote,Error)) return false; }
        else if (!Service.SelectParty(*D,C.ActorId,Territory,C.WorldTick,Quote,Error)) return false;
        if (!Quote.bCanStart) { Error=Quote.Reason; return false; }
        const auto Request=C.Bindings.FindRef(TEXT("effect"));
        if (!Service.Start(Quote,Request,Clock,Error)) return false;
        FOGWorldEvent Started; TSharedPtr<FJsonObject> Receipt;
        if (!Store.TryReadWorldEvent(Request,Found,Started,Error) || !Found || Started.PrimaryEntity!=C.ActorId ||
            Started.WorldTick!=C.WorldTick || !Parse(Started.PayloadJson,Receipt,Error)) return false;
        const auto Dispatch=Entity(Receipt,TEXT("dispatch_id"),C);
        FOGDispatchRecord Issued;
        if (!Dispatch.IsValid() || !Store.TryReadDispatch(Dispatch,Found,Issued,Error) || !Found || Issued.OwnerEntityId!=C.ActorId)
        { Error=TEXT("Dispatch creation did not produce its actual canonical order receipt."); return false; }
        Created.Add(Dispatch); return true;
    }
    if (Effect.Kind==TEXT("faction_relation"))
    {
        const auto A=Entity(P,TEXT("source_faction"),C),B=Entity(P,TEXT("target_faction"),C);
        FOGFactionRecord Faction; if (!Store.TryReadFaction(A,Found,Faction,Error) || !Found || Faction.LeaderRulerId!=C.ActorId)
        { Error=TEXT("Autonomous geopolitical response requires the actual faction leader."); return false; }
        FString Relation; bool Active=true; P->TryGetStringField(TEXT("relation"),Relation); P->TryGetBoolField(TEXT("active"),Active);
        FOGFactionWarService Service(Store);
        if (Relation==TEXT("alliance")) return Active?Service.FormAlliance(A,B,C.WorldTick,Error):Service.BreakAlliance(A,B,C.WorldTick,Error);
        if (Relation==TEXT("support")) return Service.SetSupport(A,B,Active,C.WorldTick,Error);
        if (Relation==TEXT("subordination")) return Service.SetSubordination(A,B,Active,C.WorldTick,Error);
        if (Relation==TEXT("war"))
        {
            FString Objective; if (!P->TryGetStringField(TEXT("objective"),Objective)) return false;
            FOGEntityId War;
            if (!Service.DeclareWar(A,B,FName(*Objective),Entity(P,TEXT("target_id"),C),C.WorldTick,War,Error)) return false;
            Created.Add(War); return true;
        }
        Error=TEXT("The authored geopolitical response is unsupported."); return false;
    }
    if (Effect.Kind==TEXT("individual_rule") || Effect.Kind==TEXT("relationship_rule"))
    {
        FString Rule; if (!P->TryGetStringField(TEXT("rule_id"),Rule) || !FOGContentId(Rule).IsValid()) return false;
        const FOGWorldStrategicEffectExecutor Executor=[this](const auto& Effects,const auto& Context,const auto& Source,bool& Applied,FString& Reason,FString& Failure)
        { return ApplyEffects(Effects,Context,Source,Applied,Reason,Failure); };
        bool Applied=false; FOGCharacterWorldStateService Service(Store);
        const bool Ok=Effect.Kind==TEXT("individual_rule")?
            Service.ApplyIndividualRule(Entity(P,TEXT("entity_id"),C),FOGContentId(Rule),Cause,C.Bindings.FindRef(TEXT("effect")),C.WorldTick,Executor,Applied,Error,Host):
            Service.ApplyRelationshipRule(FOGContentId(Rule),Cause,C.Bindings.FindRef(TEXT("effect")),C.WorldTick,Executor,Applied,Error,Host);
        if (!Ok) return false;
        if (!Applied) { Error=TEXT("The actual individual or relationship circumstances did not satisfy the authored rule."); return false; }
        return true;
    }
    if (Effect.Kind==TEXT("individual_autonomy"))
    {
        FString Definition; if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid()) return false;
        auto Bindings=MakeShared<FJsonObject>(); const TSharedPtr<FJsonObject>* Authored=nullptr;
        if (P->TryGetObjectField(TEXT("bindings"),Authored))
            for (const auto& Binding:(*Authored)->Values)
            {
                FString Value; if (!Binding.Value || !Binding.Value->TryGetString(Value)) return false;
                const auto Bound=FOGStrategicRuleExecution::ResolveEntity(Value.StartsWith(TEXT("$"))?Value.Mid(1):Value,C);
                if (!Bound.IsValid()) { Error=TEXT("Individual autonomy has an unresolved canonical binding."); return false; }
                Bindings->SetStringField(Binding.Key,Bound.ToString());
            }
        FOGEntityId Runtime;
        if (!FOGIndividualAutonomyService(Store).BeginProfile(Entity(P,TEXT("individual_id"),C),C.ActorId,FOGContentId(Definition),
            Json(Bindings),Cause,C.WorldTick,Runtime,Error,Host)) return false;
        Created.Add(Runtime); return true;
    }
    if (Effect.Kind==TEXT("knowledge_profile"))
    {
        FString Definition; if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid()) return false;
        FOGEntityId Runtime;
        if (!FOGCharacterWorldStateService(Store).BeginKnowledgeProfile(Entity(P,TEXT("owner_id"),C),FOGContentId(Definition),C.WorldTick,Runtime,Error,Host)) return false;
        Created.Add(Runtime); return true;
    }
    if (Effect.Kind==TEXT("knowledge_observe"))
    {
        FString Definition; if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid()) return false;
        auto Source=Entity(P,TEXT("source_event_id"),C); if (!Source.IsValid()) Source=Cause;
        bool Changed=false;
        return FOGCharacterWorldStateService(Store).ObserveKnowledge(Entity(P,TEXT("observer_id"),C),FOGContentId(Definition),Source,C.WorldTick,Changed,Error,Host);
    }
    if (Effect.Kind==TEXT("knowledge_communicate"))
    {
        FString Definition,Fact; FOGKnowledgeCommunicationRequest Request;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
            !P->TryGetStringField(TEXT("fact_key"),Fact) || Fact.IsEmpty()) return false;
        Request.DefinitionId=FOGContentId(Definition); Request.FactKey=FName(*Fact); Request.RequestId=C.Bindings.FindRef(TEXT("effect"));
        Request.SenderId=Entity(P,TEXT("sender_id"),C); Request.RecipientId=Entity(P,TEXT("recipient_id"),C);
        Request.SubjectId=Entity(P,TEXT("subject_id"),C); Request.InterpreterId=Entity(P,TEXT("interpreter_id"),C);
        Request.DeliveryReceiptId=Entity(P,TEXT("delivery_receipt_id"),C);
        Request.CarrierEntityId=Entity(P,TEXT("carrier_id"),C);
        FOGEntityId Transmission; int64 Due=MAX_int64;
        if (!FOGCharacterWorldStateService(Store).CommunicateKnowledge(Request,C.WorldTick,Transmission,Due,Error,Host)) return false;
        Created.Add(Transmission); return true;
    }
    if (Effect.Kind==TEXT("memory_operation"))
    {
        FString Definition; if (!P->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid()) return false;
        TArray<FOGEntityId> Memories; if (!Entities(P,TEXT("memory_ids"),C,Memories,Error)) return false;
        auto Source=Entity(P,TEXT("source_event_id"),C); if (!Source.IsValid()) Source=Cause;
        FOGEntityId Memory;
        if (!FOGCharacterWorldStateService(Store).ApplyMemoryOperation(Entity(P,TEXT("owner_id"),C),Memories,FOGContentId(Definition),Source,
            C.Bindings.FindRef(TEXT("effect")),C.WorldTick,Memory,Error,Host)) return false;
        if (Memory.IsValid()) Created.Add(Memory); return true;
    }
    if (Effect.Kind==TEXT("knowledge"))
    {
        FOGKnowledgeFactRecord Fact; Fact.OwnerEntityId=Entity(P,TEXT("owner_id"),C); if (!Fact.OwnerEntityId.IsValid()) Fact.OwnerEntityId=C.ActorId;
        Fact.SubjectEntityId=Entity(P,TEXT("subject_id"),C); FString Key,Belief; int64 Confidence=0;
        if (!P->TryGetStringField(TEXT("fact_key"),Key) || !P->TryGetStringField(TEXT("belief_state"),Belief) ||
            !Exact(P,TEXT("confidence_bps"),Confidence,Error) || Confidence<0 || Confidence>10000) return false;
        const TSharedPtr<FJsonObject>* Value=nullptr;
        if (!P->TryGetObjectField(TEXT("value"),Value)) return false;
        Fact.FactKey=FName(*Key); Fact.BeliefState=FName(*Belief); Fact.ConfidenceBps=static_cast<int32>(Confidence); Fact.ValueJson=Json(*Value);
        Fact.LearnedWorldTick=Fact.UpdatedWorldTick=Fact.EvidenceWorldTick=C.WorldTick; Fact.bHasEvidenceWorldTick=true;
        Fact.SourceEntityId=Event.PrimaryEntity; Fact.SourceEventId=C.Bindings.FindRef(TEXT("effect"));
        FString Language; if (P->TryGetStringField(TEXT("language_id"),Language)) Fact.LanguageContextId=FOGContentId(Language);
        auto Projection=MakeShared<FJsonObject>(); Projection->SetStringField(TEXT("owner_id"),Fact.OwnerEntityId.ToString());
        Projection->SetStringField(TEXT("subject_id"),Fact.SubjectEntityId.ToString()); Projection->SetStringField(TEXT("fact_key"),Fact.FactKey.ToString());
        Projection->SetStringField(TEXT("value_json"),Fact.ValueJson); Projection->SetStringField(TEXT("belief_state"),Fact.BeliefState.ToString());
        Projection->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps); Projection->SetStringField(TEXT("source_entity_id"),Fact.SourceEntityId.ToString());
        Projection->SetStringField(TEXT("learned_tick"),LexToString(Fact.LearnedWorldTick));
        Projection->SetStringField(TEXT("updated_tick"),LexToString(Fact.UpdatedWorldTick));
        Projection->SetStringField(TEXT("evidence_tick"),LexToString(Fact.EvidenceWorldTick)); Projection->SetBoolField(TEXT("accessible"),true);
        Projection->SetStringField(TEXT("language_id"),Fact.LanguageContextId.ToString());
        auto Proof=MakeShared<FJsonObject>(); Proof->SetObjectField(TEXT("knowledge_fact"),Projection);
        Proof->SetStringField(TEXT("cause_event_id"),Cause.ToString()); Proof->SetStringField(TEXT("observed_event_id"),Cause.ToString());
        FOGWorldEvent Assertion; Assertion.EventId=Fact.SourceEventId; Assertion.EventType=TEXT("knowledge.assertion_resolved");
        Assertion.PrimaryEntity=Fact.OwnerEntityId; Assertion.WorldTick=C.WorldTick; Assertion.RelatedEntities.Add(Cause);
        if (Fact.SubjectEntityId.IsValid()) Assertion.RelatedEntities.AddUnique(Fact.SubjectEntityId);
        if (Fact.SourceEntityId.IsValid()) Assertion.RelatedEntities.AddUnique(Fact.SourceEntityId);
        Assertion.PayloadJson=Json(Proof);
        return Store.AppendWorldEvent(Assertion,Error) && Store.UpsertKnowledgeFact(Fact,Error);
    }
    if (Effect.Kind==TEXT("world_state"))
    {
        const auto Subject=Entity(P,TEXT("subject_id"),C); FName Kind; FString Text; int64 Revision=0;
        if (!Store.TryReadEntity(Subject,Found,Kind,Text,Revision,Error) || !Found) return false;
        TSharedPtr<FJsonObject> State; const TSharedPtr<FJsonObject>* Changes=nullptr;
        if (!Parse(Text,State,Error) || !P->TryGetObjectField(TEXT("changes"),Changes)) return false;
        const TSharedPtr<FJsonObject>* Existing=nullptr;
        auto Strategic=State->TryGetObjectField(TEXT("strategic_state"),Existing)?*Existing:MakeShared<FJsonObject>();
        for (const auto& Change:(*Changes)->Values) Strategic->SetField(Change.Key,Change.Value);
        Strategic->SetStringField(TEXT("source_event_id"),Cause.ToString()); Strategic->SetStringField(TEXT("updated_world_tick"),LexToString(C.WorldTick));
        State->SetObjectField(TEXT("strategic_state"),Strategic);
        return Store.UpsertEntity(Subject,Kind,C.WorldTick,Json(State),Error);
    }
    Error=TEXT("The authored World event effect has no canonical execution adapter."); return false;
}
