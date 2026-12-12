#include "World/OGEquipmentGameplayService.h"
#include "Characters/OGCharacterConstitution.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGEquipmentDevelopmentService.h"
#include "Combat/OGTurnBattle.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString Encode(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
FOGEntityId Id(const FString& Key)
{ FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,G); return FOGEntityId(G); }
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) && Object) return true;
    Error=TEXT("Equipment execution requires intact canonical object state."); return false;
}
FOGEntityId Field(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{ FString Text; FGuid G; return Object->TryGetStringField(Key,Text) && FGuid::Parse(Text,G)?FOGEntityId(G):FOGEntityId(); }
bool AddExact(int64 Before,int64 Gain,int64& After,FString& Error)
{
    if (Before<0 || Gain<0 || Before>MAX_int64-Gain)
    { Error=TEXT("Equipment development cannot represent the exact authored quantity."); return false; }
    After=Before+Gain; return true;
}
FOGContentId Grade(const TArray<FOGObjectPracticeGrade>& Grades,int64 Value,const FOGContentId& Previous)
{
    FOGContentId Result=Previous;
    for (const auto& Entry:Grades) if (Value>=Entry.MinimumValue) Result=Entry.GradeId;
    return Result;
}
bool Definitions(TArray<const UOGEquipmentBehaviorDefinition*>& Out,FString& Error)
{
    Out.Reset(); auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<UDataAsset*> Assets; Library->List(TEXT("equipment_behavior"),UOGEquipmentBehaviorDefinition::StaticClass(),Assets);
    for (auto* Asset:Assets)
    {
        const auto* Definition=CastChecked<UOGEquipmentBehaviorDefinition>(Asset);
        if (!Definition->ValidateDefinition(Error)) return false;
        Out.Add(Definition);
    }
    Out.Sort([](const auto& A,const auto& B){return A.DefinitionId.ToString()<B.DefinitionId.ToString();});
    return true;
}
bool EquipmentRequirements(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FString& Requirements,
    const FOGEntityId& Wearer,const FOGItemInstanceRecord& Item,const FOGContentId& Slot,
    TOptional<int64> Tick,bool& Allowed,FString& Error)
{
    Allowed=true; if (Requirements.IsEmpty()) return true;
    if (!Tick.IsSet() || Tick.GetValue()<0)
    { Error=TEXT("Authored equipment compatibility requires the current canonical World tick."); return false; }
    FOGStrategicRuleContext Context; Context.ActorId=Wearer; Context.SubjectId=Wearer; Context.TargetId=Item.ItemId;
    Context.WorldTick=Tick.GetValue(); Context.PackageHost=Host; Context.Bindings.Add(TEXT("item"),Item.ItemId);
    Context.Facts=MakeShared<FJsonObject>(); Context.Facts->SetStringField(TEXT("equipment_slot_id"),Slot.ToString());
    Context.Facts->SetStringField(TEXT("equipment_definition_id"),Item.DefinitionId.ToString());
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Wearer,Found,Presence,Error)) return false;
    if (Found && Presence.UpdatedWorldTick<=Tick.GetValue()) Context.LocationId=Presence.LocationId;
    return FOGStrategicRuleExecution::Evaluate(Store,Requirements,Context,Allowed,Error);
}
bool Development(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,TOptional<int64> Tick,
    FOGEquipmentDevelopmentProjection& Out,FString& Error,FOGOptionalPackageHost* Host)
{
    Out={}; TSharedPtr<FJsonObject> State;
    if (!Parse(Item.EvolutionStateJson,State,Error)) return false;
    if (!State->HasField(TEXT("earned_development"))) return true;
    if (!Tick.IsSet()) { Error=TEXT("An evolved item's physical use requires the actual canonical observation tick."); return false; }
    return FOGEquipmentDevelopmentService::Read(Store,Item,Tick.GetValue(),Out,Error,Host);
}
}

