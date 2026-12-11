#include "World/OGEquipmentDevelopmentService.h"
#include "World/OGEquipmentBehaviorDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGPhysicalItemStack.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Combat/OGCombatVitalityService.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out.IsValid()) return true;
    Error=TEXT("The item's retained development or provenance is not a structured record."); return false;
}
FString Json(const TSharedPtr<FJsonObject>& Value)
{ FString Text; FJsonSerializer::Serialize(Value.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
FOGEntityId Id(const TSharedPtr<FJsonObject>& Value,const TCHAR* Field)
{ FString Text; FGuid Guid; if (Value && Value->TryGetStringField(Field,Text)) FGuid::Parse(Text,Guid); return FOGEntityId(Guid); }
FOGEntityId Stable(const FString& Text)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
bool Exact(const TSharedPtr<FJsonObject>& Value,const TCHAR* Field,int64& Out)
{ FString Text; return Value && Value->TryGetStringField(Field,Text) && LexTryParseString(Out,*Text) && Text==LexToString(Out); }
bool ObjectField(const TSharedPtr<FJsonObject>& Root,const TCHAR* Field,TSharedPtr<FJsonObject>& Out)
{ const TSharedPtr<FJsonObject>* Value=nullptr; if (!Root || !Root->TryGetObjectField(Field,Value) || !Value || !Value->IsValid()) return false; Out=*Value; return true; }
FOGDefinitionReference Reference(FName System,const FOGContentId& Value)
{ FOGDefinitionReference Ref; Ref.System=System; Ref.Id=Value; return Ref; }
void AddSource(TArray<FOGDefinitionReference>& Sources,const FOGDefinitionReference& Ref)
{
    if (!Sources.ContainsByPredicate([&](const auto& Value)
        {return Value.System==Ref.System && Value.Id==Ref.Id && Value.MinimumVersion==Ref.MinimumVersion;})) Sources.Add(Ref);
}
TSharedPtr<FJsonObject> RefJson(const FOGDefinitionReference& Ref)
{
    auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("system"),Ref.System.ToString());
    Value->SetStringField(TEXT("id"),Ref.Id.ToString()); Value->SetNumberField(TEXT("minimum_version"),Ref.MinimumVersion); return Value;
}
TSharedPtr<FJsonObject> ItemJson(const FOGItemInstanceRecord& Item)
{
    auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("item_id"),Item.ItemId.ToString());
    Value->SetStringField(TEXT("object_id"),Item.DefinitionId.ToString()); Value->SetStringField(TEXT("owner_id"),Item.OwnerEntityId.ToString());
    Value->SetStringField(TEXT("rank_id"),Item.CurrentRankId.ToString()); Value->SetStringField(TEXT("quality_id"),Item.QualityId.ToString());
    Value->SetStringField(TEXT("created_world_tick"),LexToString(Item.CreatedWorldTick));
    Value->SetStringField(TEXT("durability_json"),Item.DurabilityStateJson); Value->SetStringField(TEXT("evolution_json"),Item.EvolutionStateJson);
    Value->SetStringField(TEXT("history_json"),Item.HistoryStateJson); return Value;
}
bool ReadItem(const TSharedPtr<FJsonObject>& Value,FOGItemInstanceRecord& Out)
{
    FString Object,Rank,Quality;
    Out.ItemId=Id(Value,TEXT("item_id")); Out.OwnerEntityId=Id(Value,TEXT("owner_id"));
    if (!Out.ItemId.IsValid() || !Value->TryGetStringField(TEXT("object_id"),Object) ||
        !Value->TryGetStringField(TEXT("rank_id"),Rank) || !Value->TryGetStringField(TEXT("quality_id"),Quality) ||
        !Exact(Value,TEXT("created_world_tick"),Out.CreatedWorldTick) || Out.CreatedWorldTick<0 ||
        !Value->TryGetStringField(TEXT("durability_json"),Out.DurabilityStateJson) ||
        !Value->TryGetStringField(TEXT("evolution_json"),Out.EvolutionStateJson) ||
        !Value->TryGetStringField(TEXT("history_json"),Out.HistoryStateJson)) return false;
    Out.DefinitionId=FOGContentId(Object); Out.CurrentRankId=FOGContentId(Rank); Out.QualityId=FOGContentId(Quality);
    return Out.DefinitionId.IsValid();
}
TSharedPtr<FJsonObject> Contract(const UOGEquipmentDevelopmentDefinition& Rule)
{
    auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("object_id"),Rule.ObjectId.ToString());
    Value->SetStringField(TEXT("source"),Rule.OriginalSourceReference); Value->SetNumberField(TEXT("kind"),static_cast<int32>(Rule.Kind));
    Value->SetStringField(TEXT("required_stage"),Rule.RequiredStageId.ToString()); Value->SetStringField(TEXT("result_stage"),Rule.ResultStageId.ToString());
    Value->SetStringField(TEXT("requirements"),Rule.RequirementsJson); Value->SetNumberField(TEXT("source_witness"),static_cast<int32>(Rule.SourceWitness));
    Value->SetStringField(TEXT("minimum_affinity"),LexToString(Rule.MinimumAffinity)); Value->SetStringField(TEXT("affinity_milestone"),Rule.RequiredAffinityMilestoneId.ToString());
    Value->SetNumberField(TEXT("affinity_with"),static_cast<int32>(Rule.AffinityWith)); Value->SetStringField(TEXT("bestowed_name"),Rule.BestowedName.ToString());
    TArray<TSharedPtr<FJsonValue>> Types,Inputs,Skills,Added,Removed;
    for (const auto& Type:Rule.AcceptedSourceEventTypes) Types.Add(MakeShared<FJsonValueString>(Type.ToString()));
    for (const auto& Input:Rule.Constituents)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetNumberField(TEXT("recipe_input_index"),Input.RecipeInputIndex);
        Row->SetStringField(TEXT("relation"),Input.RelationKind.ToString()); Row->SetBoolField(TEXT("entire_instance"),Input.bRequireEntireInstance);
        Row->SetStringField(TEXT("requirements"),Input.RequirementsJson); Inputs.Add(MakeShared<FJsonValueObject>(Row));
    }
    for (const auto& Skill:Rule.RequiredSkills)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("skill_id"),Skill.SkillId.ToString());
        Row->SetStringField(TEXT("state"),Skill.LearnedState.ToString()); Skills.Add(MakeShared<FJsonValueObject>(Row));
    }
    for (const auto& Ref:Rule.AddBehaviors) Added.Add(MakeShared<FJsonValueObject>(RefJson(Ref)));
    for (const auto& Ref:Rule.RemoveBehaviors) Removed.Add(MakeShared<FJsonValueString>(Ref.ToString()));
    Value->SetArrayField(TEXT("source_types"),Types); Value->SetArrayField(TEXT("constituents"),Inputs); Value->SetArrayField(TEXT("skills"),Skills);
    Value->SetArrayField(TEXT("add_behaviors"),Added); Value->SetArrayField(TEXT("remove_behaviors"),Removed);
    // Keep the exact historical same-model contract unchanged.
    if (Rule.ResultObjectId.IsValid()) Value->SetStringField(TEXT("result_object_id"),Rule.ResultObjectId.ToString());
    return Value;
}
UOGEquipmentDevelopmentDefinition* Definition(const UOGObjectActionDefinition& Action,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Installed=Library?Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),Action.DefinitionId)):nullptr;
    auto* Rule=Library?Cast<UOGEquipmentDevelopmentDefinition>(Library->Resolve(Action.ItemDevelopment.System,Action.ItemDevelopment.Id)):nullptr;
    if (!Installed || Installed->Fingerprint()!=Action.Fingerprint() || Action.Kind!=EOGObjectActionKind::Enhance ||
        Action.ItemDevelopment.System!=UOGEquipmentDevelopmentDefinition::SystemId() || !Rule ||
        Rule->ObjectId!=Action.SubjectObjectId || !Rule->ValidateDefinition(Error) ||
        !Rule->ValidateResolvedReferences([&](FName System,const FOGContentId& Ref){return Library->Resolve(System,Ref);},Error))
    { if (Error.IsEmpty()) Error=TEXT("Equipment evolution requires its exact installed item mechanic and executing recipe."); return nullptr; }
    return Rule;
}
bool RetainedBehaviorsMatch(const FOGEquipmentDevelopmentProjection& Prior,
    const UOGEquipmentDevelopmentDefinition& Rule,FString& Reason)
{
    auto* Library=UOGDefinitionLibrary::Get();
    for (const auto& Grant:Prior.Behaviors)
    {
        if (Rule.RemoveBehaviors.Contains(Grant.Behavior.Id)) continue;
        const auto* Behavior=Library?Cast<UOGEquipmentBehaviorDefinition>(Library->Resolve(Grant.Behavior.System,Grant.Behavior.Id)):nullptr;
        if (!Behavior || Behavior->ObjectId!=Rule.ResultModel() || !Behavior->bRequiresDevelopmentGrant)
        { Reason=TEXT("The target model cannot retain this earned function; its installed transformation must explicitly remove it and author any replacement."); return false; }
    }
    return true;
}
bool ModelTransitionProof(IOGWorldStore& Store,const UOGEquipmentDevelopmentDefinition& Rule,
    const FOGContentId& Original,FOGOptionalPackageHost* Host,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Before=Library?Cast<UOGObjectDefinition>(Library->Resolve(TEXT("object"),Rule.ObjectId)):nullptr;
    auto* After=Library?Cast<UOGObjectDefinition>(Library->Resolve(TEXT("object"),Rule.ResultModel())):nullptr;
    TSharedPtr<FJsonObject> BeforeSource,AfterSource;
    if (!Before || !After || !Before->ValidateDefinition(Error) || !After->ValidateDefinition(Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Before,Host,BeforeSource,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*After,Host,AfterSource,Error))
    { if (Error.IsEmpty()) Error=TEXT("The transformation needs the exact installed source and destination models."); return false; }
    Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("original_object_id"),Original.ToString());
    Out->SetStringField(TEXT("object_before"),Rule.ObjectId.ToString()); Out->SetStringField(TEXT("object_after"),Rule.ResultModel().ToString());
    Out->SetObjectField(TEXT("before_provenance"),BeforeSource); Out->SetObjectField(TEXT("after_provenance"),AfterSource);
    return true;
}
FOGEntityId Witness(EOGEquipmentDevelopmentWitness Which,const FOGItemInstanceRecord& Item,
    const FOGEntityId& Performer,const FOGEntityId& Wearer)
{
    switch (Which)
    {
        case EOGEquipmentDevelopmentWitness::Item:return Item.ItemId;
        case EOGEquipmentDevelopmentWitness::Performer:return Performer;
        case EOGEquipmentDevelopmentWitness::Wearer:return Wearer;
        case EOGEquipmentDevelopmentWitness::Owner:return Item.OwnerEntityId;
    }
    return {};
}
TSharedPtr<FJsonObject> Result(const FOGEquipmentDevelopmentProjection& Prior,const UOGEquipmentDevelopmentDefinition& Rule,
    const FOGEntityId& Receipt)
{
    auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("stage_id"),Rule.ResultStageId.ToString());
    Value->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    Value->SetStringField(TEXT("bestowed_name"),Rule.BestowedName.IsEmpty()?Prior.BestowedName.ToString():Rule.BestowedName.ToString());
    auto Grants=Prior.Behaviors;
    Grants.RemoveAll([&](const auto& Grant){return Rule.RemoveBehaviors.Contains(Grant.Behavior.Id);});
    for (const auto& Ref:Rule.AddBehaviors)
        if (!Grants.ContainsByPredicate([&](const auto& Grant){return Grant.Behavior.Id==Ref.Id;}))
        { FOGEquipmentDevelopmentGrant Grant; Grant.Behavior=Ref; Grant.ReceiptId=Receipt; Grants.Add(MoveTemp(Grant)); }
    Grants.Sort([](const auto& A,const auto& B){return A.Behavior.Id.ToString()<B.Behavior.Id.ToString();});
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Grant:Grants)
    {
        auto Row=RefJson(Grant.Behavior); Row->SetStringField(TEXT("receipt_id"),Grant.ReceiptId.ToString());
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Value->SetArrayField(TEXT("behaviors"),Rows);
    if (Rule.ResultObjectId.IsValid()) Value->SetStringField(TEXT("object_id"),Rule.ResultObjectId.ToString());
    return Value;
}
bool ReadInternal(IOGWorldStore&,const FOGItemInstanceRecord&,int64,FOGEquipmentDevelopmentProjection&,
    TSet<FOGEntityId>&,FString&,FOGOptionalPackageHost*);
