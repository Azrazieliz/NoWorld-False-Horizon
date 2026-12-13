#include "World/OGEquipmentGameplayService.h"
#include "World/OGEquipmentDevelopmentService.h"
#include "World/OGStrategicRuleExecution.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const TCHAR* UseSchema=TEXT("noworld.projectile_equipment_use.v1");
const TCHAR* PracticeSchema=TEXT("noworld.projectile_equipment_practice.v1");
const FName ContactType(TEXT("combat.world_projectile_contact"));
const FName LaunchType(TEXT("combat.world_projectile_launched"));
FString Encode(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) && Object) return true;
    Error=TEXT("Independent-projectile equipment evidence is not an intact canonical object."); return false;
}
FOGEntityId Id(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{ FString Text; FGuid Guid; if (Object && Object->TryGetStringField(Key,Text)) FGuid::Parse(Text,Guid); return FOGEntityId(Guid); }
bool Exact(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Out)
{ FString Text; return Object && Object->TryGetStringField(Key,Text) && LexTryParseString(Out,*Text) && Text==LexToString(Out); }
bool ObjectField(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,TSharedPtr<FJsonObject>& Out)
{
    const TSharedPtr<FJsonObject>* Found=nullptr;
    if (!Object || !Object->TryGetObjectField(Key,Found) || !Found || !Found->IsValid()) return false;
    Out=*Found; return true;
}
bool OptionalReceipt(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,FOGEntityId& Out)
{
    FString Text; FGuid Guid; Out={};
    if (!Object->TryGetStringField(Key,Text)) return false;
    if (Text.IsEmpty()) return true;
    if (!FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
    Out=FOGEntityId(Guid); return true;
}
bool Step(const TSharedPtr<FJsonObject>& Object,int32& Out)
{
    double Value=-1;
    if (!Object->TryGetNumberField(TEXT("step_index"),Value) || !FMath::IsFinite(Value) ||
        Value<0 || Value>MAX_int32 || Value!=static_cast<int32>(Value)) return false;
    Out=static_cast<int32>(Value); return true;
}
TArray<TSharedPtr<FJsonValue>> Coordinates(const FVector& Value)
{ return {MakeShared<FJsonValueNumber>(Value.X),MakeShared<FJsonValueNumber>(Value.Y),MakeShared<FJsonValueNumber>(Value.Z)}; }
bool Coordinates(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,FVector& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    if (!Object->TryGetArrayField(Key,Values) || Values->Num()!=3) return false;
    double V[3];
    for (int32 I=0;I<3;++I)
        if (!(*Values)[I] || !(*Values)[I]->TryGetNumber(V[I]) || !FMath::IsFinite(V[I])) return false;
    Out=FVector(V[0],V[1],V[2]); return true;
}
void WriteProjection(const FOGWorldProjectileView& P,const TSharedPtr<FJsonObject>& Out)
{
    Out->SetStringField(TEXT("projectile_id"),P.ProjectileId.ToString()); Out->SetStringField(TEXT("cast_id"),P.CastId.ToString());
    Out->SetStringField(TEXT("source_unit_id"),P.SourceUnitId.ToString()); Out->SetStringField(TEXT("skill_id"),P.SkillId.ToString());
    Out->SetStringField(TEXT("accepted_version_id"),P.AcceptedVersion.ToString());
    Out->SetStringField(TEXT("accepted_native_ability_key"),P.AcceptedAbilityKey); Out->SetNumberField(TEXT("step_index"),P.StepIndex);
    Out->SetNumberField(TEXT("delivery_index"),P.DeliveryIndex);
    Out->SetStringField(TEXT("launch_sequence_exact"),LexToString(P.LaunchSequence));
    Out->SetStringField(TEXT("launched_at_ms_exact"),LexToString(P.LaunchedAtMilliseconds));
    Out->SetStringField(TEXT("expires_at_ms_exact"),LexToString(P.ExpiresAtMilliseconds));
    Out->SetArrayField(TEXT("launch_origin"),Coordinates(P.LaunchOrigin)); Out->SetArrayField(TEXT("launch_direction"),Coordinates(P.LaunchDirection));
}
bool ReadProjection(const TSharedPtr<FJsonObject>& Object,FOGWorldProjectileView& Out)
{
    Out={}; FString Skill,Version;
    Out.ProjectileId=Id(Object,TEXT("projectile_id")); Out.CastId=Id(Object,TEXT("cast_id")); Out.SourceUnitId=Id(Object,TEXT("source_unit_id"));
    if (!Object || !Out.ProjectileId.IsValid() || !Out.CastId.IsValid() || !Out.SourceUnitId.IsValid() ||
        !Object->TryGetStringField(TEXT("skill_id"),Skill) || !Object->TryGetStringField(TEXT("accepted_version_id"),Version) ||
        !Object->TryGetStringField(TEXT("accepted_native_ability_key"),Out.AcceptedAbilityKey) || Out.AcceptedAbilityKey.IsEmpty() ||
        !Step(Object,Out.StepIndex) || !Exact(Object,TEXT("launch_sequence_exact"),Out.LaunchSequence) || Out.LaunchSequence<0 ||
        !Exact(Object,TEXT("launched_at_ms_exact"),Out.LaunchedAtMilliseconds) || Out.LaunchedAtMilliseconds<0 ||
        !Exact(Object,TEXT("expires_at_ms_exact"),Out.ExpiresAtMilliseconds) || Out.ExpiresAtMilliseconds<=Out.LaunchedAtMilliseconds ||
        !Coordinates(Object,TEXT("launch_origin"),Out.LaunchOrigin) || !Coordinates(Object,TEXT("launch_direction"),Out.LaunchDirection) ||
        Out.LaunchDirection==FVector::ZeroVector) return false;
    if (Object->HasField(TEXT("delivery_index")))
    {
        double Delivery=-1;
        if (!Object->TryGetNumberField(TEXT("delivery_index"),Delivery) || !FMath::IsFinite(Delivery) ||
            Delivery<0 || Delivery>MAX_int32 || Delivery!=FMath::FloorToDouble(Delivery)) return false;
        Out.DeliveryIndex=static_cast<int32>(Delivery);
    }
    Out.SkillId=FOGContentId(Skill); Out.AcceptedVersion=FOGContentId(Version);
    return Out.SkillId.IsValid() && Out.AcceptedVersion.IsValid() &&
        Out.ProjectileId==FOGTurnBattle::WorldProjectileId(Out.CastId,Out.StepIndex,Out.DeliveryIndex);
}
bool SameProjection(const FOGWorldProjectileView& A,const FOGWorldProjectileView& B)
{
    return A.ProjectileId==B.ProjectileId && A.CastId==B.CastId && A.SourceUnitId==B.SourceUnitId && A.SkillId==B.SkillId &&
        A.AcceptedVersion==B.AcceptedVersion && A.AcceptedAbilityKey==B.AcceptedAbilityKey && A.StepIndex==B.StepIndex && A.DeliveryIndex==B.DeliveryIndex &&
        A.LaunchSequence==B.LaunchSequence && A.LaunchedAtMilliseconds==B.LaunchedAtMilliseconds &&
        A.ExpiresAtMilliseconds==B.ExpiresAtMilliseconds && A.LaunchOrigin==B.LaunchOrigin && A.LaunchDirection==B.LaunchDirection;
}
bool MatchesReceipt(const FOGWorldEvent& Event,const FOGEntityId& Battle,const FOGWorldProjectileView& Expected,
    const TCHAR* Operation,TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    TSharedPtr<FJsonObject> Native; FOGWorldProjectileView Actual; FString Skill,Version,Key,Kind; int32 Index=INDEX_NONE; int64 Sequence=-1;
    if (!Event.EventId.IsValid() || Event.WorldTick<0 || !Event.RelatedEntities.Contains(Battle) ||
        !Event.RelatedEntities.Contains(Expected.ProjectileId) || !Parse(Event.PayloadJson,Payload,Error) ||
        Id(Payload,TEXT("battle_id"))!=Battle || Id(Payload,TEXT("projectile_id"))!=Expected.ProjectileId ||
        Id(Payload,TEXT("cast_id"))!=Expected.CastId || Id(Payload,TEXT("action_id"))!=Expected.CastId ||
        Id(Payload,TEXT("source_unit_id"))!=Expected.SourceUnitId || !Payload->TryGetStringField(TEXT("skill_id"),Skill) ||
        FOGContentId(Skill)!=Expected.SkillId || !Payload->TryGetStringField(TEXT("source_version_id"),Version) ||
        FOGContentId(Version)!=Expected.AcceptedVersion || !Payload->TryGetStringField(TEXT("accepted_native_ability_key"),Key) ||
        Key!=Expected.AcceptedAbilityKey || !Step(Payload,Index) || Index!=Expected.StepIndex ||
        !Exact(Payload,TEXT("launch_sequence_exact"),Sequence) || Sequence!=Expected.LaunchSequence ||
        !ObjectField(Payload,TEXT("native_projectile"),Native) || !ReadProjection(Native,Actual) || !SameProjection(Expected,Actual) ||
        !Native->TryGetStringField(TEXT("operation"),Kind) || Kind!=Operation)
    { if (Error.IsEmpty()) Error=TEXT("Delayed equipment practice lost the exact original projectile, cast, accepted source or launch sequence."); return false; }
    return true;
}
bool ReadUniqueLaunch(IOGWorldStore& Store,const FOGEntityId& Projectile,FOGWorldEvent& Out,FString& Error)
{
    Out={}; FOGWorldEventCursor Cursor; TSet<FOGEntityId> Seen; bool Found=false;
    for (;;)
    {
        TArray<FOGWorldEvent> Page; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Projectile,LaunchType,false,128,Cursor,Page,Next,Error)) return false;
        for (const auto& Event:Page)
        {
            if (Seen.Contains(Event.EventId) || Event.EventType!=LaunchType || !Event.RelatedEntities.Contains(Projectile))
            { Error=TEXT("The indexed independent launch history contains a repeated or unrelated receipt."); return false; }
            Seen.Add(Event.EventId);
            if (Found) { Error=TEXT("An independent projectile has more than one immutable launch receipt."); return false; }
            Out=Event; Found=true;
        }
        if (!Next.EventId.IsValid()) break;
        if (Next.EventId==Cursor.EventId || !Seen.Contains(Next.EventId))
        { Error=TEXT("The projectile launch history did not advance through its actual indexed receipts."); return false; }
        Cursor=Next;
    }
    if (!Found) { Error=TEXT("Accepted independent contact has no original immutable launch receipt."); return false; }
    return true;
}
bool Applies(const FOGEquipmentPracticeRule& Rule,const FOGContentId& Skill)
{ return Rule.SourceEventTypes.Contains(ContactType) && (Rule.bAnyCompletedSkill || Rule.SourceSkillIds.Contains(Skill)); }
TSharedPtr<FJsonObject> RuleContract(const FOGEquipmentPracticeRule& Rule)
{
    auto Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("rule_id"),Rule.RuleId.ToString());
    TArray<TSharedPtr<FJsonValue>> Types,Skills,Affinity,Proficiency;
    for (const auto Type:Rule.SourceEventTypes) Types.Add(MakeShared<FJsonValueString>(Type.ToString()));
    for (const auto& Skill:Rule.SourceSkillIds) Skills.Add(MakeShared<FJsonValueString>(Skill.ToString()));
    const auto Grades=[](const TArray<FOGObjectPracticeGrade>& Values,TArray<TSharedPtr<FJsonValue>>& Rows)
    {
        for (const auto& Value:Values)
        {
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("grade_id"),Value.GradeId.ToString());
            Row->SetStringField(TEXT("minimum_exact"),LexToString(Value.MinimumValue)); Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
    };
    Grades(Rule.AffinityMilestones,Affinity); Grades(Rule.ProficiencyGrades,Proficiency);
    Out->SetArrayField(TEXT("source_event_types"),Types); Out->SetArrayField(TEXT("source_skill_ids"),Skills);
    Out->SetBoolField(TEXT("any_completed_skill"),Rule.bAnyCompletedSkill);
    Out->SetStringField(TEXT("affinity_gain_exact"),LexToString(Rule.AffinityGain)); Out->SetArrayField(TEXT("affinity_milestones"),Affinity);
    Out->SetStringField(TEXT("proficiency_id"),Rule.ProficiencyId.ToString());
    Out->SetStringField(TEXT("proficiency_gain_exact"),LexToString(Rule.ProficiencyGain)); Out->SetArrayField(TEXT("proficiency_grades"),Proficiency);
    Out->SetStringField(TEXT("requirements_json"),Rule.RequirementsJson); return Out;
}
TSharedPtr<FJsonObject> PracticeContract(const UOGEquipmentBehaviorDefinition& Definition,const FOGContentId& Skill)
{
    auto Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("object_id"),Definition.ObjectId.ToString());
    Out->SetStringField(TEXT("original_source_reference"),Definition.OriginalSourceReference);
    Out->SetBoolField(TEXT("requires_development_grant"),Definition.bRequiresDevelopmentGrant);
    Out->SetStringField(TEXT("attachment_requirements_json"),Definition.AttachmentRequirementsJson);
    Out->SetStringField(TEXT("continuing_use_requirements_json"),Definition.ContinuingUseRequirementsJson);
    TArray<TSharedPtr<FJsonValue>> Rules;
    for (const auto& Rule:Definition.PracticeRules) if (Applies(Rule,Skill)) Rules.Add(MakeShared<FJsonValueObject>(RuleContract(Rule)));
    Out->SetArrayField(TEXT("practice_rules"),Rules); return Out;
}
void AddSource(TArray<FOGDefinitionReference>& Out,const FOGDefinitionReference& Ref)
{
    if (!Out.ContainsByPredicate([&](const auto& Value)
        {return Value.System==Ref.System && Value.Id==Ref.Id && Value.MinimumVersion==Ref.MinimumVersion;})) Out.Add(Ref);
}
bool CaptureHeader(const TSharedPtr<FJsonObject>& Capture,FOGWorldProjectileView& P,int64& Tick,FString& Error)
{
    FString Schema,Identity,Version;
    if (!Capture || !Capture->TryGetStringField(TEXT("schema"),Schema) || Schema!=UseSchema ||
        !Id(Capture,TEXT("battle_id")).IsValid() || !ReadProjection(Capture,P) ||
        !Exact(Capture,TEXT("capture_world_tick_exact"),Tick) || Tick<0 ||
        !Capture->TryGetStringField(TEXT("source_identity_id"),Identity) || !FOGContentId(Identity).IsValid() ||
        !Capture->TryGetStringField(TEXT("source_version_at_launch_id"),Version) || !FOGContentId(Version).IsValid())
    { Error=TEXT("The delayed equipment capture lacks its exact launch-time identity and clock."); return false; }
    return true;
}
bool LegacyHasClaim(const TSharedPtr<FJsonObject>& Capture,const FOGContentId& Skill)
{
    auto* Library=UOGDefinitionLibrary::Get(); const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!Library || !Capture || !Capture->TryGetArrayField(TEXT("items"),Items)) return false;
    for (const auto& Value:*Items)
    {
        const auto Row=Value?Value->AsObject():nullptr; const TArray<TSharedPtr<FJsonValue>>* Behaviors=nullptr;
        if (!Row || !Row->TryGetArrayField(TEXT("usable_behaviors"),Behaviors)) continue;
        for (const auto& Behavior:*Behaviors)
        {
            if (!Behavior || Behavior->Type!=EJson::String) continue;
            const auto* Definition=Cast<UOGEquipmentBehaviorDefinition>(Library->Resolve(TEXT("equipment_behavior"),FOGContentId(Behavior->AsString())));
            if (Definition && Definition->PracticeRules.ContainsByPredicate([&](const auto& Rule){return Applies(Rule,Skill);})) return true;
        }
    }
    return false;
}
bool CaptureMatchesLaunch(const FOGWorldEvent& Launch,const TSharedPtr<FJsonObject>& Payload,
    const FOGWorldProjectileView& P,TSharedPtr<FJsonObject>& Capture,FString& Error)
{
    if (!ObjectField(Payload,TEXT("projectile_equipment_use"),Capture))
    { Error=TEXT("The original independent launch has no retained physical equipment capture."); return false; }
    if (!Capture->HasField(TEXT("schema")))
    {
        if (LegacyHasClaim(Capture,P.SkillId))
        { Error=TEXT("This legacy launch predates exact delayed-practice source and model evidence; it cannot earn a newly installed contact rule."); return false; }
        return true;
    }
    FOGWorldProjectileView Captured; int64 Tick=-1; FString Identity,ExpectedIdentity;
    if (!CaptureHeader(Capture,Captured,Tick,Error) || !SameProjection(Captured,P) || Tick!=Launch.WorldTick ||
        Id(Capture,TEXT("battle_id"))!=Id(Payload,TEXT("battle_id")) ||
        !Capture->TryGetStringField(TEXT("source_identity_id"),Identity) ||
        !Payload->TryGetStringField(TEXT("source_identity_id"),ExpectedIdentity) || Identity!=ExpectedIdentity)
    { if (Error.IsEmpty()) Error=TEXT("The delayed equipment capture belongs to a different actual launch."); return false; }
    return true;
}
bool HasOriginalLaunchAncestor(IOGWorldStore& Store,const FOGWorldEvent& Contact,const FOGWorldEvent& Launch,
    const FOGEntityId& Battle,FString& Error)
{
    auto Current=Contact; TSet<FOGEntityId> Seen;
    while (Current.EventId!=Launch.EventId)
    {
        TSharedPtr<FJsonObject> Payload; double Version=0;
        if (Seen.Contains(Current.EventId) || !Parse(Current.PayloadJson,Payload,Error) ||
            Id(Payload,TEXT("battle_id"))!=Battle || !Current.RelatedEntities.Contains(Battle) ||
            !Payload->TryGetNumberField(TEXT("combat_receipt_chain_version"),Version) || Version!=1)
        { if (Error.IsEmpty()) Error=TEXT("The accepted contact has no intact canonical ancestry to its original launch."); return false; }
        Seen.Add(Current.EventId); const auto Parent=Id(Payload,TEXT("previous_combat_receipt_id"));
        bool Found=false; FOGWorldEvent Prior;
        if (!Parent.IsValid() || !Store.TryReadWorldEvent(Parent,Found,Prior,Error) || !Found ||
            Prior.WorldTick>Current.WorldTick || Prior.WorldTick<Launch.WorldTick)
        { if (Error.IsEmpty()) Error=TEXT("The projectile launch is not an actual earlier combat receipt of this contact."); return false; }
        Current=MoveTemp(Prior);
    }
    return Current.EventType==LaunchType && Current.PayloadJson==Launch.PayloadJson;
}
}