bool FOGEquipmentGameplayService::CanAttach(const FOGEntityId& Wearer,const FOGItemInstanceRecord& Item,
    const FOGContentId& Slot,TOptional<int64> Tick,bool& Allowed,FString& Error) const
{
    Allowed=true; TArray<const UOGEquipmentBehaviorDefinition*> Authored;
    if (!Definitions(Authored,Error)) return false;
    // Resolve only the wearer's own selected binding. A different body's
    // slot names cannot change attachment or upgrade eligibility.
    if (auto* Library=UOGDefinitionLibrary::Get())
    {
        bool Found=false; FName Kind; FString Json; int64 Revision=0;
        if (!Store.TryReadEntity(Wearer,Found,Kind,Json,Revision,Error)) return false;
        FOGContentId Profile;
        if (Found && !UOGSystemBindingComponent::ResolveCanonicalProfile(Store,Wearer,Json,Profile,Error)) return false;
        if (Profile.IsValid())
        {
            TArray<FOGSystemBindingEntry> Bindings;
            if (!UOGSystemBindingComponent::ResolveCanonicalBindings(Store,Wearer,Json,Bindings,Error)) return false;
            for (const auto& Entry:Bindings)
            {
                if (Entry.Definition.System!=TEXT("constitution")) continue;
                const auto* Definition=Cast<UOGCharacterConstitutionDefinition>(
                    Library->Resolve(Entry.Definition.System,Entry.Definition.Id));
                if (!Definition) { Error=TEXT("The wearer's authored physical slot source is unavailable."); return false; }
                if (!Definition->Parts.ContainsByPredicate([&](const auto& Part)
                    {return Part.SupportedEquipmentSlots.Contains(Slot);})) continue;
                if (!Tick.IsSet()) { Error=TEXT("An anatomical slot needs its actual observation time."); return false; }
                FOGFoundationCharacterContext Context; Context.EntityId=Wearer;
                FOGCommittedCharacterConstitution Body;
                if (!FOGCharacterConstitutionQuery::ResolveScoped(Store,Context,Host,Body,Error,Store.IsWriteTransactionActive(),Tick))
                    return false;
                if (Body.Projection.UnavailableEquipmentSlots.Contains(Slot)) { Allowed=false; return true; }
            }
        }
    }
    FOGEquipmentDevelopmentProjection Developed;
    if (!Development(Store,Item,Tick,Developed,Error,Host)) return false;
    for (const auto* Definition:Authored)
    {
        if (Definition->ObjectId!=Item.DefinitionId) continue;
        if (Definition->bRequiresDevelopmentGrant && !Developed.Behaviors.ContainsByPredicate([&](const auto& Grant)
            {return Grant.Behavior.Id==Definition->DefinitionId;})) continue;
        bool Fits=false;
        if (!EquipmentRequirements(Store,Host,Definition->AttachmentRequirementsJson,Wearer,Item,Slot,Tick,Fits,Error)) return false;
        if (!Fits) { Allowed=false; return true; }
    }
    return true;
}