bool MatchHistory(const FOGItemInstanceRecord& Item,const FOGEquipmentDevelopmentProjection& Projection,FString& Error)
{
    TSharedPtr<FJsonObject> History;
    if (!Parse(Item.HistoryStateJson,History,Error)) return false;
    const auto Matches=[&](const TCHAR* Field,const TArray<FOGEntityId>& Receipts)
    {
        if (!History->HasField(Field)) return true;
        const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
        if (!History->TryGetArrayField(Field,Values) || Values->Num()!=Receipts.Num()) return false;
        for (int32 Index=0;Index<Receipts.Num();++Index)
            if (!(*Values)[Index] || (*Values)[Index]->Type!=EJson::String || (*Values)[Index]->AsString()!=Receipts[Index].ToString()) return false;
        return true;
    };
    FString Original;
    if (!Matches(TEXT("development_receipts"),Projection.DevelopmentReceipts) ||
        !Matches(TEXT("model_transformation_receipts"),Projection.ModelTransformationReceipts) ||
        (History->HasField(TEXT("last_development_receipt_id")) && Id(History,TEXT("last_development_receipt_id"))!=Projection.ReceiptId) ||
        (History->HasField(TEXT("last_model_transformation_receipt_id")) &&
            (Projection.ModelTransformationReceipts.IsEmpty() || Id(History,TEXT("last_model_transformation_receipt_id"))!=Projection.ModelTransformationReceipts.Last())) ||
        (History->HasField(TEXT("original_object_id")) &&
            (!History->TryGetStringField(TEXT("original_object_id"),Original) || FOGContentId(Original)!=Projection.OriginalObjectId)))
    { Error=TEXT("The item's retained original model and development history differ from its actual immutable lineage."); return false; }
    return true;
}
bool ReadReceipt(IOGWorldStore& Store,const FOGEntityId& ItemId,const FOGEntityId& ReceiptId,int64 Tick,
    FOGEquipmentDevelopmentProjection& Out,TSharedPtr<FJsonObject>& SavedResult,TSet<FOGEntityId>& Stack,
    FString& Error,FOGOptionalPackageHost* Host)
{
    Out={}; SavedResult.Reset();
    if (!ReceiptId.IsValid() || Stack.Contains(ReceiptId))
    { Error=TEXT("Item development has an invalid or cyclic causal receipt chain."); return false; }
    Stack.Add(ReceiptId); ON_SCOPE_EXIT {Stack.Remove(ReceiptId);};
    bool Found=false; FOGWorldEvent Event; TSharedPtr<FJsonObject> Payload,Proof,BeforeJson,Provenance,ActionProvenance,RecordedContract;
    FString Schema,ActionId,ProfileId; int64 Observed=0;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error) || !Found || Event.EventType!=TEXT("item.development_applied") ||
        Event.PrimaryEntity!=ItemId || Event.WorldTick>Tick || !Parse(Event.PayloadJson,Payload,Error) ||
        !Payload->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.item_development.v1") ||
        Id(Payload,TEXT("item_id"))!=ItemId || Id(Payload,TEXT("receipt_id"))!=ReceiptId ||
        !Exact(Payload,TEXT("world_tick"),Observed) || Observed!=Event.WorldTick ||
        !Payload->TryGetStringField(TEXT("action_id"),ActionId) || !Payload->TryGetStringField(TEXT("profile_id"),ProfileId) ||
        !ObjectField(Payload,TEXT("qualification"),Proof) || !ObjectField(Payload,TEXT("result"),SavedResult) ||
        !ObjectField(Proof,TEXT("subject_before"),BeforeJson) || !ObjectField(Proof,TEXT("definition_provenance"),Provenance) ||
        !ObjectField(Proof,TEXT("action_provenance"),ActionProvenance) || !ObjectField(Proof,TEXT("profile_contract"),RecordedContract))
    { if (Error.IsEmpty()) Error=TEXT("The item's earned stage has no actual immutable development receipt."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Action=Library?Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),FOGContentId(ActionId))):nullptr;
    auto* Rule=Action?Definition(*Action,Error):nullptr;
    FString Fingerprint;
    if (!Action || !Rule || Rule->DefinitionId!=FOGContentId(ProfileId) ||
        !Proof->TryGetStringField(TEXT("action_fingerprint"),Fingerprint) || Fingerprint!=Action->Fingerprint() ||
        Json(RecordedContract)!=Json(Contract(*Rule)))
    { if (Error.IsEmpty()) Error=TEXT("The retained item development differs from its installed authored operation."); return false; }
    TSharedPtr<FJsonObject> Current,CurrentAction;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Current,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Action,Host,CurrentAction,Error)) return false;
    if (Json(Current)!=Json(Provenance) || Json(CurrentAction)!=Json(ActionProvenance))
    { Error=TEXT("Item development requires the exact source revisions that earned its retained functions."); return false; }
    FOGItemInstanceRecord Before,Actual;
    if (!ReadItem(BeforeJson,Before) || Before.ItemId!=ItemId || Before.DefinitionId!=Rule->ObjectId || Before.CreatedWorldTick>Event.WorldTick ||
        !Store.TryReadItemInstance(ItemId,Found,Actual,Error) || !Found ||
        Actual.CreatedWorldTick!=Before.CreatedWorldTick)
    { if (Error.IsEmpty()) Error=TEXT("The item development receipt belongs to a different physical instance."); return false; }
    FOGWorldEvent Parent; TSharedPtr<FJsonObject> ParentPayload,ParentChange;
    if (!Store.TryReadWorldEvent(Id(Payload,TEXT("object_action_receipt_id")),Found,Parent,Error) || !Found ||
        !Event.RelatedEntities.Contains(Parent.EventId) || !Parse(Parent.PayloadJson,ParentPayload,Error) ||
        !ObjectField(ParentPayload,TEXT("item_development"),ParentChange) || Json(ParentChange)!=Json(Payload) ||
        !FOGEquipmentDevelopmentService::VerifyActionReceipt(Store,Parent,Error))
    { if (Error.IsEmpty()) Error=TEXT("The earned item development has no matching settled parent operation."); return false; }
    if (!Rule->AcceptedSourceEventTypes.IsEmpty())
    {
        FOGWorldEvent Source; TSharedPtr<FJsonObject> SourcePayload,RecordedSource; int64 SourceTick=0; FString SourceType;
        const auto Participant=Witness(Rule->SourceWitness,Before,Id(Proof,TEXT("performer_id")),Id(Proof,TEXT("wearer_id")));
        if (!Participant.IsValid() || !Store.TryReadWorldEvent(Id(Proof,TEXT("source_event_id")),Found,Source,Error) || !Found ||
            Source.WorldTick>Event.WorldTick || Source.WorldTick<Before.CreatedWorldTick || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType) ||
            (Source.PrimaryEntity!=Participant && !Source.RelatedEntities.Contains(Participant)) ||
            !Proof->TryGetStringField(TEXT("source_type"),SourceType) || SourceType!=Source.EventType.ToString() ||
            !Exact(Proof,TEXT("source_world_tick"),SourceTick) || SourceTick!=Source.WorldTick ||
            !ObjectField(Proof,TEXT("source_outcome"),RecordedSource) || !Parse(Source.PayloadJson,SourcePayload,Error) ||
            Json(RecordedSource)!=Json(SourcePayload))
        { if (Error.IsEmpty()) Error=TEXT("The retained item evolution no longer has its exact canonical initiating event."); return false; }
    }
    FOGEquipmentDevelopmentProjection Prior;
    if (!ReadInternal(Store,Before,Event.WorldTick,Prior,Stack,Error,Host)) return false;
    if (Prior.StageId!=Rule->RequiredStageId || Prior.ObjectId!=Before.DefinitionId ||
        Json(Result(Prior,*Rule,ReceiptId))!=Json(SavedResult) || !RetainedBehaviorsMatch(Prior,*Rule,Error))
    { Error=TEXT("The actual item result does not follow its retained prior stage and authored operation."); return false; }
    if (Rule->ResultObjectId.IsValid())
    {
        TSharedPtr<FJsonObject> SavedTransition,Transition; FString From,To,Original;
        if (!ObjectField(Proof,TEXT("model_transition"),SavedTransition) ||
            !ModelTransitionProof(Store,*Rule,Prior.OriginalObjectId,Host,Transition,Error) || Json(SavedTransition)!=Json(Transition) ||
            !Payload->TryGetStringField(TEXT("object_before"),From) || FOGContentId(From)!=Rule->ObjectId ||
            !Payload->TryGetStringField(TEXT("object_after"),To) || FOGContentId(To)!=Rule->ResultObjectId ||
            !Payload->TryGetStringField(TEXT("original_object_id"),Original) || FOGContentId(Original)!=Prior.OriginalObjectId)
        { if (Error.IsEmpty()) Error=TEXT("The transformed item lacks its exact original and from/to model source witnesses."); return false; }
    }
    Out=Prior; Out.ObjectId=Rule->ResultModel(); Out.StageId=Rule->ResultStageId; Out.ReceiptId=ReceiptId;
    Out.DevelopmentReceipts.Add(ReceiptId);
    if (Rule->ResultObjectId.IsValid()) Out.ModelTransformationReceipts.Add(ReceiptId);
    AddSource(Out.Sources,Reference(Rule->System,Rule->DefinitionId));
    AddSource(Out.Sources,Reference(Action->System,Action->DefinitionId));
    AddSource(Out.Sources,Reference(TEXT("object"),Before.DefinitionId));
    AddSource(Out.Sources,Reference(TEXT("object"),Out.ObjectId));
    if (!Rule->BestowedName.IsEmpty()) Out.BestowedName=Rule->BestowedName;
    Out.Behaviors.RemoveAll([&](const auto& Grant){return Rule->RemoveBehaviors.Contains(Grant.Behavior.Id);});
    for (const auto& Ref:Rule->AddBehaviors)
        if (!Out.Behaviors.ContainsByPredicate([&](const auto& Grant){return Grant.Behavior.Id==Ref.Id;}))
        {
            FOGEquipmentDevelopmentGrant Grant; Grant.Behavior=Ref; Grant.ReceiptId=ReceiptId;
            Grant.Sources={Reference(Rule->System,Rule->DefinitionId),Reference(Action->System,Action->DefinitionId)};
            Out.Behaviors.Add(MoveTemp(Grant));
        }
    return true;
}
bool ReadInternal(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,int64 Tick,
    FOGEquipmentDevelopmentProjection& Out,TSet<FOGEntityId>& Stack,FString& Error,FOGOptionalPackageHost* Host)
{
    Out={}; Out.OriginalObjectId=Item.DefinitionId; Out.ObjectId=Item.DefinitionId;
    AddSource(Out.Sources,Reference(TEXT("object"),Item.DefinitionId));
    TSharedPtr<FJsonObject> Evolution,Claim;
    if (Tick<0 || !Parse(Item.EvolutionStateJson,Evolution,Error)) return false;
    if (!Evolution->HasField(TEXT("earned_development"))) return MatchHistory(Item,Out,Error);
    if (!ObjectField(Evolution,TEXT("earned_development"),Claim))
    { Error=TEXT("The individual item development claim is malformed."); return false; }
    TSharedPtr<FJsonObject> Saved;
    if (!ReadReceipt(Store,Item.ItemId,Id(Claim,TEXT("receipt_id")),Tick,Out,Saved,Stack,Error,Host)) return false;
    if (Json(Saved)!=Json(Claim) || Out.ObjectId!=Item.DefinitionId)
    { Error=TEXT("The current item stage or functions do not match their actual producer receipt."); return false; }
    return MatchHistory(Item,Out,Error);
}
}

