#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FOGEntityId FieldIdentity(const FString& Key)
{ FGuid Id; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Id); return FOGEntityId(Id); }
void SortIds(TArray<FOGEntityId>& Ids)
{ Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();}); }
}

void FOGTurnBattle::GetNativeFields(TArray<FOGNativeFieldInstance>& Out) const
{
    Out.Reset(); for (const auto& Pair:NativeFields) Out.Add(Pair.Value);
    Out.Sort([](const auto& A,const auto& B){return A.InstanceId.ToString()<B.InstanceId.ToString();});
}
void FOGTurnBattle::GetNativeFieldDefinitions(TArray<FOGNativeCombatFieldSpecification>& Out) const
{
    Out.Reset(); for (const auto& Pair:NativeFieldDefinitions) Out.Add(Pair.Value);
    Out.Sort([](const auto& A,const auto& B){return A.FieldId.ToString()<B.FieldId.ToString();});
}
bool FOGTurnBattle::RegisterNativeField(const FOGNativeCombatFieldSpecification& Definition,FString& Error)
{
    if (State.Status!=EOGTurnBattleStatus::Running || !Definition.Validate(Error)) return false;
    if (!NativeFieldWitnesses)
    { Error=TEXT("A field needs its actual native actor and geometry authority before admission."); return false; }
    TArray<FOGContentId> Referenced; Definition.CollectConditionEffectReferences(Referenced);
    for (const auto* Refs:{&Definition.StatEffects,&Definition.RuleEffects})
        for (const auto& Ref:*Refs) Referenced.AddUnique(Ref.Id);
    for (const auto& Id:Referenced) if (!NativeEffectDefinitions.Contains(Id))
    { Error=TEXT("Field mechanics require the exact already-admitted native effect: ")+Id.ToString(); return false; }
    for (const auto& Ref:Definition.StatEffects)
        if (NativeEffectDefinitions.FindChecked(Ref.Id).Mechanic!=EOGNativeEffectMechanic::StatModifier)
        { Error=TEXT("An admitted field stat source must use the shared stat modifier executor."); return false; }
    for (const auto& Ref:Definition.RuleEffects)
    {
        const auto& Effect=NativeEffectDefinitions.FindChecked(Ref.Id);
        if (Effect.Mechanic!=EOGNativeEffectMechanic::RuleModifier || !Effect.FreezeOtherTurnEffectIds.IsEmpty())
        { Error=TEXT("An admitted field rule must use shared Authority clauses without an independent status clock."); return false; }
    }
    if (const auto* Previous=NativeFieldDefinitions.Find(Definition.FieldId))
    {
        if (*Previous==Definition) return true;
        Error=TEXT("An admitted field cannot change its authored mechanics, geometry or source during the encounter."); return false;
    }
    if (!TryAdvanceNativeAbilityRevision()) { Error=TEXT("Field admission revision exhausted."); return false; }
    NativeFieldDefinitions.Add(Definition.FieldId,Definition); return true;
}
bool FOGTurnBattle::RecordNativeField(EOGCombatLogEventType Type,const FOGNativeFieldInstance& Field,
    const FOGEntityId& Participant,const TCHAR* Reason,FString& Error)
{
    if (!Participant.IsValid() || !Log.CanAppend() || !TryAdvanceNativeAbilityRevision())
    { Error=TEXT("A real field transition requires its participant and an available journal sequence."); return false; }
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("field_id"),Field.DefinitionId.ToString());
    Data->SetStringField(TEXT("field_instance_id"),Field.InstanceId.ToString());
    Data->SetStringField(TEXT("field_owner_id"),Field.OwnerUnitId.ToString());
    Data->SetStringField(TEXT("field_anchor_id"),Field.AnchorUnitId.ToString());
    Data->SetStringField(TEXT("source_action_id"),Field.SourceActionId.ToString());
    Data->SetStringField(TEXT("source_target_id"),Field.SourceTargetId.ToString());
    Data->SetStringField(TEXT("source_version_id"),Field.SourceVersionId.ToString());
    Data->SetStringField(TEXT("source_ability_key"),Field.SourceAbilityKey);
    Data->SetNumberField(TEXT("source_operation_index"),Field.SourceOperationIndex);
    Data->SetStringField(TEXT("remaining_owner_actions_exact"),LexToString(Field.RemainingOwnerActions));
    Data->SetStringField(TEXT("expires_world_ms_exact"),LexToString(Field.ExpiresAtWorldMilliseconds));
    Data->SetStringField(TEXT("remaining_owner_actions_to_pulse_exact"),LexToString(Field.RemainingOwnerActionsToPulse));
    Data->SetStringField(TEXT("next_world_pulse_ms_exact"),LexToString(Field.NextWorldPulseMilliseconds));
    Data->SetStringField(TEXT("observed_world_ms_exact"),LexToString(State.WorldElapsedMilliseconds));
    Data->SetStringField(TEXT("reason"),Reason);
    FOGCombatLogEvent Event; Event.Type=Type; Event.SourceUnitId=Field.OwnerUnitId;
    Event.TargetUnitId=Participant; Event.SkillId=Field.SourceSkillId;
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson))) return false;
    const int64 Sequence=Log.GetNextSequence(); Log.Append(MoveTemp(Event));
    const FName Trigger=Type==EOGCombatLogEventType::FieldStarted?TEXT("OnFieldStarted"):
        Type==EOGCombatLogEventType::FieldEntered?TEXT("OnFieldEntered"):
        Type==EOGCombatLogEventType::FieldExited?TEXT("OnFieldExited"):
        Type==EOGCombatLogEventType::FieldPulsed?TEXT("OnFieldPulsed"):TEXT("OnFieldEnded");
    if (State.Status==EOGTurnBattleStatus::Running)
        QueueTriggerEvent(Trigger,Field.OwnerUnitId,Participant,Field.SourceSkillId,Sequence);
    return true;
}
bool FOGTurnBattle::RemoveNativeField(const FOGEntityId& Id,const TCHAR* Reason,FString& Error)
{
    const auto* Existing=NativeFields.Find(Id); if (!Existing) return true;
    const auto Previous=*Existing; NativeFields.Remove(Id);
    for (const auto& Member:Previous.EffectiveMembers)
        if (!RecordNativeField(EOGCombatLogEventType::FieldExited,Previous,Member,Reason,Error)) return false;
    return RecordNativeField(EOGCombatLogEventType::FieldEnded,Previous,Previous.AnchorUnitId,Reason,Error);
}
bool FOGTurnBattle::RefreshNativeFields(FString& Error,bool bRecovery)
{
    if (bRefreshingNativeFields)
    { Error=TEXT("A field membership condition cannot recursively rebuild its own mechanical authority."); return false; }
    TGuardValue<bool> Resolving(bRefreshingNativeFields,true);
    FieldStatProjections.Reset(); FieldRuleProjections.Reset();
    if (NativeFields.IsEmpty())
    { if (!bRecovery) FlushTriggerRuntimeQueueToBattleQueue(); return true; }
    if (!NativeFieldWitnesses)
    { Error=TEXT("Active fields have no rebound native body/geometry witness."); return false; }
    TArray<FOGEntityId> Ids; NativeFields.GetKeys(Ids); SortIds(Ids);
    TMap<FOGEntityId,TArray<FOGEntityId>> PreviousMembers;
    TMap<FString,TArray<FOGEntityId>> Groups;
    for (const auto& Id:Ids)
    {
        auto* Field=NativeFields.Find(Id); const auto* Definition=Field?NativeFieldDefinitions.Find(Field->DefinitionId):nullptr;
        const auto* Owner=Field?FindUnit(Field->OwnerUnitId):nullptr; const auto* Anchor=Field?FindUnit(Field->AnchorUnitId):nullptr;
        if (!Definition || !Owner || !Anchor)
        { Error=TEXT("A field lost its exact source, anchor or admitted specification."); return false; }
        const bool Unavailable=State.Status!=EOGTurnBattleStatus::Running ||
            (Definition->bRequiresLivingOwner && (!Owner->IsAlive() || Owner->Presence==EOGCombatPresence::Removed)) ||
            (Definition->bFollowAnchor && (!Anchor->IsAlive() || Anchor->Presence==EOGCombatPresence::Removed));
        if (Unavailable)
        {
            if (bRecovery) { Error=TEXT("Recovered field contradicts its retained owner/anchor lifecycle."); return false; }
            if (!RemoveNativeField(Id,TEXT("source_or_encounter_ended"),Error)) return false;
            continue;
        }
        const auto Retained=*Field;
        PreviousMembers.Add(Id,Field->EffectiveMembers);
        if (!NativeFieldWitnesses(State,*Definition,*Field,Error) || !Field->bHasAnchorTransform || Field->AnchorTransform.ContainsNaN())
        { if (Error.IsEmpty()) Error=TEXT("A field has no actual authored actor, anchor and native membership geometry."); return false; }
        SortIds(Field->Members); TSet<FOGEntityId> Unique;
        for (const auto& Member:Field->Members)
        {
            const auto* Unit=FindUnit(Member);
            if (!Unit || Unique.Contains(Member)) { Error=TEXT("A native field witness contains a foreign or repeated participant."); return false; }
            Unique.Add(Member);
        }
        if (!Field->ValidateGeometryWitnesses(*Definition,Error)) return false;
        if (bRecovery && (Retained.Members!=Field->Members || !Retained.AnchorTransform.Equals(Field->AnchorTransform) ||
            (!Retained.GeometryWitnesses.IsEmpty() && !Retained.MatchesGeometryWitnesses(*Field))))
        { Error=TEXT("Recovered field geometry differs from its retained native volumes, collision response, membership or anchor."); return false; }
        Field->EffectiveMembers.Reset();
        for (const auto& Member:Field->Members)
        {
            const auto* Unit=FindUnit(Member);
            if (!Unit->IsAlive() || Unit->Presence==EOGCombatPresence::Removed ||
                (Unit->Presence==EOGCombatPresence::Reserve && !Definition->bIncludeReserves) ||
                (Definition->Recipients==EOGNativeFieldRecipients::Owner && Member!=Field->OwnerUnitId) ||
                (Definition->Recipients==EOGNativeFieldRecipients::Allies && Unit->TeamIndex!=Owner->TeamIndex) ||
                (Definition->Recipients==EOGNativeFieldRecipients::Enemies && Unit->TeamIndex==Owner->TeamIndex)) continue;
            bool Eligible=false;
            if (!EvaluateNativeMechanicalCondition(Definition->RecipientCondition,*Owner,*Unit,Eligible,Error)) return false;
            if (Eligible) Groups.FindOrAdd(Member.ToString()+TEXT("|")+Definition->ConflictGroup.ToString()).Add(Id);
        }
    }
    TArray<FString> GroupKeys; Groups.GetKeys(GroupKeys); GroupKeys.Sort();
    for (const auto& Key:GroupKeys)
    {
        const auto& Candidates=Groups.FindChecked(Key); FString MemberText,Ignored;
        if (!Key.Split(TEXT("|"),&MemberText,&Ignored)) return false;
        FGuid Guid; if (!FGuid::Parse(MemberText,Guid)) return false; const FOGEntityId Member(Guid);
        bool Additive=true;
        for (const auto& Id:Candidates)
            Additive&=NativeFieldDefinitions.FindChecked(NativeFields.FindChecked(Id).DefinitionId).OverlapPolicy==TEXT("additive");
        TArray<FOGEntityId> Selected;
        if (Additive) Selected=Candidates;
        else
        {
            FOGEntityId Winner; bool Tied=false;
            for (const auto& Id:Candidates)
            {
                const auto& Definition=NativeFieldDefinitions.FindChecked(NativeFields.FindChecked(Id).DefinitionId);
                if (Definition.OverlapPolicy==TEXT("additive") && Candidates.Num()>1)
                { Error=TEXT("Physically overlapping fields disagree on their authored composition policy."); return false; }
                const int32 Priority=Winner.IsValid()?FOGRulePriority::Compare(Definition.Priority,
                    NativeFieldDefinitions.FindChecked(NativeFields.FindChecked(Winner).DefinitionId).Priority):1;
                if (Priority>0) { Winner=Id; Tied=false; }
                else if (Priority==0) Tied=true;
            }
            if (Tied)
            { Error=TEXT("Equal-priority field overlap requires an explicit authored interaction; no categorical winner is invented."); return false; }
            if (Winner.IsValid()) Selected.Add(Winner);
        }
        for (const auto& Id:Selected)
        {
            auto& Field=NativeFields.FindChecked(Id); Field.EffectiveMembers.Add(Member);
            const auto& Definition=NativeFieldDefinitions.FindChecked(Field.DefinitionId);
            for (const auto& Ref:Definition.StatEffects)
                FieldStatProjections.FindOrAdd(Member).Append(NativeEffectDefinitions.FindChecked(Ref.Id).Modifiers);
            for (const auto& Ref:Definition.RuleEffects)
            {
                FOGNativeContextualRule Rule; Rule.SourceUnitId=Field.OwnerUnitId; Rule.SourceFieldInstanceId=Id;
                Rule.SourcePowerId=Field.DefinitionId; Rule.Definition=NativeEffectDefinitions.FindChecked(Ref.Id);
                Rule.InstanceId=FieldIdentity(TEXT("field-rule|")+Id.ToString()+TEXT("|")+Member.ToString()+TEXT("|")+Ref.Id.ToString());
                FieldRuleProjections.FindOrAdd(Member).Add(MoveTemp(Rule));
            }
        }
    }
    for (const auto& Id:Ids)
    {
        auto* Field=NativeFields.Find(Id); if (!Field) continue;
        SortIds(Field->EffectiveMembers); auto Previous=PreviousMembers.FindRef(Id); SortIds(Previous);
        if (bRecovery)
        {
            if (Previous!=Field->EffectiveMembers)
            { Error=TEXT("Recovered field rules differ from their exact admitted recipient/overlap result."); return false; }
            continue;
        }
        for (const auto& Member:Previous) if (!Field->EffectiveMembers.Contains(Member))
            if (!RecordNativeField(EOGCombatLogEventType::FieldExited,*Field,Member,TEXT("actual_membership_or_authority_changed"),Error)) return false;
        for (const auto& Member:Field->EffectiveMembers) if (!Previous.Contains(Member))
            if (!RecordNativeField(EOGCombatLogEventType::FieldEntered,*Field,Member,TEXT("actual_membership_or_authority_changed"),Error)) return false;
    }
    if (!bRecovery) FlushTriggerRuntimeQueueToBattleQueue();
    return true;
}
bool FOGTurnBattle::ExecuteNativeFieldOperation(const FOGResolvedCombatAction& Action,
    const FOGNativeAbilityEffectOperation& Operation,int32 Index,const FOGEntityId& TargetId,FString& Error)
{
    const auto* Definition=NativeFieldDefinitions.Find(Operation.Id); const auto* Owner=FindUnit(Action.SourceUnitId);
    const auto* Target=FindUnit(TargetId);
    if (!Definition || !Owner || !Target || !Action.ActionId.IsValid())
    { Error=TEXT("A field operation requires its actual action, source, target and admitted field."); return false; }
    if (Operation.Operation==EOGNativeEffectOperation::EndField)
    {
        TArray<FOGEntityId> Remove;
        if (FOGRulePriority::Compare(Operation.RemovalPriority,Definition->Priority)<0) return true;
        for (const auto& Pair:NativeFields)
            if (Pair.Value.DefinitionId==Operation.Id &&
                (Pair.Value.OwnerUnitId==TargetId || Pair.Value.AnchorUnitId==TargetId) &&
                (!Operation.bOnlyOwnSource || Pair.Value.OwnerUnitId==Action.SourceUnitId)) Remove.Add(Pair.Key);
        SortIds(Remove);
        for (int32 N=0;N<FMath::Min(Remove.Num(),Operation.MaximumRemovals);++N)
            if (!RemoveNativeField(Remove[N],TEXT("authored_field_removal"),Error)) return false;
        return RefreshNativeFields(Error);
    }
    if (Operation.Operation!=EOGNativeEffectOperation::BeginField) return false;
    if ((Definition->bRequiresLivingOwner && !Owner->IsAlive()) ||
        (Definition->bAnchorToTarget && !Target->IsAlive())) return true;
    FOGNativeFieldInstance Field; Field.DefinitionId=Operation.Id; Field.OwnerUnitId=Action.SourceUnitId;
    Field.AnchorUnitId=Definition->bAnchorToTarget?TargetId:Action.SourceUnitId;
    Field.SourceSkillId=Action.SkillId; Field.SourceActionId=Action.ActionId; Field.SourceOperationIndex=Index;
    Field.SourceTargetId=TargetId;
    const auto* AcceptedAbility=FindNativeAbility(*Owner,Action.SkillId);
    if (!AcceptedAbility || !AcceptedAbility->Effects.IsValidIndex(Index) ||
        AcceptedAbility->Effects[Index].Operation!=EOGNativeEffectOperation::BeginField ||
        AcceptedAbility->Effects[Index].Id!=Operation.Id)
    { Error=TEXT("A field activation must retain its exact admitted ability operation."); return false; }
    const bool ProjectileSource=NativeProjectileProof.IsSet() && NativeProjectileProof.GetValue().CastId==Action.ActionId &&
        HasNativeProjectileProof(*Owner,Action.SkillId);
    Field.SourceVersionId=ProjectileSource?NativeProjectileProof.GetValue().AcceptedVersion:Owner->SkillSet.CurrentForm;
    Field.SourceAbilityKey=NativeAbilityStorageKey(*AcceptedAbility);
    Field.InstanceId=FieldIdentity(TEXT("combat-field|")+State.BattleId.ToString()+TEXT("|")+Action.ActionId.ToString()+
        TEXT("|")+LexToString(Index)+TEXT("|")+TargetId.ToString());
    if (NativeFields.Contains(Field.InstanceId))
    { Error=TEXT("One accepted field operation cannot create its same instance twice."); return false; }
    Field.AppliedAtOwnerAction=NativeOwnerActions.FindRef(Action.SourceUnitId);
    if (Action.InterruptPriority==0 && !(ProjectileSource && WorldDeliveryRoots.Contains(Action.ActionId)))
    {
        if (Field.AppliedAtOwnerAction==MAX_int64) { Error=TEXT("Field owner-action clock exhausted."); return false; }
        ++Field.AppliedAtOwnerAction;
    }
    Field.RemainingOwnerActions=Definition->TurnOwnerActions;
    Field.RemainingOwnerActionsToPulse=Definition->TurnPulseIntervalOwnerActions;
    if (Definition->WorldDurationMilliseconds>0)
    {
        if (Definition->WorldDurationMilliseconds>MAX_int64-State.WorldElapsedMilliseconds)
        { Error=TEXT("Field World duration exceeds the existing exact combat clock."); return false; }
        Field.ExpiresAtWorldMilliseconds=State.WorldElapsedMilliseconds+Definition->WorldDurationMilliseconds;
    }
    if (Definition->WorldPulseIntervalMilliseconds>0)
    {
        int64 Due=0;
        if (OGCheckedCombatClock::TryAdd(State.WorldElapsedMilliseconds,Definition->WorldPulseIntervalMilliseconds,Due) &&
            (Field.ExpiresAtWorldMilliseconds<0 || Due<=Field.ExpiresAtWorldMilliseconds))
            Field.NextWorldPulseMilliseconds=Due;
    }
    if (!NativeFieldWitnesses || !NativeFieldWitnesses(State,*Definition,Field,Error) || !Field.bHasAnchorTransform)
    { if (Error.IsEmpty()) Error=TEXT("Field activation cannot substitute an invisible aura for its actual authored native representation."); return false; }
    NativeFields.Add(Field.InstanceId,Field);
    if (!RecordNativeField(EOGCombatLogEventType::FieldStarted,Field,Field.AnchorUnitId,TEXT("accepted_authored_activation"),Error)) return false;
    return RefreshNativeFields(Error);
}
bool FOGTurnBattle::PulseNativeField(const FOGEntityId& InstanceId,const TCHAR* Reason,FString& Error)
{
    // Membership is witnessed at this real clock boundary. One pulse queues
    // its exact recipient snapshot through the same lifecycle trigger runtime
    // as entry/exit; it never supplies a substitute damage or healing packet.
    if (!RefreshNativeFields(Error)) return false;
    const auto* Field=NativeFields.Find(InstanceId);
    if (Field)
    {
        const auto Snapshot=*Field;
        for (const auto& Member:Snapshot.EffectiveMembers)
            if (!RecordNativeField(EOGCombatLogEventType::FieldPulsed,Snapshot,Member,Reason,Error)) return false;
    }
    FlushTriggerRuntimeQueueToBattleQueue();
    return ResolveNativeReactions(Error) && ResolvePendingReplacementsMutating(Error) && ResolveNativeReactions(Error);
}
bool FOGTurnBattle::AdvanceNativeFieldOwnerAction(const FOGEntityId& Owner,FString& Error)
{
    if (State.ExecutionMode!=EOGCombatExecutionMode::Turn) return true;
    TArray<FOGEntityId> Due;
    for (const auto& Pair:NativeFields)
        if (Pair.Value.OwnerUnitId==Owner && NativeOwnerActions.FindRef(Owner)>Pair.Value.AppliedAtOwnerAction) Due.Add(Pair.Key);
    SortIds(Due);
    for (const auto& Id:Due)
    {
        auto* Field=NativeFields.Find(Id); if (!Field) continue;
        const auto* Definition=NativeFieldDefinitions.Find(Field->DefinitionId);
        if (!Definition) { Error=TEXT("A field owner-action pulse lost its admitted source definition."); return false; }
        const bool Expired=Field->RemainingOwnerActions>0 && --Field->RemainingOwnerActions==0;
        const bool Pulse=Field->RemainingOwnerActionsToPulse>0 && --Field->RemainingOwnerActionsToPulse==0;
        if (Pulse)
        {
            Field->RemainingOwnerActionsToPulse=Definition->TurnPulseIntervalOwnerActions;
            // Shared periodic ordering is inclusive: the last due pulse is
            // resolved before this exact field is removed at the same boundary.
            if (!PulseNativeField(Id,TEXT("owner_action_interval"),Error)) return false;
        }
        // A pulse reaction may already have removed this original instance.
        if (Expired && !RemoveNativeField(Id,TEXT("authored_owner_action_expiry"),Error)) return false;
    }
    return RefreshNativeFields(Error);
}
const FOGNativeContextualRule* FOGTurnBattle::FindNativeContextualRule(const FOGEntityId& Recipient,const FOGEntityId& Instance) const
{
    for (const auto* Rules:{DomainRuleProjections.Find(Recipient),FieldRuleProjections.Find(Recipient)})
        if (Rules) if (const auto* Rule=Rules->FindByPredicate([&](const auto& R){return R.InstanceId==Instance;})) return Rule;
    return nullptr;
}