bool FOGEquipmentGameplayService::ResolveFunctions(const FOGFoundationCharacterPhysicalProjection& Character,
    int64 Tick,TArray<FOGEquipmentFunctionGrant>& Out,FString& Error) const
{
    Out.Reset(); TArray<const UOGEquipmentBehaviorDefinition*> Authored;
    if (Tick<0 || !Definitions(Authored,Error)) return false;
    for (const auto& Equipped:Character.Equipment)
    {
        if (Equipped.bBroken) continue;
        bool Available=false;
        if (!FOGPhysicalItemStack::ReadAvailableAt(Equipped.Item,Tick,Available,Error)) return false;
        if (!Available) { Error=TEXT("Equipment functions cannot precede their retained physical state."); return false; }
        if (!FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Equipped.Binding,Error)) return false;
        FString CustodyReason;
        if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Equipped.Item,Available,CustodyReason,Error)) return false;
        if (!Available) continue;
        FOGEquipmentDevelopmentProjection Developed;
        if (!Development(Store,Equipped.Item,Tick,Developed,Error,Host)) return false;
        for (const auto* Definition:Authored)
        {
            if (Definition->ObjectId!=Equipped.Item.DefinitionId) continue;
            const auto* Earned=Developed.Behaviors.FindByPredicate([&](const auto& Grant){return Grant.Behavior.Id==Definition->DefinitionId;});
            if (Definition->bRequiresDevelopmentGrant && !Earned) continue;
            bool Usable=false;
            if (!EquipmentRequirements(Store,Host,Definition->ContinuingUseRequirementsJson,Character.Context.EntityId,
                Equipped.Item,Equipped.Binding.SlotId,Tick,Usable,Error)) return false;
            if (!Usable) continue;
            for (const auto& Function:Definition->Functions)
            {
                if ((!Function.RequiredRankId.IsEmpty() && Function.RequiredRankId!=Equipped.Item.CurrentRankId) ||
                    (!Function.RequiredQualityId.IsEmpty() && Function.RequiredQualityId!=Equipped.Item.QualityId)) continue;
                if (Function.MinimumAffinity>0 || !Function.RequiredAffinityMilestoneId.IsEmpty())
                {
                    if (!Equipped.bHasAffinity) continue;
                    if (Equipped.Affinity.UpdatedWorldTick>Tick)
                    { Error=TEXT("Equipment affinity cannot establish an earlier function."); return false; }
                    if (Equipped.Affinity.AffinityValue<Function.MinimumAffinity ||
                        (!Function.RequiredAffinityMilestoneId.IsEmpty() && Equipped.Affinity.MilestoneId!=Function.RequiredAffinityMilestoneId)) continue;
                }
                if (Function.ProficiencyId.IsValid())
                {
                    const auto* Practice=Character.Proficiencies.FindByPredicate([&](const auto& Row){return Row.ProficiencyId==Function.ProficiencyId;});
                    if (!Practice) continue;
                    if (Practice->UpdatedWorldTick>Tick) { Error=TEXT("Equipment proficiency cannot establish an earlier function."); return false; }
                    if (Practice->ProficiencyValue<Function.MinimumProficiency ||
                        (!Function.RequiredProficiencyGradeId.IsEmpty() && Practice->GradeId!=Function.RequiredProficiencyGradeId)) continue;
                }
                FOGStrategicRuleContext Context; Context.ActorId=Character.Context.EntityId;
                Context.SubjectId=Character.Context.EntityId; Context.TargetId=Equipped.Item.ItemId;
                Context.WorldTick=Tick; Context.PackageHost=Host;
                if (Character.bHasPresence) Context.LocationId=Character.Presence.LocationId;
                Context.Bindings.Add(TEXT("item"),Equipped.Item.ItemId);
                bool Eligible=false;
                if (!FOGStrategicRuleExecution::Evaluate(Store,Function.RequirementsJson,Context,Eligible,Error)) return false;
                if (Eligible)
                {
                    FOGEquipmentFunctionGrant Grant; Grant.ItemId=Equipped.Item.ItemId;
                    Grant.BehaviorId=Definition->DefinitionId; Grant.Function=Function;
                    if (Earned) { Grant.DevelopmentReceiptId=Earned->ReceiptId; Grant.DevelopmentSources=Earned->Sources; }
                    Out.Add(MoveTemp(Grant));
                }
            }
        }
    }
    return true;
}