bool FOGEquipmentDevelopmentService::Read(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,int64 Tick,
    FOGEquipmentDevelopmentProjection& Out,FString& Error,FOGOptionalPackageHost* Host)
{ TSet<FOGEntityId> Stack; return ReadInternal(Store,Item,Tick,Out,Stack,Error,Host); }

bool FOGEquipmentDevelopmentService::ReadHistoricalName(const IOGWorldStore& Store,const FOGItemInstanceRecord& Item,
    FText& Out,FString& Error)
{
    Out=FText::GetEmpty(); TSharedPtr<FJsonObject> Evolution,Claim,Payload,Saved;
    if (!Parse(Item.EvolutionStateJson,Evolution,Error)) return false;
    if (!Evolution->HasField(TEXT("earned_development"))) return true;
    bool Found=false; FOGWorldEvent Receipt; FString Schema,Name;
    if (!ObjectField(Evolution,TEXT("earned_development"),Claim) ||
        !Store.TryReadWorldEvent(Id(Claim,TEXT("receipt_id")),Found,Receipt,Error) || !Found ||
        Receipt.EventType!=TEXT("item.development_applied") || Receipt.PrimaryEntity!=Item.ItemId ||
        !Parse(Receipt.PayloadJson,Payload,Error) || !Payload->TryGetStringField(TEXT("schema"),Schema) ||
        Schema!=TEXT("noworld.item_development.v1") || Id(Payload,TEXT("item_id"))!=Item.ItemId ||
        !ObjectField(Payload,TEXT("result"),Saved) || Json(Saved)!=Json(Claim) ||
        !Saved->TryGetStringField(TEXT("bestowed_name"),Name))
    { if (Error.IsEmpty()) Error=TEXT("The item's historical name lacks its actual recognition receipt."); return false; }
    FOGWorldEvent Parent;
    if (!Store.TryReadWorldEvent(Id(Payload,TEXT("object_action_receipt_id")),Found,Parent,Error) || !Found ||
        !VerifyActionReceipt(Store,Parent,Error)) return false;
    Out=FText::FromString(Name); return true;
}