bool FOGEquipmentGameplayService::CaptureProjectileUse(const FOGTurnBattleState& AtLaunch,
    const FOGWorldProjectileView& Projectile,int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error) const
{
    Out.Reset(); const auto* Source=AtLaunch.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Projectile.SourceUnitId;});
    if (!Store.IsWriteTransactionActive() || Tick<0 || !AtLaunch.BattleId.IsValid() || !Source ||
        Projectile.ProjectileId!=FOGTurnBattle::WorldProjectileId(Projectile.CastId,Projectile.StepIndex,Projectile.DeliveryIndex) ||
        Projectile.LaunchedAtMilliseconds!=AtLaunch.WorldElapsedMilliseconds || !Projectile.AcceptedVersion.IsValid())
    { Error=TEXT("Delayed equipment use must be captured at the original accepted native launch frontier."); return false; }
    auto SourceState=AtLaunch; SourceState.Units={*Source};
    if (!CaptureUse(SourceState,Tick,Out,Error)) return false;
    Out->SetStringField(TEXT("schema"),UseSchema); WriteProjection(Projectile,Out);
    Out->SetStringField(TEXT("capture_world_tick_exact"),LexToString(Tick));
    Out->SetStringField(TEXT("source_identity_id"),Source->IdentityId.ToString());
    Out->SetStringField(TEXT("source_version_at_launch_id"),Source->SkillSet.CurrentForm.ToString());
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Out->TryGetArrayField(TEXT("items"),Rows)) return false;
    TArray<TSharedPtr<FJsonValue>> Retained; auto* Library=UOGDefinitionLibrary::Get();
    for (const auto& Value:*Rows)
    {
        const auto Row=Value->AsObject(); const TArray<TSharedPtr<FJsonValue>>* Behaviors=nullptr;
        if (!Row || !Row->TryGetArrayField(TEXT("usable_behaviors"),Behaviors)) return false;
        TArray<TSharedPtr<FJsonValue>> Supported; auto Sources=MakeShared<FJsonObject>(); auto Earned=MakeShared<FJsonObject>();
        TSharedPtr<FJsonObject> OriginalEarned;
        if (!ObjectField(Row,TEXT("development_receipts"),OriginalEarned)) return false;
        for (const auto& Behavior:*Behaviors)
        {
            const auto* Definition=Library?Cast<UOGEquipmentBehaviorDefinition>(Library->Resolve(TEXT("equipment_behavior"),FOGContentId(Behavior->AsString()))):nullptr;
            if (!Definition) { Error=TEXT("The original equipment practice source disappeared during native launch."); return false; }
            if (!Definition->PracticeRules.ContainsByPredicate([&](const auto& Rule){return Applies(Rule,Projectile.SkillId);})) continue;
            TSharedPtr<FJsonObject> Provenance;
            if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*const_cast<UOGEquipmentBehaviorDefinition*>(Definition),Host,Provenance,Error)) return false;
            auto Proof=MakeShared<FJsonObject>(); Proof->SetObjectField(TEXT("definition_provenance"),Provenance);
            Proof->SetObjectField(TEXT("practice_contract"),PracticeContract(*Definition,Projectile.SkillId));
            Sources->SetObjectField(Definition->DefinitionId.ToString(),Proof); Supported.Add(Behavior);
            FString Receipt;
            if (OriginalEarned->TryGetStringField(Definition->DefinitionId.ToString(),Receipt)) Earned->SetStringField(Definition->DefinitionId.ToString(),Receipt);
        }
        if (Supported.IsEmpty()) continue;
        bool Found=false; FOGItemInstanceRecord Item; FOGEquipmentDevelopmentProjection Model;
        if (!Store.TryReadItemInstance(Id(Row,TEXT("item_id")),Found,Item,Error) || !Found ||
            !FOGEquipmentDevelopmentService::Read(Store,Item,Tick,Model,Error,Host)) return false;
        Row->SetStringField(TEXT("created_world_tick_exact"),LexToString(Item.CreatedWorldTick));
        Row->SetStringField(TEXT("owner_at_launch_id"),Item.OwnerEntityId.ToString());
        Row->SetStringField(TEXT("model_development_receipt_id"),Model.ReceiptId.IsValid()?Model.ReceiptId.ToString():TEXT(""));
        Row->SetArrayField(TEXT("usable_behaviors"),Supported); Row->SetObjectField(TEXT("development_receipts"),Earned);
        Row->SetObjectField(TEXT("behavior_sources"),Sources); Retained.Add(MakeShared<FJsonValueObject>(Row));
    }
    Out->SetArrayField(TEXT("items"),Retained);
    TArray<FOGDefinitionReference> Sources;
    return CollectProjectileUseSources(Out,Tick,Sources,Error);
}