bool FOGEquipmentGameplayService::CaptureUse(const FOGTurnBattleState& Before,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> Rows;
    if (!Store.IsWriteTransactionActive() || Tick<0) { Error=TEXT("Equipment use is captured by the owning action transaction and clock."); return false; }
    TArray<const UOGEquipmentBehaviorDefinition*> Authored;
    if (!Definitions(Authored,Error)) return false;
    for (const auto& Unit:Before.Units)
    {
        TArray<FOGEquipmentBindingRecord> Bindings;
        if (!Store.ListEquipmentBindings(Unit.UnitEntityId,Bindings,Error)) return false;
        for (const auto& Binding:Bindings)
        {
            bool Found=false; FOGItemInstanceRecord Item; FOGItemDurabilityState Durability;
            if (!Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error) || !Found ||
                !FOGItemDurabilityState::Read(Item.DurabilityStateJson,Durability,Error) ||
                !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error)) return false;
            if (!Durability.IsUsable()) continue;
            bool Available=false; FString CustodyReason;
            if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,CustodyReason,Error)) return false;
            if (!Available) continue;
            FOGEquipmentDevelopmentProjection Developed;
            if (!Development(Store,Item,Tick,Developed,Error,Host)) return false;
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("wearer_id"),Unit.UnitEntityId.ToString());
            Row->SetStringField(TEXT("item_id"),Item.ItemId.ToString()); Row->SetStringField(TEXT("object_id"),Item.DefinitionId.ToString());
            Row->SetStringField(TEXT("slot_id"),Binding.SlotId.ToString()); Row->SetStringField(TEXT("rank_id"),Item.CurrentRankId.ToString());
            Row->SetStringField(TEXT("quality_id"),Item.QualityId.ToString());
            TArray<TSharedPtr<FJsonValue>> UsableBehaviors; auto DevelopmentReceipts=MakeShared<FJsonObject>();
            for (const auto* Definition:Authored)
            {
                if (Definition->ObjectId!=Item.DefinitionId) continue;
                const auto* Earned=Developed.Behaviors.FindByPredicate([&](const auto& Grant){return Grant.Behavior.Id==Definition->DefinitionId;});
                if (Definition->bRequiresDevelopmentGrant && !Earned) continue;
                bool Usable=false;
                if (!EquipmentRequirements(Store,Host,Definition->ContinuingUseRequirementsJson,Unit.UnitEntityId,
                    Item,Binding.SlotId,Tick,Usable,Error)) return false;
                if (Usable)
                {
                    UsableBehaviors.Add(MakeShared<FJsonValueString>(Definition->DefinitionId.ToString()));
                    if (Earned) DevelopmentReceipts->SetStringField(Definition->DefinitionId.ToString(),Earned->ReceiptId.ToString());
                }
            }
            Row->SetArrayField(TEXT("usable_behaviors"),UsableBehaviors);
            Row->SetObjectField(TEXT("development_receipts"),DevelopmentReceipts);
            Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
    }
    Out->SetStringField(TEXT("battle_id"),Before.BattleId.ToString()); Out->SetArrayField(TEXT("items"),Rows); return true;
}