bool FOGEquipmentDevelopmentService::VerifyActionReceipt(const IOGWorldStore& Store,const FOGWorldEvent& Receipt,FString& Error)
{
    TSharedPtr<FJsonObject> Root,Change;
    if (!Parse(Receipt.PayloadJson,Root,Error)) return false;
    if (!Root->HasField(TEXT("item_development"))) return true;
    bool Found=false; FOGWorldEvent Development; FString Schema,Action,ParentAction; int64 Tick=0;
    if (Receipt.EventType!=TEXT("object_action_applied") || !ObjectField(Root,TEXT("item_development"),Change) ||
        !Change->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.item_development.v1") ||
        Id(Change,TEXT("object_action_receipt_id"))!=Receipt.EventId || Id(Change,TEXT("ruler_id"))!=Receipt.PrimaryEntity ||
        !Exact(Change,TEXT("world_tick"),Tick) || Tick!=Receipt.WorldTick ||
        !Change->TryGetStringField(TEXT("action_id"),Action) || !Root->TryGetStringField(TEXT("action_id"),ParentAction) || Action!=ParentAction ||
        Id(Change,TEXT("receipt_id"))!=Stable(TEXT("item_development:")+Receipt.EventId.ToString()+TEXT(":")+Id(Change,TEXT("item_id")).ToString()) ||
        !Store.TryReadWorldEvent(Id(Change,TEXT("receipt_id")),Found,Development,Error) || !Found ||
        Development.EventType!=TEXT("item.development_applied") || Development.WorldTick!=Receipt.WorldTick ||
        Development.PrimaryEntity!=Id(Change,TEXT("item_id")) || !Receipt.RelatedEntities.Contains(Development.EventId) ||
        !Receipt.RelatedEntities.Contains(Development.PrimaryEntity) || Development.PayloadJson!=Json(Change))
    { if (Error.IsEmpty()) Error=TEXT("The recipe's item development does not match its immutable settled operation."); return false; }
    const TArray<TSharedPtr<FJsonValue>> *Physical=nullptr,*Settled=nullptr;
    if (!Root->TryGetArrayField(TEXT("item_changes"),Physical) || !Change->TryGetArrayField(TEXT("input_settlements"),Settled))
    { Error=TEXT("The item evolution is missing its actual physical settlement."); return false; }
    auto A=MakeShared<FJsonObject>(),B=MakeShared<FJsonObject>(); A->SetArrayField(TEXT("rows"),*Physical); B->SetArrayField(TEXT("rows"),*Settled);
    if (Json(A)!=Json(B)) { Error=TEXT("The item's retained constituents differ from the actual recipe settlement."); return false; }
    if (Change->HasField(TEXT("object_after")))
    {
        FString From,To,ParentFrom,ParentTo; TSharedPtr<FJsonObject> Proof,Before,ResultJson;
        FOGItemInstanceRecord Item;
        if (!Change->TryGetStringField(TEXT("object_before"),From) || !Change->TryGetStringField(TEXT("object_after"),To) ||
            !Root->TryGetStringField(TEXT("object_before"),ParentFrom) || !Root->TryGetStringField(TEXT("object_after"),ParentTo) ||
            From!=ParentFrom || To!=ParentTo || From==To || !FOGContentId(To).IsValid() ||
            !ObjectField(Change,TEXT("qualification"),Proof) || !ObjectField(Proof,TEXT("subject_before"),Before) ||
            !ReadItem(Before,Item) || Item.ItemId!=Development.PrimaryEntity || Item.DefinitionId!=FOGContentId(From) ||
            !ObjectField(Change,TEXT("result"),ResultJson) || !ResultJson->TryGetStringField(TEXT("object_id"),ParentTo) || ParentTo!=To)
        { Error=TEXT("The recipe and item lineage disagree on the actual model transformation."); return false; }
    }
    return true;
}

