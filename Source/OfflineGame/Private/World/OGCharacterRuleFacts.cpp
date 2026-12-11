#include "World/OGCharacterRuleFacts.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGClassRecognitionService.h"
#include "Progression/OGFactorService.h"
#include "World/OGInventoryEquipmentService.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGItemDurabilityState.h"
#include "Combat/OGCombatVitalityService.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
TSharedPtr<FJsonValue> Exact(int64 Value) { return MakeShared<FJsonValueString>(LexToString(Value)); }
TSharedPtr<FJsonValue> Text(const FString& Value) { return MakeShared<FJsonValueString>(Value); }
bool Object(const FString& Json,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Out) && Out) return true;
    Error=TEXT("A canonical character predicate has malformed retained state."); return false;
}
TSharedPtr<FJsonValue> PathValue(TSharedPtr<FJsonObject> Root,const FString& Path)
{
    if (Path.IsEmpty()) return MakeShared<FJsonValueObject>(Root);
    TArray<FString> Parts; Path.ParseIntoArray(Parts,TEXT("."),false); TSharedPtr<FJsonValue> Value;
    for (int32 Index=0;Index<Parts.Num();++Index)
    {
        const auto* Found=Root?Root->Values.Find(Parts[Index]):nullptr;
        if (!Found || !Found->IsValid()) return nullptr;
        Value=*Found;
        if (Index+1<Parts.Num()) { if (Value->Type!=EJson::Object) return nullptr; Root=Value->AsObject(); }
    }
    return Value;
}
bool StateValue(const FString& Json,const FString& Path,TSharedPtr<FJsonValue>& Out,FString& Error)
{ TSharedPtr<FJsonObject> State; if (!Object(Json,State,Error)) return false; Out=PathValue(State,Path); return true; }
bool Current(int64 Observed,int64 Tick,FString& Error)
{
    if (Observed>=0 && Observed<=Tick) return true;
    Error=TEXT("A current character operand cannot establish an earlier causal state."); return false;
}
}