bool FOGEquipmentGameplayService::CommitUse(const TSharedPtr<FJsonObject>& Captured,
    const FOGWorldEvent& Receipt,FString& Error)
{
    const bool ProjectileContact=Receipt.EventType==TEXT("combat.world_projectile_contact");
    if (Receipt.EventType!=TEXT("combat.turn_action_resolved") && Receipt.EventType!=TEXT("combat.world_impact_resolved") && !ProjectileContact) return true;
    if (!Store.IsWriteTransactionActive() || (!Captured && !ProjectileContact) || Receipt.WorldTick<0)
    { Error=TEXT("Equipment practice requires the original combat transaction and physical use capture."); return false; }
    TSharedPtr<FJsonObject> Use=Captured,LaunchPayload; FOGWorldEvent Launch;
    if (ProjectileContact)
    {
        bool Applicable=false;
        if (!ReadProjectileContactUse(Receipt,true,Applicable,Launch,Use,Error)) return false;
        if (!Applicable) return true;
        if (!Parse(Launch.PayloadJson,LaunchPayload,Error)) return false;
    }
    bool Found=false; FOGWorldEvent Saved;
    if (!Store.TryReadWorldEvent(Receipt.EventId,Found,Saved,Error) || !Found || Saved.PayloadJson!=Receipt.PayloadJson)
    { if (Error.IsEmpty()) Error=TEXT("Equipment use has no committed action receipt."); return false; }
    TSharedPtr<FJsonObject> Action;
    if (!Parse(Receipt.PayloadJson,Action,Error)) return false;
    FString Battle,ExpectedBattle,Skill;
    if (!Action->TryGetStringField(TEXT("battle_id"),Battle) || !Use->TryGetStringField(TEXT("battle_id"),ExpectedBattle) || Battle!=ExpectedBattle ||
        !Action->TryGetStringField(TEXT("skill_id"),Skill))
    { Error=TEXT("Equipment practice does not match the actual battle and skill."); return false; }
    const auto Wearer=Field(Action,TEXT("source_unit_id"));
    if (!Wearer.IsValid() || !FOGContentId(Skill).IsValid()) return true;
    TArray<const UOGEquipmentBehaviorDefinition*> Authored;
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!Use->TryGetArrayField(TEXT("items"),Items)) return false;
    if (ProjectileContact)
    {
        // The retained launch profile is the authority. A current item, new
        // profile or new owner cannot supply a replacement delayed-use rule.
        auto* Library=UOGDefinitionLibrary::Get();
        for (const auto& Value:*Items)
        {
            const auto Row=Value->AsObject(); const TArray<TSharedPtr<FJsonValue>>* Behaviors=nullptr;
            if (!Row || !Row->TryGetArrayField(TEXT("usable_behaviors"),Behaviors)) return false;
            for (const auto& Behavior:*Behaviors)
            {
                const auto* Definition=Library?Cast<UOGEquipmentBehaviorDefinition>(Library->Resolve(TEXT("equipment_behavior"),FOGContentId(Behavior->AsString()))):nullptr;
                if (!Definition) { Error=TEXT("The original delayed equipment practice source is not resident."); return false; }
                Authored.AddUnique(Definition);
            }
        }
        Authored.Sort([](const auto& A,const auto& B){return A.DefinitionId.ToString()<B.DefinitionId.ToString();});
    }
    else if (!Definitions(Authored,Error)) return false;
    TSet<FString> CreditedProficiencies; TMap<FString,FOGEntityId> ProficiencyReceipts;
    for (const auto& Value:*Items)
    {
        const auto Row=Value->AsObject(); if (!Row || Field(Row,TEXT("wearer_id"))!=Wearer) continue;
        const auto ItemId=Field(Row,TEXT("item_id")); FString Object;
        if (!ItemId.IsValid() || !Row->TryGetStringField(TEXT("object_id"),Object)) return false;
        for (const auto* Definition:Authored)
        {
            if (Definition->ObjectId!=FOGContentId(Object)) continue;
            const TArray<TSharedPtr<FJsonValue>>* UsableBehaviors=nullptr;
            if (!Row->TryGetArrayField(TEXT("usable_behaviors"),UsableBehaviors)) return false;
            if (!UsableBehaviors->ContainsByPredicate([&](const auto& Value)
                {return Value && Value->Type==EJson::String && FOGContentId(Value->AsString())==Definition->DefinitionId;})) continue;
            if (Definition->bRequiresDevelopmentGrant)
            {
                const TSharedPtr<FJsonObject>* Sources=nullptr; FString ReceiptText; FGuid ReceiptGuid;
                if (!Row->TryGetObjectField(TEXT("development_receipts"),Sources) || !Sources || !Sources->IsValid() ||
                    !(*Sources)->TryGetStringField(Definition->DefinitionId.ToString(),ReceiptText) || !FGuid::Parse(ReceiptText,ReceiptGuid))
                { Error=TEXT("The actual equipment use has no retained individual development source."); return false; }
                TArray<FOGDefinitionReference> Dependencies;
                if (!FOGEquipmentDevelopmentService::ReadBehaviorAtReceipt(Store,ItemId,Definition->DefinitionId,
                    FOGEntityId(ReceiptGuid),ProjectileContact?Launch.WorldTick:Receipt.WorldTick,Dependencies,Error,Host)) return false;
            }
            for (const auto& Rule:Definition->PracticeRules)
            {
                if (!Rule.SourceEventTypes.Contains(Receipt.EventType) ||
                    (!Rule.bAnyCompletedSkill && !Rule.SourceSkillIds.Contains(FOGContentId(Skill)))) continue;
                const auto PracticeId=ProjectileContact?ProjectilePracticeId(Field(Action,TEXT("battle_id")),Field(Action,TEXT("projectile_id")),
                    ItemId,Definition->DefinitionId,Rule.RuleId):Id(TEXT("equipment_practice:")+Receipt.EventId.ToString()+TEXT(":")+ItemId.ToString()+TEXT(":")+
                    Definition->DefinitionId.ToString()+TEXT(":")+Rule.RuleId.ToString());
                const FString PracticeKey=Definition->DefinitionId.ToString()+TEXT(":")+Rule.RuleId.ToString()+TEXT(":")+Rule.ProficiencyId.ToString();
                FOGWorldEvent Existing;
                if (!Store.TryReadWorldEvent(PracticeId,Found,Existing,Error)) return false;
                if (Found)
                {
                    if (ProjectileContact)
                    {
                        TSharedPtr<FJsonObject> Previous;
                        if (!VerifyProjectilePracticeReceipt(Existing,Error) || !Parse(Existing.PayloadJson,Previous,Error) ||
                            Field(Previous,TEXT("source_event_id"))!=Receipt.EventId)
                        { if (Error.IsEmpty()) Error=TEXT("This original projectile step already earned equipment practice under a different contact receipt."); return false; }
                        FString Proficiency;
                        if (Previous->TryGetStringField(TEXT("proficiency_id"),Proficiency))
                        { CreditedProficiencies.Add(PracticeKey); ProficiencyReceipts.Add(PracticeKey,PracticeId); }
                    }
                    continue;
                }
                FOGStrategicRuleContext Context; Context.ActorId=Wearer; Context.SubjectId=Wearer;
                Context.TargetId=ItemId; Context.WorldTick=Receipt.WorldTick; Context.PackageHost=Host;
                Context.Facts=Action; Context.Bindings.Add(TEXT("item"),ItemId);
                if (ProjectileContact)
                {
                    Context.Facts=MakeShared<FJsonObject>(); Context.Facts->Values=Action->Values;
                    Context.Facts->SetObjectField(TEXT("projectile_launch"),LaunchPayload);
                    Context.Facts->SetObjectField(TEXT("launch_equipment"),Row);
                    Context.Facts->SetStringField(TEXT("projectile_launch_event_id"),Launch.EventId.ToString());
                    Context.Facts->SetStringField(TEXT("launch_world_tick_exact"),LexToString(Launch.WorldTick));
                }
                bool Eligible=false;
                if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.RequirementsJson,Context,Eligible,Error)) return false;
                if (!Eligible) continue;
                auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("source_event_id"),Receipt.EventId.ToString());
                Payload->SetStringField(TEXT("item_id"),ItemId.ToString()); Payload->SetStringField(TEXT("wearer_id"),Wearer.ToString());
                Payload->SetStringField(TEXT("definition_id"),Definition->DefinitionId.ToString());
                Payload->SetStringField(TEXT("rule_id"),Rule.RuleId.ToString()); Payload->SetObjectField(TEXT("physical_use"),Row);
                if (ProjectileContact)
                {
                    Payload->SetStringField(TEXT("schema"),TEXT("noworld.projectile_equipment_practice.v1"));
                    Payload->SetStringField(TEXT("battle_id"),Battle);
                    Payload->SetStringField(TEXT("projectile_id"),Field(Action,TEXT("projectile_id")).ToString());
                    Payload->SetStringField(TEXT("cast_id"),Field(Action,TEXT("cast_id")).ToString());
                    Payload->SetStringField(TEXT("projectile_launch_event_id"),Launch.EventId.ToString());
                    Payload->SetStringField(TEXT("launch_world_tick_exact"),LexToString(Launch.WorldTick));
                    Payload->SetField(TEXT("step_index"),Action->Values.FindChecked(TEXT("step_index")));
                    Payload->SetField(TEXT("launch_sequence_exact"),Action->Values.FindChecked(TEXT("launch_sequence_exact")));
                }
                TSharedPtr<FJsonObject> Provenance;
                if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*const_cast<UOGEquipmentBehaviorDefinition*>(Definition),Host,Provenance,Error)) return false;
                Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
                if (Rule.AffinityGain>0)
                {
                    FOGItemOwnerAffinityRecord Affinity;
                    if (!Store.TryReadItemOwnerAffinity(ItemId,Wearer,Found,Affinity,Error)) return false;
                    if (Found && Affinity.UpdatedWorldTick>Receipt.WorldTick) { Error=TEXT("Equipment use cannot overwrite later affinity."); return false; }
                    Affinity.ItemId=ItemId; Affinity.OwnerEntityId=Wearer;
                    Payload->SetStringField(TEXT("affinity_before_exact"),LexToString(Affinity.AffinityValue));
                    if (ProjectileContact) Payload->SetStringField(TEXT("affinity_milestone_before_id"),Affinity.MilestoneId.ToString());
                    if (!AddExact(Affinity.AffinityValue,Rule.AffinityGain,Affinity.AffinityValue,Error)) return false;
                    Affinity.MilestoneId=Grade(Rule.AffinityMilestones,Affinity.AffinityValue,Affinity.MilestoneId);
                    Affinity.UpdatedWorldTick=Receipt.WorldTick;
                    TSharedPtr<FJsonObject> State; if (!Parse(Affinity.StateJson,State,Error)) return false;
                    State->SetStringField(TEXT("equipment_practice_receipt_id"),PracticeId.ToString()); Affinity.StateJson=Encode(State);
                    if (!Store.UpsertItemOwnerAffinity(Affinity,Error)) return false;
                    Payload->SetStringField(TEXT("affinity_after_exact"),LexToString(Affinity.AffinityValue));
                    if (ProjectileContact) Payload->SetStringField(TEXT("affinity_milestone_after_id"),Affinity.MilestoneId.ToString());
                }
                if (Rule.ProficiencyGain>0 && !CreditedProficiencies.Contains(PracticeKey))
                {
                    FOGEquipmentProficiencyRecord Practice;
                    if (!Store.TryReadEquipmentProficiency(Wearer,Rule.ProficiencyId,Found,Practice,Error)) return false;
                    if (Found && Practice.UpdatedWorldTick>Receipt.WorldTick) { Error=TEXT("Equipment use cannot overwrite later proficiency."); return false; }
                    Practice.OwnerEntityId=Wearer; Practice.ProficiencyId=Rule.ProficiencyId;
                    Payload->SetStringField(TEXT("proficiency_before_exact"),LexToString(Practice.ProficiencyValue));
                    if (ProjectileContact) Payload->SetStringField(TEXT("proficiency_grade_before_id"),Practice.GradeId.ToString());
                    if (!AddExact(Practice.ProficiencyValue,Rule.ProficiencyGain,Practice.ProficiencyValue,Error)) return false;
                    Practice.GradeId=Grade(Rule.ProficiencyGrades,Practice.ProficiencyValue,Practice.GradeId);
                    Practice.UpdatedWorldTick=Receipt.WorldTick;
                    TSharedPtr<FJsonObject> State; if (!Parse(Practice.StateJson,State,Error)) return false;
                    FString PreviousPractice;
                    if (State->TryGetStringField(TEXT("practice_source_event_id"),PreviousPractice))
                        State->SetStringField(TEXT("prior_practice_source_event_id"),PreviousPractice);
                    State->RemoveField(TEXT("practice_source_event_id"));
                    State->SetStringField(TEXT("equipment_practice_receipt_id"),PracticeId.ToString()); Practice.StateJson=Encode(State);
                    if (!Store.UpsertEquipmentProficiency(Practice,Error)) return false;
                    Payload->SetStringField(TEXT("proficiency_id"),Practice.ProficiencyId.ToString());
                    Payload->SetStringField(TEXT("proficiency_after_exact"),LexToString(Practice.ProficiencyValue));
                    Payload->SetStringField(TEXT("proficiency_grade_id"),Practice.GradeId.ToString());
                    CreditedProficiencies.Add(PracticeKey);
                    if (ProjectileContact) ProficiencyReceipts.Add(PracticeKey,PracticeId);
                }
                else if (ProjectileContact && Rule.ProficiencyGain>0)
                    Payload->SetStringField(TEXT("proficiency_credit_receipt_id"),ProficiencyReceipts.FindChecked(PracticeKey).ToString());
                FOGWorldEvent Result; Result.EventId=PracticeId; Result.EventType=TEXT("equipment.practice_applied");
                Result.PrimaryEntity=Wearer; Result.WorldTick=Receipt.WorldTick; Result.RelatedEntities={ItemId,Receipt.EventId};
                if (ProjectileContact)
                {
                    Result.RelatedEntities.AddUnique(Launch.EventId); Result.RelatedEntities.AddUnique(Field(Action,TEXT("projectile_id")));
                    Result.RelatedEntities.AddUnique(Field(Action,TEXT("cast_id"))); Result.RelatedEntities.AddUnique(Field(Action,TEXT("battle_id")));
                }
                Result.PayloadJson=Encode(Payload); if (!Store.AppendWorldEvent(Result,Error)) return false;
            }
        }
    }
    return true;
}