bool FOGEquipmentGameplayService::CollectProjectileUseSources(const TSharedPtr<FJsonObject>& Capture,int64 Tick,
    TArray<FOGDefinitionReference>& Out,FString& Error) const
{
    Out.Reset();
    if (!Capture) { Error=TEXT("Independent equipment source retention requires its immutable launch capture."); return false; }
    if (!Capture->HasField(TEXT("schema"))) return true;
    FOGWorldProjectileView P; int64 LaunchedTick=-1;
    if (!CaptureHeader(Capture,P,LaunchedTick,Error) || Tick<LaunchedTick) return false;
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!Capture->TryGetArrayField(TEXT("items"),Items)) { Error=TEXT("The launch equipment capture has no item list."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); TSet<FOGEntityId> ItemIds;
    for (const auto& Value:*Items)
    {
        const auto Row=Value?Value->AsObject():nullptr; const auto ItemId=Id(Row,TEXT("item_id"));
        FString Object,Slot,Rank,Quality; int64 Created=-1; FOGEntityId Development;
        TSharedPtr<FJsonObject> Sources,Earned; const TArray<TSharedPtr<FJsonValue>>* Behaviors=nullptr;
        if (!Row || !ItemId.IsValid() || ItemIds.Contains(ItemId) || Id(Row,TEXT("wearer_id"))!=P.SourceUnitId ||
            !Row->TryGetStringField(TEXT("object_id"),Object) || !FOGContentId(Object).IsValid() ||
            !Row->TryGetStringField(TEXT("slot_id"),Slot) || !FOGContentId(Slot).IsValid() ||
            !Row->TryGetStringField(TEXT("rank_id"),Rank) || !Row->TryGetStringField(TEXT("quality_id"),Quality) ||
            !Exact(Row,TEXT("created_world_tick_exact"),Created) || Created<0 || Created>LaunchedTick ||
            !OptionalReceipt(Row,TEXT("model_development_receipt_id"),Development) ||
            !ObjectField(Row,TEXT("behavior_sources"),Sources) || !ObjectField(Row,TEXT("development_receipts"),Earned) ||
            !Row->TryGetArrayField(TEXT("usable_behaviors"),Behaviors) || Behaviors->IsEmpty() || Sources->Values.Num()!=Behaviors->Num())
        { Error=TEXT("The launch equipment record lost its original wearer, item, model or distinct authored profiles."); return false; }
        ItemIds.Add(ItemId); bool Found=false; FOGItemInstanceRecord Actual; FOGContentId OriginalModel;
        TArray<FOGDefinitionReference> ModelSources;
        if (!Store.TryReadItemInstance(ItemId,Found,Actual,Error) || !Found || Actual.CreatedWorldTick!=Created ||
            !FOGEquipmentDevelopmentService::ReadModelAtAdmission(Store,Actual,LaunchedTick,Tick,&Development,OriginalModel,ModelSources,Error,Host) ||
            OriginalModel!=FOGContentId(Object))
        { if (Error.IsEmpty()) Error=TEXT("Delayed equipment practice no longer proves the original immutable item and its model at launch."); return false; }
        for (const auto& Ref:ModelSources) AddSource(Out,Ref);
        TSet<FOGContentId> ProfileIds;
        for (const auto& Behavior:*Behaviors)
        {
            if (!Behavior || Behavior->Type!=EJson::String)
            { Error=TEXT("A delayed equipment profile has no exact installed identity."); return false; }
            const FOGContentId Profile(Behavior->AsString());
            auto* Definition=Library?Cast<UOGEquipmentBehaviorDefinition>(Library->Resolve(TEXT("equipment_behavior"),Profile)):nullptr;
            TSharedPtr<FJsonObject> Proof,Provenance,Contract,Current;
            if (!Profile.IsValid() || ProfileIds.Contains(Profile) || !Definition || Definition->ObjectId!=OriginalModel ||
                !Definition->ValidateDefinition(Error) || !ObjectField(Sources,*Profile.ToString(),Proof) ||
                !ObjectField(Proof,TEXT("definition_provenance"),Provenance) || !ObjectField(Proof,TEXT("practice_contract"),Contract) ||
                !Definition->PracticeRules.ContainsByPredicate([&](const auto& Rule){return Applies(Rule,P.SkillId);}) ||
                Encode(Contract)!=Encode(PracticeContract(*Definition,P.SkillId)) ||
                !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Current,Error) || Encode(Current)!=Encode(Provenance))
            { if (Error.IsEmpty()) Error=TEXT("Delayed equipment practice requires the exact installed profile and authored rule revisions captured at launch."); return false; }
            ProfileIds.Add(Profile); FOGDefinitionReference Ref; Ref.System=TEXT("equipment_behavior"); Ref.Id=Profile; AddSource(Out,Ref);
            FString EarnedText;
            if (Earned->TryGetStringField(Profile.ToString(),EarnedText))
            {
                FGuid Guid; TArray<FOGDefinitionReference> Dependencies;
                if (!FGuid::Parse(EarnedText,Guid) || !Guid.IsValid() ||
                    !FOGEquipmentDevelopmentService::ReadBehaviorAtReceipt(Store,ItemId,Profile,FOGEntityId(Guid),LaunchedTick,Dependencies,Error,Host)) return false;
                for (const auto& Dependency:Dependencies) AddSource(Out,Dependency);
            }
            else if (Definition->bRequiresDevelopmentGrant)
            { Error=TEXT("The launch equipment profile lacks the original earned development receipt."); return false; }
        }
        for (const auto& Pair:Earned->Values)
            if (!ProfileIds.Contains(FOGContentId(Pair.Key)))
            { Error=TEXT("The launch equipment capture contains an unrelated earned behavior source."); return false; }
    }
    return true;
}