bool FOGCharacterRuleFacts::Read(IOGWorldStore& Store,const FString& Source,const FOGEntityId& Entity,
    const FString& Id,const FString& Field,const FString& Path,const FOGEntityId& Instance,
    int64 Tick,TSharedPtr<FJsonValue>& Out,FString& Error)
{
    Out.Reset();
    if (!Entity.IsValid() || Tick<0) { Error=TEXT("Character predicates require actual identity and canonical time."); return false; }
    const FOGContentId Content(Id);
    if (Source!=TEXT("vitality") && !Content.IsValid())
    { Error=TEXT("A typed character predicate requires its exact authored content identity."); return false; }
    if (Source==TEXT("skill"))
    {
        TArray<FOGEntitySkillRecord> Skills; if (!Store.ListEntitySkills(Entity,Skills,Error)) return false;
        const auto* Skill=Skills.FindByPredicate([&](const auto& Row){return Row.SkillId==Content;});
        if (!Skill || Skill->LearnedWorldTick>Tick) return true;
        bool Observed=false;
        if (!FOGCharacterProgressionService::ReadSkillStateAt(Store,*Skill,Skill->CurrentState,Tick,Observed,Error)) return false;
        if (!Observed) return true;
        if (Field==TEXT("state")) Out=Text(Skill->CurrentState.ToString());
        else if (Field==TEXT("available")) Out=Exact(Skill->CurrentState!=TEXT("lost") && Skill->CurrentState!=TEXT("sealed") && Skill->CurrentState!=TEXT("transformed")?1:0);
        else if (Field==TEXT("learned_tick")) Out=Exact(Skill->LearnedWorldTick);
        else if (Field==TEXT("development")) return StateValue(Skill->DevelopmentStateJson,Path,Out,Error);
        else { Error=TEXT("Unknown skill predicate field."); return false; }
    }
    else if (Source==TEXT("class"))
    {
        TArray<FOGEntityClassRecord> Classes; if (!Store.ListEntityClasses(Entity,Classes,Error)) return false;
        const auto* Class=Classes.FindByPredicate([&](const auto& Row){return Row.ClassId==Content;});
        if (!Class || Class->RecognizedWorldTick>Tick) return true;
        if (!Current(Class->UpdatedWorldTick,Tick,Error)) return false;
        if (Field==TEXT("tier")) Out=Text(Class->AttainedTier.ToString());
        else if (Field==TEXT("expression")) Out=Text(Class->CurrentExpressionState.ToString());
        else if (Field==TEXT("grand_mandate"))
        { bool Active=false; if (!FOGClassRecognitionService::ReadActiveMandateAt(Store,Content,Entity,Tick,Active,Error)) return false; Out=Exact(Active?1:0); }
        else if (Field==TEXT("state")) return StateValue(Class->StateJson,Path,Out,Error);
        else { Error=TEXT("Unknown Class predicate field."); return false; }
    }
    else if (Source==TEXT("factor"))
    {
        TArray<FOGFactorInstanceRecord> Factors; if (!Store.ListFactorInstancesByOwner(Entity,Factors,Error)) return false;
        Factors.Sort([](const auto& A,const auto& B){return A.FactorInstanceId.ToString()<B.FactorInstanceId.ToString();});
        TArray<TSharedPtr<FJsonValue>> Values; int64 Count=0;
        for (const auto& Factor:Factors)
        {
            if (Factor.FactorId!=Content || Factor.AcquiredWorldTick>Tick || (Instance.IsValid() && Factor.FactorInstanceId!=Instance)) continue;
            TSharedPtr<FJsonObject> State; if (!Object(Factor.StateJson,State,Error)) return false;
            FString ObservedText; int64 Observed=Factor.AcquiredWorldTick;
            if (State->HasField(TEXT("development_observed_world_tick_exact")) &&
                (!State->TryGetStringField(TEXT("development_observed_world_tick_exact"),ObservedText) ||
                 !LexTryParseString(Observed,*ObservedText) || LexToString(Observed)!=ObservedText))
            { Error=TEXT("Factor development has no exact observation clock."); return false; }
            if (!Current(Observed,Tick,Error)) return false;
            TSharedPtr<FJsonValue> Value;
            if (Field==TEXT("count")) { ++Count; continue; }
            if (Field==TEXT("instance_id")) Value=Text(Factor.FactorInstanceId.ToString());
            else if (Field==TEXT("purity")) Value=Exact(Factor.PurityBps);
            else if (Field==TEXT("maturity")) Value=Exact(Factor.MaturityBps);
            else if (Field==TEXT("completeness")) Value=Exact(Factor.CompletenessBps);
            else if (Field==TEXT("expression"))
            {
                TArray<FOGWorldEvent> Events;
                if (!Store.ListWorldEvents(Factor.FactorInstanceId,TEXT("factor.expression_changed"),false,1,Events,Error)) return false;
                if (!Events.IsEmpty() && !Current(Events[0].WorldTick,Tick,Error)) return false;
                Value=Exact(Factor.ExpressionWeightBps);
            }
            else if (Field==TEXT("causal_lineage"))
            {
                TArray<FOGFactorCausalContribution> Contributions;
                if (!FOGFactorService(Store).ReadCausalLineage(Factor.FactorInstanceId,Tick,Contributions,Error)) return false;
                TArray<TSharedPtr<FJsonValue>> Rows;
                for (const auto& Contribution:Contributions)
                {
                    auto Row=MakeShared<FJsonObject>();
                    Row->SetStringField(TEXT("factor_instance_id"),Contribution.ParentFactorInstanceId.ToString());
                    Row->SetStringField(TEXT("owner_id"),Contribution.ParentOwnerEntityId.ToString());
                    Row->SetStringField(TEXT("factor_id"),Contribution.ParentFactorId.ToString());
                    Row->SetStringField(TEXT("relation"),Contribution.RelationKind.ToString());
                    Row->SetBoolField(TEXT("ancestral"),Contribution.bAncestral);
                    Row->SetBoolField(TEXT("has_committed_observation"),Contribution.bHasCommittedObservation);
                    Row->SetStringField(TEXT("integration_world_tick_exact"),LexToString(Contribution.IntegrationWorldTick));
                    if (Contribution.bHasCommittedObservation)
                    {
                        Row->SetStringField(TEXT("source_event_id"),Contribution.SourceEventId.ToString());
                        Row->SetStringField(TEXT("qualification_receipt_id"),Contribution.QualificationReceiptId.ToString());
                        Row->SetStringField(TEXT("receipt_id"),Contribution.ReceiptId.ToString());
                        TSharedPtr<FJsonObject> Snapshot;
                        if (!Object(Contribution.SourceSnapshotJson,Snapshot,Error)) return false;
                        Row->SetObjectField(TEXT("source_snapshot"),Snapshot);
                    }
                    if (auto Selected=PathValue(Row,Path)) Rows.Add(Selected);
                }
                Value=MakeShared<FJsonValueArray>(Rows);
            }
            else if (Field==TEXT("state")) Value=PathValue(State,Path);
            else { Error=TEXT("Unknown Factor predicate field."); return false; }
            if (Value) Values.Add(Value);
        }
        if (Field==TEXT("count")) Out=Exact(Count);
        else if (Instance.IsValid()) { if (!Values.IsEmpty()) Out=Values[0]; }
        else Out=MakeShared<FJsonValueArray>(Values); // No invented aggregate of independent substance.
    }
    else if (Source==TEXT("form"))
    {
        TArray<FOGManifestationFormRecord> Forms; if (!Store.ListManifestationForms(Entity,Forms,Error)) return false;
        const auto* Form=Forms.FindByPredicate([&](const auto& Row){return Row.FormId==Content;});
        if (!Form || Form->UnlockedWorldTick>Tick) return true;
        if (!FOGCharacterProgressionService::ValidateCurrentFormAt(*Form,Tick,Error)) return false;
        if (Field==TEXT("state")) Out=Text(Form->State.ToString());
        else if (Field==TEXT("unlocked_tick")) Out=Exact(Form->UnlockedWorldTick);
        else if (Field==TEXT("development")) return StateValue(Form->StateJson,Path,Out,Error);
        else { Error=TEXT("Unknown form predicate field."); return false; }
    }
    else if (Source==TEXT("proficiency"))
    {
        bool Found=false; FOGEquipmentProficiencyRecord Practice;
        if (!FOGInventoryEquipmentService(Store).ReadVerifiedProficiency(Entity,Content,Found,Practice,Error)) return false;
        if (!Found) return true;
        if (!Current(Practice.UpdatedWorldTick,Tick,Error)) return false;
        if (Field==TEXT("value")) Out=Exact(Practice.ProficiencyValue);
        else if (Field==TEXT("grade")) Out=Text(Practice.GradeId.ToString());
        else if (Field==TEXT("state")) return StateValue(Practice.StateJson,Path,Out,Error);
        else { Error=TEXT("Unknown equipment proficiency predicate field."); return false; }
    }
    else if (Source==TEXT("equipment"))
    {
        bool Found=false; FOGEquipmentBindingRecord Binding; FOGItemInstanceRecord Item;
        if (!Store.TryReadEquipmentBinding(Entity,Content,Found,Binding,Error)) return false;
        if (!Found) return true;
        if (!FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error) ||
            !Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error) || !Found) return false;
        bool Available=false; FString Reason;
        if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)) return false;
        if (!Available) return true;
        if (Field==TEXT("item_id")) Out=Text(Item.ItemId.ToString());
        else if (Field==TEXT("definition")) Out=Text(Item.DefinitionId.ToString());
        else if (Field==TEXT("rank")) Out=Text(Item.CurrentRankId.ToString());
        else if (Field==TEXT("quality")) Out=Text(Item.QualityId.ToString());
        else if (Field==TEXT("usable"))
        {
            FOGItemDurabilityState Durability;
            if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Durability,Error) ||
                !FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return false;
            Out=Exact(Available && Durability.IsUsable()?1:0);
        }
        else if (Field==TEXT("affinity") || Field==TEXT("affinity_milestone"))
        {
            FOGItemOwnerAffinityRecord Affinity;
            if (!Store.TryReadItemOwnerAffinity(Item.ItemId,Entity,Found,Affinity,Error)) return false;
            if (!Found) return true;
            if (!Current(Affinity.UpdatedWorldTick,Tick,Error)) return false;
            Out=Field==TEXT("affinity")?Exact(Affinity.AffinityValue):Text(Affinity.MilestoneId.ToString());
        }
        else if (Field==TEXT("evolution")) return StateValue(Item.EvolutionStateJson,Path,Out,Error);
        else { Error=TEXT("Unknown physical equipment predicate field."); return false; }
    }
    else if (Source==TEXT("vitality"))
    {
        bool Found=false; FOGStoredCombatVitality Vitality;
        if (!FOGCombatVitalityService(Store).Read(Entity,Found,Vitality,Error)) return false;
        if (!Found) return true;
        if (!Current(Vitality.WorldTick,Tick,Error)) return false;
        if (Field==TEXT("hp")) Out=Text(Vitality.CurrentHp.ToExactString());
        else if (Field==TEXT("committed_maximum")) Out=Text(Vitality.MaximumHpAtCommit.ToExactString());
        else if (Field==TEXT("life")) Out=Text(Vitality.LifeId.ToString());
        else if (Field==TEXT("receipt")) Out=Text(Vitality.ReceiptId.ToString());
        else { Error=TEXT("Unknown exact vitality predicate field."); return false; }
    }
    else { Error=TEXT("Unsupported typed character predicate source."); return false; }
    return true;
}