bool FOGEquipmentDevelopmentService::ReadBehaviorAtReceipt(IOGWorldStore& Store,const FOGEntityId& Item,
    const FOGContentId& Behavior,const FOGEntityId& Receipt,int64 Tick,TArray<FOGDefinitionReference>& OutSources,
    FString& Error,FOGOptionalPackageHost* Host)
{
    OutSources.Reset(); FOGEquipmentDevelopmentProjection Projection; TSharedPtr<FJsonObject> ResultJson; TSet<FOGEntityId> Stack;
    if (!ReadReceipt(Store,Item,Receipt,Tick,Projection,ResultJson,Stack,Error,Host)) return false;
    const auto* Grant=Projection.Behaviors.FindByPredicate([&](const auto& Value){return Value.Behavior.Id==Behavior && Value.ReceiptId==Receipt;});
    if (!Grant) { Error=TEXT("The actual development receipt did not earn this equipment function for this item."); return false; }
    OutSources=Grant->Sources; return true;
}

bool FOGEquipmentDevelopmentService::ReadModelAtAdmission(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,
    int64 AdmissionTick,int64 CurrentTick,const FOGEntityId* AdmittedDevelopment,FOGContentId& OutModel,
    TArray<FOGDefinitionReference>& OutSources,FString& Error,FOGOptionalPackageHost* Host)
{
    OutModel={}; OutSources.Reset();
    if (AdmissionTick<Item.CreatedWorldTick || CurrentTick<AdmissionTick)
    { Error=TEXT("An equipment model admission must fall within this actual item's history."); return false; }
    FOGEquipmentDevelopmentProjection Current;
    if (!Read(Store,Item,CurrentTick,Current,Error,Host)) return false;
    // Read has proved this entire linked chain, including the immutable parent
    // settlements and each installed revision. Walk its original item snapshots
    // to select the admitted state without treating current DefinitionId as old authority.
    auto Snapshot=Item; int64 NextTick=CurrentTick;
    TSet<FOGEntityId> Seen;
    for (;;)
    {
        TSharedPtr<FJsonObject> Evolution,Claim;
        if (!Parse(Snapshot.EvolutionStateJson,Evolution,Error)) return false;
        if (!Evolution->HasField(TEXT("earned_development")))
        {
            if ((AdmittedDevelopment && AdmittedDevelopment->IsValid()) || AdmissionTick>NextTick)
            { Error=TEXT("The saved equipment model does not name an actual admission state in this item's lineage."); return false; }
            OutModel=Snapshot.DefinitionId; OutSources=Current.Sources; return true;
        }
        if (!ObjectField(Evolution,TEXT("earned_development"),Claim)) return false;
        const auto Receipt=Id(Claim,TEXT("receipt_id")); bool Found=false;
        FOGWorldEvent Event; FOGItemInstanceRecord Before; TSharedPtr<FJsonObject> Payload,Proof,BeforeJson;
        if (!Receipt.IsValid() || Seen.Contains(Receipt) || !Store.TryReadWorldEvent(Receipt,Found,Event,Error) || !Found ||
            !Parse(Event.PayloadJson,Payload,Error) || !ObjectField(Payload,TEXT("qualification"),Proof) ||
            !ObjectField(Proof,TEXT("subject_before"),BeforeJson) || !ReadItem(BeforeJson,Before))
        { if (Error.IsEmpty()) Error=TEXT("The retained equipment admission lost its exact model lineage."); return false; }
        Seen.Add(Receipt);
        if (AdmittedDevelopment && Receipt==*AdmittedDevelopment)
        {
            if (Event.WorldTick>AdmissionTick || AdmissionTick>NextTick)
            { Error=TEXT("The saved equipment model receipt was not current at its admission tick."); return false; }
            OutModel=Snapshot.DefinitionId; OutSources=Current.Sources; return true;
        }
        if (!AdmittedDevelopment)
        {
            if (Event.WorldTick<AdmissionTick)
            { OutModel=Snapshot.DefinitionId; OutSources=Current.Sources; return true; }
            if (Event.WorldTick==AdmissionTick && Snapshot.DefinitionId!=Before.DefinitionId)
            { Error=TEXT("This legacy equipment admission shares a tick with a model transformation and lacks an exact model receipt witness."); return false; }
        }
        NextTick=Event.WorldTick; Snapshot=MoveTemp(Before);
    }
}