bool FOGEquipmentGameplayService::ReadProjectileUseSources(const FOGEntityId& Battle,const FOGWorldProjectileView& Projectile,
    int64 Tick,TArray<FOGDefinitionReference>& Out,FString& Error) const
{
    Out.Reset(); FOGWorldEvent Launch; TSharedPtr<FJsonObject> Payload,Capture;
    if (!Battle.IsValid() || !ReadUniqueLaunch(Store,Projectile.ProjectileId,Launch,Error) || Launch.WorldTick>Tick ||
        !MatchesReceipt(Launch,Battle,Projectile,TEXT("launch"),Payload,Error) ||
        !CaptureMatchesLaunch(Launch,Payload,Projectile,Capture,Error)) return false;
    return CollectProjectileUseSources(Capture,Tick,Out,Error);
}

bool FOGEquipmentGameplayService::ReadEncounterProjectileUseSources(const FOGEntityId& Battle,int64 Tick,
    TArray<FOGDefinitionReference>& Out,FString& Error) const
{
    Out.Reset(); FOGWorldEventCursor Cursor; TSet<FOGEntityId> Seen,Projectiles;
    if (!Battle.IsValid() || Tick<0) { Error=TEXT("Encounter equipment sources require the actual battle and canonical tick."); return false; }
    for (;;)
    {
        TArray<FOGWorldEvent> Page; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Battle,LaunchType,false,128,Cursor,Page,Next,Error)) return false;
        for (const auto& Launch:Page)
        {
            TSharedPtr<FJsonObject> Payload,Native,Capture; FOGWorldProjectileView P; TArray<FOGDefinitionReference> Sources;
            if (Seen.Contains(Launch.EventId) || Launch.EventType!=LaunchType || Launch.WorldTick>Tick ||
                !Parse(Launch.PayloadJson,Payload,Error) || !ObjectField(Payload,TEXT("native_projectile"),Native) ||
                !ReadProjection(Native,P) || Projectiles.Contains(P.ProjectileId) ||
                !MatchesReceipt(Launch,Battle,P,TEXT("launch"),Payload,Error) ||
                !CaptureMatchesLaunch(Launch,Payload,P,Capture,Error) || !CollectProjectileUseSources(Capture,Tick,Sources,Error))
            { if (Error.IsEmpty()) Error=TEXT("Encounter equipment source closure contains an ambiguous original projectile launch."); return false; }
            Seen.Add(Launch.EventId); Projectiles.Add(P.ProjectileId);
            for (const auto& Source:Sources) AddSource(Out,Source);
        }
        if (!Next.EventId.IsValid()) break;
        if (Next.EventId==Cursor.EventId || !Seen.Contains(Next.EventId))
        { Error=TEXT("Encounter projectile source history did not advance through its exact launch receipts."); return false; }
        Cursor=Next;
    }
    return true;
}