bool FOGEquipmentDevelopmentService::Qualify(IOGWorldStore& Store,const UOGObjectActionDefinition& Action,
    const FOGObjectActionPreview& Preview,int64 Tick,bool& Qualified,TSharedPtr<FJsonObject>& Proof,FString& Reason,FString& Error)
{
    Qualified=false; Proof.Reset(); Reason.Reset();
    const auto Missing=[&](const FString& Text){Reason=Text; return true;};
    auto* Rule=Definition(Action,Error); if (!Rule) return false;
    if (!Preview.bEnhancesSubject || Preview.SubjectBefore.ItemId!=Preview.Context.SelectedItemId)
        return Missing(TEXT("Item evolution requires this recipe's actual retained subject."));
    const auto& Item=Preview.SubjectBefore; FOGEquipmentDevelopmentProjection Prior;
    if (!Read(Store,Item,Tick,Prior,Error)) return false;
    if (Prior.StageId!=Rule->RequiredStageId) return Missing(TEXT("The item has not earned this evolution's exact prior stage."));
    if (Item.DefinitionId!=Rule->ObjectId || Preview.EnhancedObjectId!=Rule->ResultModel())
    { Error=TEXT("The reviewed transformation does not select its exact authored source and destination models."); return false; }
    const auto& Context=Preview.Context;
    bool Available=false; FString CustodyReason;
    if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,CustodyReason,Error,Context.ExecutionProjectId)) return false;
    if (!Available) return Missing(CustodyReason);
    if (!RetainedBehaviorsMatch(Prior,*Rule,Reason)) return true;
    const auto Performer=Context.CraftingManifestationId.IsValid()?Context.CraftingManifestationId:
        Context.InteractorEntityId.IsValid()?Context.InteractorEntityId:Context.RulerId;
    bool Bound=false; FOGEquipmentBindingRecord Binding;
    if (!Store.TryReadEquipmentBindingByItem(Item.ItemId,Bound,Binding,Error)) return false;
    if (Bound && !FOGCombatVitalityService(Store).RequireOutsideCommittedEncounter(Binding.WearerEntityId,Error)) return false;
    FOGStrategicRuleContext Rules; Rules.ActorId=Performer; Rules.SubjectId=Performer; Rules.TargetId=Item.ItemId; Rules.WorldTick=Tick;
    Rules.Bindings.Add(TEXT("ruler"),Context.RulerId); Rules.Bindings.Add(TEXT("owner"),Item.OwnerEntityId);
    Rules.Bindings.Add(TEXT("item"),Item.ItemId); Rules.Bindings.Add(TEXT("performer"),Performer);
    Rules.Bindings.Add(TEXT("wearer"),Bound?Binding.WearerEntityId:FOGEntityId()); Rules.Bindings.Add(TEXT("source"),Context.SourceEventId);
    Rules.Bindings.Add(TEXT("prior_development"),Prior.ReceiptId);
    Rules.Facts=MakeShared<FJsonObject>(); Rules.Evidence=MakeShared<FJsonObject>();
    Rules.Facts->SetObjectField(TEXT("item"),ItemJson(Item));
    Rules.Facts->SetStringField(TEXT("earned_stage_id"),Prior.StageId.ToString());
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Performer,Found,Presence,Error)) return false;
    if (Found && Presence.UpdatedWorldTick<=Tick) Rules.LocationId=Presence.LocationId;
    Proof=MakeShared<FJsonObject>(); Proof->SetObjectField(TEXT("subject_before"),ItemJson(Item));
    Proof->SetStringField(TEXT("performer_id"),Performer.ToString()); Proof->SetStringField(TEXT("wearer_id"),Binding.WearerEntityId.ToString());
    Proof->SetStringField(TEXT("source_event_id"),Context.SourceEventId.ToString());
    if (!Rule->AcceptedSourceEventTypes.IsEmpty())
    {
        FOGWorldEvent Source; TSharedPtr<FJsonObject> SourcePayload;
        const auto Participant=Witness(Rule->SourceWitness,Item,Performer,Bound?Binding.WearerEntityId:FOGEntityId());
        if (!Context.SourceEventId.IsValid() || !Participant.IsValid()) return Missing(TEXT("This evolution requires its actual causal source event."));
        if (!Store.TryReadWorldEvent(Context.SourceEventId,Found,Source,Error)) return false;
        if (!Found || Source.WorldTick>Tick || Source.WorldTick<Item.CreatedWorldTick || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType) ||
            (Source.PrimaryEntity!=Participant && !Source.RelatedEntities.Contains(Participant)))
            return Missing(TEXT("The source event does not attest this item's required participant and evolution cause."));
        if (!Parse(Source.PayloadJson,SourcePayload,Error)) return false;
        Rules.Facts->SetObjectField(TEXT("source_outcome"),SourcePayload); Proof->SetObjectField(TEXT("source_outcome"),SourcePayload);
        Proof->SetStringField(TEXT("source_type"),Source.EventType.ToString()); Proof->SetStringField(TEXT("source_world_tick"),LexToString(Source.WorldTick));
    }
    TArray<TSharedPtr<FJsonValue>> Constituents,Skills;
    for (const auto& Requirement:Rule->Constituents)
    {
        if (!Action.Inputs.IsValidIndex(Requirement.RecipeInputIndex))
        { Error=TEXT("The item evolution references a nonexistent row of its executing recipe."); return false; }
        int64 Units=0;
        for (const auto& Input:Preview.Inputs)
        {
            if (Input.RecipeInputIndex!=Requirement.RecipeInputIndex) continue;
            if (Input.Item.ItemId==Item.ItemId || (Requirement.bRequireEntireInstance && Input.UnitCount!=Input.StackAmount))
                return Missing(TEXT("The item evolution requires the complete distinct constituent instance."));
            auto Row=MakeShared<FJsonObject>(); Row->SetObjectField(TEXT("item"),ItemJson(Input.Item));
            Row->SetNumberField(TEXT("recipe_input_index"),Input.RecipeInputIndex); Row->SetStringField(TEXT("relation"),Requirement.RelationKind.ToString());
            Row->SetStringField(TEXT("units"),LexToString(Input.UnitCount)); Row->SetStringField(TEXT("stack_amount"),LexToString(Input.StackAmount));
            Row->SetStringField(TEXT("new_owner_id"),Input.NewOwnerId.ToString()); Row->SetNumberField(TEXT("disposition"),static_cast<int32>(Input.Disposition));
            TArray<FOGItemModifierRecord> Modifiers; TArray<TSharedPtr<FJsonValue>> Recorded;
            if (!Store.ListItemModifiers(Input.Item.ItemId,Modifiers,Error)) return false;
            for (const auto& Modifier:Modifiers)
            { auto M=MakeShared<FJsonObject>(); M->SetStringField(TEXT("modifier_id"),Modifier.ModifierId.ToString()); M->SetNumberField(TEXT("ordinal"),Modifier.Ordinal);
              M->SetStringField(TEXT("state_json"),Modifier.StateJson); Recorded.Add(MakeShared<FJsonValueObject>(M)); }
            Row->SetArrayField(TEXT("modifiers"),Recorded);
            auto InputRules=Rules; InputRules.Facts=MakeShared<FJsonObject>(*Rules.Facts); InputRules.Facts->SetObjectField(TEXT("constituent"),Row);
            InputRules.Bindings.Add(TEXT("constituent"),Input.Item.ItemId); InputRules.Bindings.Add(TEXT("constituent_owner"),Input.Item.OwnerEntityId);
            bool Eligible=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Requirement.RequirementsJson,InputRules,Eligible,Error)) return false;
            if (!Eligible) return Missing(TEXT("A participating item does not meet the authored evolution requirements."));
            Constituents.Add(MakeShared<FJsonValueObject>(Row)); Units+=Input.UnitCount;
        }
        if (Units!=Action.Inputs[Requirement.RecipeInputIndex].InstanceCount)
            return Missing(TEXT("The complete authored constituent row is not physically available."));
    }
    if (!Rule->RequiredSkills.IsEmpty())
    {
        TArray<FOGEntitySkillRecord> Actual;
        if (!Store.ListEntitySkills(Performer,Actual,Error)) return false;
        for (const auto& Requirement:Rule->RequiredSkills)
        {
            const auto* Skill=Actual.FindByPredicate([&](const auto& Value){return Value.OwnerEntityId==Performer && Value.SkillId==Requirement.SkillId;});
            bool Learned=false;
            if (Skill && !FOGCharacterProgressionService(Store).ReadSkillStateAt(*Skill,Requirement.LearnedState,Tick,Learned,Error)) return false;
            if (!Learned) return Missing(TEXT("The performer has not actually learned this item's required imprinting technique."));
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("skill_id"),Skill->SkillId.ToString()); Row->SetStringField(TEXT("state"),Skill->CurrentState.ToString());
            Row->SetStringField(TEXT("learned_world_tick"),LexToString(Skill->LearnedWorldTick)); Row->SetStringField(TEXT("development_json"),Skill->DevelopmentStateJson);
            Skills.Add(MakeShared<FJsonValueObject>(Row));
        }
    }
    if (Rule->MinimumAffinity>0 || !Rule->RequiredAffinityMilestoneId.IsEmpty())
    {
        const auto Partner=Witness(Rule->AffinityWith,Item,Performer,Bound?Binding.WearerEntityId:FOGEntityId());
        FOGItemOwnerAffinityRecord Affinity;
        if (!Partner.IsValid()) return Missing(TEXT("The item's required affinity partner is unavailable."));
        if (!Store.TryReadItemOwnerAffinity(Item.ItemId,Partner,Found,Affinity,Error)) return false;
        if (!Found || Affinity.UpdatedWorldTick>Tick || Affinity.AffinityValue<Rule->MinimumAffinity ||
            (!Rule->RequiredAffinityMilestoneId.IsEmpty() && Affinity.MilestoneId!=Rule->RequiredAffinityMilestoneId))
            return Missing(TEXT("This individual item has not reached the required relationship with its actual partner."));
        auto Recorded=MakeShared<FJsonObject>(); Recorded->SetStringField(TEXT("partner_id"),Partner.ToString());
        Recorded->SetStringField(TEXT("value"),LexToString(Affinity.AffinityValue)); Recorded->SetStringField(TEXT("milestone_id"),Affinity.MilestoneId.ToString());
        Recorded->SetStringField(TEXT("observed_world_tick"),LexToString(Affinity.UpdatedWorldTick)); Recorded->SetStringField(TEXT("state_json"),Affinity.StateJson);
        Proof->SetObjectField(TEXT("affinity"),Recorded);
    }
    Rules.Facts->SetArrayField(TEXT("constituents"),Constituents); Rules.Facts->SetArrayField(TEXT("imprinted_skills"),Skills);
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->RequirementsJson,Rules,Eligible,Error)) return false;
    if (!Eligible) return Missing(TEXT("The authored item evolution conditions are not currently satisfied."));
    for (const auto& Removed:Rule->RemoveBehaviors)
        if (!Prior.Behaviors.ContainsByPredicate([&](const auto& Grant){return Grant.Behavior.Id==Removed;}))
            return Missing(TEXT("The item has not earned a function this evolution explicitly replaces."));
    if (Rule->ResultObjectId.IsEmpty() && Prior.StageId==Rule->ResultStageId && Rule->RemoveBehaviors.IsEmpty() &&
        (Rule->BestowedName.IsEmpty() || Rule->BestowedName.EqualTo(Prior.BestowedName)) &&
        !Rule->AddBehaviors.ContainsByPredicate([&](const auto& Ref){return !Prior.Behaviors.ContainsByPredicate([&](const auto& Grant){return Grant.Behavior.Id==Ref.Id;});}))
        return Missing(TEXT("This individual item already retains the authored result."));
    TSharedPtr<FJsonObject> Provenance,ActionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,nullptr,Provenance,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,const_cast<UOGObjectActionDefinition&>(Action),nullptr,ActionProvenance,Error)) return false;
    Proof->SetObjectField(TEXT("profile_contract"),Contract(*Rule)); Proof->SetObjectField(TEXT("definition_provenance"),Provenance);
    Proof->SetObjectField(TEXT("action_provenance"),ActionProvenance); Proof->SetStringField(TEXT("action_fingerprint"),Action.Fingerprint());
    if (Rule->ResultObjectId.IsValid())
    {
        TSharedPtr<FJsonObject> Transition;
        if (!ModelTransitionProof(Store,*Rule,Prior.OriginalObjectId,nullptr,Transition,Error)) return false;
        Proof->SetObjectField(TEXT("model_transition"),Transition);
    }
    Proof->SetArrayField(TEXT("constituents"),Constituents); Proof->SetArrayField(TEXT("imprinted_skills"),Skills);
    Proof->SetObjectField(TEXT("canonical_evidence"),Rules.Evidence); Qualified=true; return true;
}