bool FOGEquipmentGameplayService::ReadProjectileContactUse(const FOGWorldEvent& Contact,bool bResolveSources,
    bool& Applicable,FOGWorldEvent& Launch,TSharedPtr<FJsonObject>& Capture,FString& Error) const
{
    Applicable=false; Launch={}; Capture.Reset(); bool Found=false; FOGWorldEvent Saved;
    if (Contact.EventType!=ContactType || !Store.TryReadWorldEvent(Contact.EventId,Found,Saved,Error) || !Found ||
        Saved.EventType!=Contact.EventType || Saved.WorldTick!=Contact.WorldTick || Saved.PrimaryEntity!=Contact.PrimaryEntity ||
        Saved.RelatedEntities!=Contact.RelatedEntities || Saved.PayloadJson!=Contact.PayloadJson)
    { if (Error.IsEmpty()) Error=TEXT("Delayed equipment practice requires the actual appended native contact receipt."); return false; }
    TSharedPtr<FJsonObject> Payload,Native;
    if (!Parse(Contact.PayloadJson,Payload,Error) || !ObjectField(Payload,TEXT("native_projectile"),Native))
    { if (Error.IsEmpty()) Error=TEXT("Delayed equipment practice has no original native contact evidence."); return false; }
    bool Accepted=false;
    // Interception returns before this flag is authored. Other contacts can be
    // real physical observations without an accepted body operation.
    if (!Native->TryGetBoolField(TEXT("accepted_body_contact"),Accepted) || !Accepted) return true;
    FOGWorldProjectileView P; int64 Observed=-1; bool Intercepted=false;
    const auto Battle=Id(Payload,TEXT("battle_id")); const auto Target=Id(Native,TEXT("hit_unit_id"));
    const TArray<TSharedPtr<FJsonValue>>* Targets=nullptr;
    if (!ReadProjection(Native,P) || !Battle.IsValid() || !Target.IsValid() ||
        !Exact(Native,TEXT("observed_world_ms_exact"),Observed) || Observed<P.LaunchedAtMilliseconds || Observed>=P.ExpiresAtMilliseconds ||
        (Native->TryGetBoolField(TEXT("field_intercepted"),Intercepted) && Intercepted) ||
        !Payload->TryGetArrayField(TEXT("target_unit_ids"),Targets) || Targets->Num()!=1 ||
        !(*Targets)[0] || (*Targets)[0]->Type!=EJson::String || (*Targets)[0]->AsString()!=Target.ToString() ||
        !MatchesReceipt(Contact,Battle,P,TEXT("contact"),Payload,Error) ||
        !ReadUniqueLaunch(Store,P.ProjectileId,Launch,Error) || Launch.WorldTick>Contact.WorldTick || Launch.PrimaryEntity!=Contact.PrimaryEntity)
    { if (Error.IsEmpty()) Error=TEXT("Equipment practice cannot attribute an unaccepted physical observation to a delayed hit."); return false; }
    TSharedPtr<FJsonObject> Original;
    if (!MatchesReceipt(Launch,Battle,P,TEXT("launch"),Original,Error) || !CaptureMatchesLaunch(Launch,Original,P,Capture,Error) ||
        !HasOriginalLaunchAncestor(Store,Contact,Launch,Battle,Error)) return false;
    if (!Capture->HasField(TEXT("schema"))) return true;
    TArray<FOGDefinitionReference> Sources;
    if (bResolveSources && !CollectProjectileUseSources(Capture,Contact.WorldTick,Sources,Error)) return false;
    // The existing equipment contract grants at most one practice claim per
    // delivery. Later contacts still retain their own damage and witnesses.
    double Prior=0;
    if (Native->HasField(TEXT("prior_body_passes")) &&
        (!Native->TryGetNumberField(TEXT("prior_body_passes"),Prior) || !FMath::IsFinite(Prior) ||
         Prior<0 || Prior>MAX_int32 || Prior!=FMath::FloorToDouble(Prior)))
    { Error=TEXT("Invalid native body contact ordinal."); return false; }
    Applicable=Prior==0; return true;
}

FOGEntityId FOGEquipmentGameplayService::ProjectilePracticeId(const FOGEntityId& Battle,const FOGEntityId& Projectile,
    const FOGEntityId& Item,const FOGContentId& Definition,FName Rule)
{
    const FString Key=TEXT("equipment_projectile_practice:")+Battle.ToString()+TEXT(":")+Projectile.ToString()+TEXT(":")+
        Item.ToString()+TEXT(":")+Definition.ToString()+TEXT(":")+Rule.ToString();
    FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Guid); return FOGEntityId(Guid);
}

namespace
{
bool ReadGrades(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,TArray<FOGObjectPracticeGrade>& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; Out.Reset(); int64 Previous=-1; TSet<FOGContentId> Seen;
    if (!Object->TryGetArrayField(Key,Rows)) return false;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value?Value->AsObject():nullptr; FString Grade; FOGObjectPracticeGrade Entry;
        if (!Row || !Row->TryGetStringField(TEXT("grade_id"),Grade) || !FOGContentId(Grade).IsValid() ||
            !Exact(Row,TEXT("minimum_exact"),Entry.MinimumValue) || Entry.MinimumValue<0 || Entry.MinimumValue<=Previous ||
            Seen.Contains(FOGContentId(Grade))) return false;
        Entry.GradeId=FOGContentId(Grade); Previous=Entry.MinimumValue; Seen.Add(Entry.GradeId); Out.Add(Entry);
    }
    return true;
}
bool ReadRule(const TSharedPtr<FJsonObject>& Object,FOGEquipmentPracticeRule& Out)
{
    Out={}; FString Rule,Proficiency;
    const TArray<TSharedPtr<FJsonValue>>* Types=nullptr; const TArray<TSharedPtr<FJsonValue>>* Skills=nullptr;
    if (!Object || !Object->TryGetStringField(TEXT("rule_id"),Rule) || Rule.IsEmpty() ||
        !Object->TryGetBoolField(TEXT("any_completed_skill"),Out.bAnyCompletedSkill) ||
        !Object->TryGetArrayField(TEXT("source_event_types"),Types) || !Object->TryGetArrayField(TEXT("source_skill_ids"),Skills) ||
        !Exact(Object,TEXT("affinity_gain_exact"),Out.AffinityGain) || Out.AffinityGain<0 ||
        !Exact(Object,TEXT("proficiency_gain_exact"),Out.ProficiencyGain) || Out.ProficiencyGain<0 ||
        (Out.AffinityGain==0 && Out.ProficiencyGain==0) || !Object->TryGetStringField(TEXT("proficiency_id"),Proficiency) ||
        !Object->TryGetStringField(TEXT("requirements_json"),Out.RequirementsJson) ||
        !ReadGrades(Object,TEXT("affinity_milestones"),Out.AffinityMilestones) ||
        !ReadGrades(Object,TEXT("proficiency_grades"),Out.ProficiencyGrades)) return false;
    Out.RuleId=FName(Rule); Out.ProficiencyId=FOGContentId(Proficiency);
    if (Out.RuleId.IsNone() || (Out.ProficiencyGain>0 && !Out.ProficiencyId.IsValid())) return false;
    for (const auto& Type:*Types)
    { if (!Type || Type->Type!=EJson::String) return false; Out.SourceEventTypes.Add(FName(Type->AsString())); }
    for (const auto& Skill:*Skills)
    {
        if (!Skill || Skill->Type!=EJson::String || !FOGContentId(Skill->AsString()).IsValid()) return false;
        Out.SourceSkillIds.Add(FOGContentId(Skill->AsString()));
    }
    return !Out.SourceEventTypes.IsEmpty() && (Out.bAnyCompletedSkill || !Out.SourceSkillIds.IsEmpty());
}
FOGContentId GradeAt(const TArray<FOGObjectPracticeGrade>& Grades,int64 Value,const FOGContentId& Previous)
{
    auto Out=Previous;
    for (const auto& Grade:Grades) if (Value>=Grade.MinimumValue) Out=Grade.GradeId;
    return Out;
}
bool GainMatches(const TSharedPtr<FJsonObject>& Payload,const TCHAR* BeforeField,const TCHAR* AfterField,int64 Gain)
{
    int64 Before=-1,After=-1;
    return Exact(Payload,BeforeField,Before) && Before>=0 && Gain>0 && Before<=MAX_int64-Gain &&
        Exact(Payload,AfterField,After) && After==Before+Gain;
}
}