bool FOGEquipmentDevelopmentService::Apply(IOGWorldStore& Store,const UOGObjectActionDefinition& Action,
    const FOGObjectActionPreview& Preview,const FOGEntityId& ParentReceipt,int64 Tick,
    const TArray<TSharedPtr<FJsonValue>>& Settlements,FOGItemInstanceRecord& Subject,
    TSharedPtr<FJsonObject>& Change,FString& Error)
{
    Change.Reset(); auto* Rule=Definition(Action,Error); TSharedPtr<FJsonObject> Before;
    if (!Store.IsWriteTransactionActive() || !Rule || !ParentReceipt.IsValid() || !Preview.ItemDevelopmentProof ||
        !ObjectField(Preview.ItemDevelopmentProof,TEXT("subject_before"),Before) || Json(Before)!=Json(ItemJson(Preview.SubjectBefore)) ||
        Subject.ItemId!=Preview.SubjectBefore.ItemId || Subject.DefinitionId!=Preview.SubjectBefore.DefinitionId ||
        Subject.OwnerEntityId!=Preview.SubjectBefore.OwnerEntityId || Subject.CreatedWorldTick!=Preview.SubjectBefore.CreatedWorldTick ||
        Subject.DurabilityStateJson!=Preview.SubjectBefore.DurabilityStateJson || Preview.EnhancedObjectId!=Rule->ResultModel())
    { if (Error.IsEmpty()) Error=TEXT("Item evolution must be committed by its qualified physical recipe transaction."); return false; }
    FOGEquipmentDevelopmentProjection Prior;
    if (!Read(Store,Preview.SubjectBefore,Tick,Prior,Error)) return false;
    if (!RetainedBehaviorsMatch(Prior,*Rule,Error)) return false;
    const auto ReceiptId=Stable(TEXT("item_development:")+ParentReceipt.ToString()+TEXT(":")+Subject.ItemId.ToString());
    auto Final=Result(Prior,*Rule,ReceiptId);
    Change=MakeShared<FJsonObject>(); Change->SetStringField(TEXT("schema"),TEXT("noworld.item_development.v1"));
    Change->SetStringField(TEXT("item_id"),Subject.ItemId.ToString()); Change->SetStringField(TEXT("receipt_id"),ReceiptId.ToString());
    Change->SetStringField(TEXT("object_action_receipt_id"),ParentReceipt.ToString()); Change->SetStringField(TEXT("world_tick"),LexToString(Tick));
    Change->SetStringField(TEXT("action_id"),Action.DefinitionId.ToString()); Change->SetStringField(TEXT("profile_id"),Rule->DefinitionId.ToString());
    Change->SetObjectField(TEXT("qualification"),Preview.ItemDevelopmentProof); Change->SetObjectField(TEXT("result"),Final);
    Change->SetStringField(TEXT("ruler_id"),Preview.Context.RulerId.ToString()); Change->SetArrayField(TEXT("input_settlements"),Settlements);
    TArray<TSharedPtr<FJsonValue>> Wallets;
    for (const auto& Wallet:Preview.Wallets)
    { auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("owner_id"),Wallet.OwnerId.ToString());
      Row->SetStringField(TEXT("resource_id"),Wallet.ResourceId.ToString()); Row->SetStringField(TEXT("before"),LexToString(Wallet.Before));
      Row->SetStringField(TEXT("after"),LexToString(Wallet.After)); Wallets.Add(MakeShared<FJsonValueObject>(Row)); }
    Change->SetArrayField(TEXT("wallet_settlements"),Wallets);
    Change->SetStringField(TEXT("rank_before"),Preview.SubjectBefore.CurrentRankId.ToString()); Change->SetStringField(TEXT("rank_after"),Subject.CurrentRankId.ToString());
    Change->SetStringField(TEXT("quality_before"),Preview.SubjectBefore.QualityId.ToString()); Change->SetStringField(TEXT("quality_after"),Subject.QualityId.ToString());
    if (Rule->ResultObjectId.IsValid())
    {
        Change->SetStringField(TEXT("original_object_id"),Prior.OriginalObjectId.ToString());
        Change->SetStringField(TEXT("object_before"),Subject.DefinitionId.ToString());
        Change->SetStringField(TEXT("object_after"),Rule->ResultObjectId.ToString());
    }
    FOGWorldEvent Event; Event.EventId=ReceiptId; Event.EventType=TEXT("item.development_applied"); Event.PrimaryEntity=Subject.ItemId;
    Event.WorldTick=Tick; Event.bChronicleEligible=true; Event.RelatedEntities={ParentReceipt,Subject.OwnerEntityId};
    if (Preview.Context.SourceEventId.IsValid()) Event.RelatedEntities.AddUnique(Preview.Context.SourceEventId);
    for (const auto& Input:Preview.Inputs) Event.RelatedEntities.AddUnique(Input.Item.ItemId);
    const auto Performer=Id(Preview.ItemDevelopmentProof,TEXT("performer_id")); if (Performer.IsValid()) Event.RelatedEntities.AddUnique(Performer);
    Event.PayloadJson=Json(Change);
    if (!Store.AppendWorldEvent(Event,Error)) return false;
    TSharedPtr<FJsonObject> Evolution,History;
    if (!Parse(Subject.EvolutionStateJson,Evolution,Error) || !Parse(Subject.HistoryStateJson,History,Error)) return false;
    Evolution->SetObjectField(TEXT("earned_development"),Final); Subject.EvolutionStateJson=Json(Evolution);
    TArray<TSharedPtr<FJsonValue>> Receipts; const TArray<TSharedPtr<FJsonValue>>* Previous=nullptr;
    if (History->TryGetArrayField(TEXT("development_receipts"),Previous)) Receipts=*Previous;
    Receipts.Add(MakeShared<FJsonValueString>(ReceiptId.ToString())); History->SetArrayField(TEXT("development_receipts"),Receipts);
    History->SetStringField(TEXT("last_development_receipt_id"),ReceiptId.ToString());
    if (Rule->ResultObjectId.IsValid())
    {
        FString Original;
        if (History->HasField(TEXT("original_object_id")) &&
            (!History->TryGetStringField(TEXT("original_object_id"),Original) || FOGContentId(Original)!=Prior.OriginalObjectId))
        { Error=TEXT("The item retains a conflicting original model witness; transformation cannot rewrite it."); return false; }
        History->SetStringField(TEXT("original_object_id"),Prior.OriginalObjectId.ToString());
        TArray<TSharedPtr<FJsonValue>> Models; const TArray<TSharedPtr<FJsonValue>>* PreviousModels=nullptr;
        if (History->TryGetArrayField(TEXT("model_transformation_receipts"),PreviousModels)) Models=*PreviousModels;
        Models.Add(MakeShared<FJsonValueString>(ReceiptId.ToString())); History->SetArrayField(TEXT("model_transformation_receipts"),Models);
        History->SetStringField(TEXT("last_model_transformation_receipt_id"),ReceiptId.ToString());
        Subject.DefinitionId=Rule->ResultObjectId;
    }
    Subject.HistoryStateJson=Json(History); return true;
}