bool FOGEquipmentGameplayService::VerifyProjectilePracticeReceipt(const FOGWorldEvent& Receipt,FString& Error) const
{
    TSharedPtr<FJsonObject> Payload;
    if (!Parse(Receipt.PayloadJson,Payload,Error)) return false;
    // Ordinary combat and object-use proficiency retain their established proof.
    if (!Payload->HasField(TEXT("projectile_launch_event_id")) && !Payload->HasField(TEXT("schema"))) return true;
    FString Schema,DefinitionText,RuleText; bool Found=false; FOGWorldEvent Saved,Contact,Launch;
    const auto ContactId=Id(Payload,TEXT("source_event_id")); const auto Item=Id(Payload,TEXT("item_id"));
    const auto Wearer=Id(Payload,TEXT("wearer_id")); const auto Battle=Id(Payload,TEXT("battle_id"));
    const auto Projectile=Id(Payload,TEXT("projectile_id"));
    if (Receipt.EventType!=TEXT("equipment.practice_applied") || !Receipt.EventId.IsValid() ||
        !Payload->TryGetStringField(TEXT("schema"),Schema) || Schema!=PracticeSchema || !ContactId.IsValid() ||
        !Item.IsValid() || !Wearer.IsValid() || !Battle.IsValid() || !Projectile.IsValid() || Receipt.PrimaryEntity!=Wearer ||
        !Payload->TryGetStringField(TEXT("definition_id"),DefinitionText) || !FOGContentId(DefinitionText).IsValid() ||
        !Payload->TryGetStringField(TEXT("rule_id"),RuleText) || FName(RuleText).IsNone() ||
        Receipt.EventId!=ProjectilePracticeId(Battle,Projectile,Item,FOGContentId(DefinitionText),FName(RuleText)) ||
        !Store.TryReadWorldEvent(Receipt.EventId,Found,Saved,Error) || !Found || Saved.EventType!=Receipt.EventType ||
        Saved.WorldTick!=Receipt.WorldTick || Saved.PrimaryEntity!=Receipt.PrimaryEntity ||
        Saved.RelatedEntities!=Receipt.RelatedEntities || Saved.PayloadJson!=Receipt.PayloadJson ||
        !Store.TryReadWorldEvent(ContactId,Found,Contact,Error) || !Found || Contact.WorldTick!=Receipt.WorldTick)
    { if (Error.IsEmpty()) Error=TEXT("Retained delayed equipment practice has no exact canonical step claim and contact receipt."); return false; }
    bool Applicable=false; TSharedPtr<FJsonObject> Capture;
    // Do not resolve the current item here. A later evolution may lawfully cite
    // this practice; following that later chain would create a causal cycle.
    if (!ReadProjectileContactUse(Contact,false,Applicable,Launch,Capture,Error) || !Applicable) return false;
    FOGWorldProjectileView P; int64 LaunchTick=-1,RecordedTick=-1,RecordedSequence=-1; int32 RecordedStep=INDEX_NONE;
    if (!CaptureHeader(Capture,P,LaunchTick,Error) || Id(Capture,TEXT("battle_id"))!=Battle || P.ProjectileId!=Projectile ||
        P.SourceUnitId!=Wearer || Id(Payload,TEXT("cast_id"))!=P.CastId || Id(Payload,TEXT("projectile_launch_event_id"))!=Launch.EventId ||
        !Exact(Payload,TEXT("launch_world_tick_exact"),RecordedTick) || RecordedTick!=LaunchTick ||
        !Exact(Payload,TEXT("launch_sequence_exact"),RecordedSequence) || RecordedSequence!=P.LaunchSequence ||
        !Step(Payload,RecordedStep) || RecordedStep!=P.StepIndex || !Receipt.RelatedEntities.Contains(Item) ||
        !Receipt.RelatedEntities.Contains(ContactId) || !Receipt.RelatedEntities.Contains(Launch.EventId) ||
        !Receipt.RelatedEntities.Contains(Projectile) || !Receipt.RelatedEntities.Contains(P.CastId) || !Receipt.RelatedEntities.Contains(Battle))
    { if (Error.IsEmpty()) Error=TEXT("Retained equipment practice differs from the original independent launch causality."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr; TSharedPtr<FJsonObject> Row,Physical;
    if (!Capture->TryGetArrayField(TEXT("items"),Items) || !ObjectField(Payload,TEXT("physical_use"),Physical)) return false;
    for (const auto& Value:*Items)
    {
        const auto Candidate=Value?Value->AsObject():nullptr;
        if (!Candidate || Id(Candidate,TEXT("item_id"))!=Item) continue;
        if (Row) { Error=TEXT("The original launch repeats the credited immutable equipment item."); return false; }
        Row=Candidate;
    }
    TSharedPtr<FJsonObject> Sources,Proof,OriginalProvenance,Provenance,Contract;
    FString Object,ContractObject; const TArray<TSharedPtr<FJsonValue>>* Rules=nullptr;
    if (!Row || Id(Row,TEXT("wearer_id"))!=Wearer || Encode(Row)!=Encode(Physical) ||
        !Row->TryGetStringField(TEXT("object_id"),Object) || !ObjectField(Row,TEXT("behavior_sources"),Sources) ||
        !ObjectField(Sources,*DefinitionText,Proof) || !ObjectField(Proof,TEXT("definition_provenance"),OriginalProvenance) ||
        !ObjectField(Payload,TEXT("definition_provenance"),Provenance) || Encode(OriginalProvenance)!=Encode(Provenance) ||
        !ObjectField(Proof,TEXT("practice_contract"),Contract) || !Contract->TryGetStringField(TEXT("object_id"),ContractObject) ||
        Object!=ContractObject || !Contract->TryGetArrayField(TEXT("practice_rules"),Rules))
    { Error=TEXT("Retained equipment practice does not preserve the original physical use and authored profile proof."); return false; }
    FOGEquipmentPracticeRule Rule; bool HasRule=false;
    for (const auto& Value:*Rules)
    {
        const auto Candidate=Value?Value->AsObject():nullptr; FString Name;
        if (!Candidate || !Candidate->TryGetStringField(TEXT("rule_id"),Name)) return false;
        if (FName(Name)!=FName(RuleText)) continue;
        if (HasRule || !ReadRule(Candidate,Rule) || !Applies(Rule,P.SkillId))
        { Error=TEXT("The original delayed equipment rule is missing, repeated or inapplicable to this accepted skill."); return false; }
        HasRule=true;
    }
    if (!HasRule) { Error=TEXT("The delayed practice claim names a rule absent from its original launch."); return false; }
    if (Rule.AffinityGain>0)
    {
        int64 After=-1; FString BeforeGrade,AfterGrade;
        if (!GainMatches(Payload,TEXT("affinity_before_exact"),TEXT("affinity_after_exact"),Rule.AffinityGain) ||
            !Exact(Payload,TEXT("affinity_after_exact"),After) ||
            !Payload->TryGetStringField(TEXT("affinity_milestone_before_id"),BeforeGrade) ||
            !Payload->TryGetStringField(TEXT("affinity_milestone_after_id"),AfterGrade) ||
            GradeAt(Rule.AffinityMilestones,After,FOGContentId(BeforeGrade))!=FOGContentId(AfterGrade))
        { Error=TEXT("Delayed equipment affinity does not match the original authored gain and milestone."); return false; }
    }
    else if (Payload->HasField(TEXT("affinity_before_exact")) || Payload->HasField(TEXT("affinity_after_exact")))
    { Error=TEXT("The original delayed equipment rule did not grant affinity."); return false; }
    if (Rule.ProficiencyGain>0)
    {
        if (Payload->HasField(TEXT("proficiency_id")))
        {
            int64 After=-1; FString Proficiency,BeforeGrade,AfterGrade;
            if (Payload->HasField(TEXT("proficiency_credit_receipt_id")) ||
                !Payload->TryGetStringField(TEXT("proficiency_id"),Proficiency) || FOGContentId(Proficiency)!=Rule.ProficiencyId ||
                !GainMatches(Payload,TEXT("proficiency_before_exact"),TEXT("proficiency_after_exact"),Rule.ProficiencyGain) ||
                !Exact(Payload,TEXT("proficiency_after_exact"),After) ||
                !Payload->TryGetStringField(TEXT("proficiency_grade_before_id"),BeforeGrade) ||
                !Payload->TryGetStringField(TEXT("proficiency_grade_id"),AfterGrade) ||
                GradeAt(Rule.ProficiencyGrades,After,FOGContentId(BeforeGrade))!=FOGContentId(AfterGrade))
            { Error=TEXT("Delayed equipment proficiency does not match the original authored gain and grade."); return false; }
        }
        else
        {
            // Multiple worn copies retain individual affinity but share the
            // pre-existing one-profile/rule proficiency credit for this step.
            const auto Credit=Id(Payload,TEXT("proficiency_credit_receipt_id")); FOGWorldEvent Credited; TSharedPtr<FJsonObject> Other;
            FString OtherDefinition,OtherRule,OtherProficiency;
            if (!Credit.IsValid() || Credit==Receipt.EventId || !Store.TryReadWorldEvent(Credit,Found,Credited,Error) || !Found ||
                Credited.WorldTick!=Receipt.WorldTick || Credited.PrimaryEntity!=Wearer || !Parse(Credited.PayloadJson,Other,Error) ||
                Other->HasField(TEXT("proficiency_credit_receipt_id")) || Id(Other,TEXT("source_event_id"))!=ContactId ||
                Id(Other,TEXT("projectile_id"))!=Projectile || !Other->TryGetStringField(TEXT("definition_id"),OtherDefinition) ||
                OtherDefinition!=DefinitionText || !Other->TryGetStringField(TEXT("rule_id"),OtherRule) || FName(OtherRule)!=Rule.RuleId ||
                !Other->TryGetStringField(TEXT("proficiency_id"),OtherProficiency) || FOGContentId(OtherProficiency)!=Rule.ProficiencyId ||
                !VerifyProjectilePracticeReceipt(Credited,Error))
            { if (Error.IsEmpty()) Error=TEXT("The suppressed duplicate proficiency has no original single-step credit."); return false; }
        }
    }
    else if (Payload->HasField(TEXT("proficiency_id")) || Payload->HasField(TEXT("proficiency_credit_receipt_id")))
    { Error=TEXT("The original delayed equipment rule did not grant proficiency."); return false; }
    return true;
}
