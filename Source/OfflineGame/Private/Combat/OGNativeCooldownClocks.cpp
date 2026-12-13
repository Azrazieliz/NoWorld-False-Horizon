#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
int64 NativeBoundary(int64 Units,int64 PerTick)
{ return Units/PerTick+(Units%PerTick!=0?1:0); }
FString CooldownKey(const FOGEntityId& Owner,const FOGContentId& Skill)
{ return Owner.ToString()+TEXT("|")+Skill.ToString(); }
bool Exact(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64 Expected)
{ FString Value; return Object->TryGetStringField(Key,Value) && Value==LexToString(Expected); }
bool Text(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FString& Expected)
{ FString Value; return Object->TryGetStringField(Key,Value) && Value==Expected; }
bool ReadExact(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Out)
{ FString Value; return Object->TryGetStringField(Key,Value) && LexTryParseString(Out,*Value) && Value==LexToString(Out); }
}

bool FOGTurnBattle::ReadNativeCooldownRemaining(const FNativeCooldownClock& Clock,int64& Remaining,FString& Error) const
{
    Remaining=0;
    const auto* Specification=WorldAbilities.Find(Clock.WorldDefinitionId);
    int64 WorldUnits=0,ActionUnits=0;
    if (!Specification || !Specification->ReadCooldownClockUnits(WorldUnits,ActionUnits,Error) || Clock.RemainingUnits<0)
    { if (Error.IsEmpty()) Error=TEXT("The cooldown lost its exact original authored clock conversion."); return false; }
    const int64 Current=Clock.Mode==EOGCombatExecutionMode::World?State.WorldElapsedMilliseconds:
        NativeOwnerActions.FindRef(Clock.SourceUnitId);
    const int64 Anchor=Clock.Mode==EOGCombatExecutionMode::World?Clock.AnchorWorldMilliseconds:Clock.AnchorOwnerActions;
    const int64 PerTick=Clock.Mode==EOGCombatExecutionMode::World?WorldUnits:ActionUnits;
    if (Current<0 || Anchor<0 || (Current<Anchor &&
        (Clock.Mode!=EOGCombatExecutionMode::Turn || Anchor-Current!=1)))
    { Error=TEXT("Cooldown continuity cannot move backwards through its actual source clock."); return false; }
    const int64 Elapsed=Current>=Anchor?Current-Anchor:0;
    // Compare before multiplication. Once due, a large elapsed interval
    // cannot overflow into a second lifetime or a negative deadline.
    if (Elapsed>=NativeBoundary(Clock.RemainingUnits,PerTick)) { Remaining=0; return true; }
    Remaining=Clock.RemainingUnits-Elapsed*PerTick;
    return true;
}

bool FOGTurnBattle::RecordNativeCooldownClock(FNativeCooldownClock& Clock,EOGCombatLogEventType Type,
    int64 PreviousSequence,FString& Error)
{
    const auto* Specification=WorldAbilities.Find(Clock.WorldDefinitionId);
    int64 WorldUnits=0,ActionUnits=0;
    if (!Log.CanAppend() || !Specification || !Specification->ReadCooldownClockUnits(WorldUnits,ActionUnits,Error))
    { if (Error.IsEmpty()) Error=TEXT("The exact cooldown transition cannot retain its original causal journal."); return false; }
    Clock.LastSequence=Log.GetNextSequence();
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("schema"),TEXT("noworld.native_cooldown_clock.v1"));
    Data->SetStringField(TEXT("origin_action_id"),Clock.OriginActionId.ToString());
    Data->SetStringField(TEXT("accepted_native_ability_key"),Clock.AcceptedAbilityKey);
    Data->SetStringField(TEXT("world_definition_id"),Clock.WorldDefinitionId.ToString());
    Data->SetStringField(TEXT("remaining_clock_units_exact"),LexToString(Clock.RemainingUnits));
    Data->SetStringField(TEXT("units_per_world_ms_exact"),LexToString(WorldUnits));
    Data->SetStringField(TEXT("units_per_owner_action_exact"),LexToString(ActionUnits));
    Data->SetStringField(TEXT("world_anchor_exact"),LexToString(Clock.AnchorWorldMilliseconds));
    Data->SetStringField(TEXT("owner_action_anchor_exact"),LexToString(Clock.AnchorOwnerActions));
    Data->SetStringField(TEXT("previous_clock_sequence_exact"),LexToString(PreviousSequence));
    Data->SetStringField(TEXT("mode"),Clock.Mode==EOGCombatExecutionMode::World?TEXT("world"):TEXT("turn"));
    FOGCombatLogEvent Event; Event.Type=Type; Event.SourceUnitId=Clock.SourceUnitId;
    Event.SkillId=Clock.SkillId; Event.AcceptedSkillVersionId=Clock.AcceptedVersion;
    Event.PayloadJson.Reset();
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot record the actual cooldown clock transition."); return false; }
    Log.Append(MoveTemp(Event)); return true;
}

bool FOGTurnBattle::ArmNativeCooldownClock(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,
    const FOGNativeAbilityDefinition& Ability,const FOGContentId& AcceptedVersion,int64 OwnerActionAnchor,FString& Error)
{
    const FString Key=CooldownKey(Source.UnitEntityId,Action.SkillId);
    if (State.ExecutionMode==EOGCombatExecutionMode::World) NativeAbilityReadyActions.Remove(Key);
    else WorldAbilityReadyAt.Remove(Key);
    auto AcceptedSource=Source; AcceptedSource.SkillSet.CurrentForm=AcceptedVersion;
    const auto* Specification=FindWorldAbility(AcceptedSource,Action.SkillId);
    if (!Specification || !Specification->HasCooldownClockConversion())
    { NativeCooldownClocks.Remove(Key); return true; }
    int64 WorldUnits=0,ActionUnits=0;
    if (!Action.ActionId.IsValid() || Action.SourceUnitId!=Source.UnitEntityId || OwnerActionAnchor<0 ||
        !AcceptedVersion.IsValid() || !Ability.MatchesSource(Source.IdentityId,AcceptedVersion) ||
        !Specification->ValidatePackets(Ability,Error) || !Specification->ReadCooldownClockUnits(WorldUnits,ActionUnits,Error))
    { if (Error.IsEmpty()) Error=TEXT("Cooldown conversion must retain the actual accepted skill, Version and source action."); return false; }
    FNativeCooldownClock Clock;
    Clock.SourceUnitId=Source.UnitEntityId; Clock.OriginActionId=Action.ActionId; Clock.SkillId=Action.SkillId;
    Clock.AcceptedVersion=AcceptedVersion; Clock.AcceptedAbilityKey=NativeAbilityStorageKey(Ability);
    Clock.WorldDefinitionId=FindWorldAbilityDefinitionId(*Specification); Clock.Mode=State.ExecutionMode;
    Clock.RemainingUnits=Specification->CooldownMilliseconds*WorldUnits;
    Clock.AnchorWorldMilliseconds=State.WorldElapsedMilliseconds; Clock.AnchorOwnerActions=OwnerActionAnchor;
    if (!Clock.WorldDefinitionId.IsValid() || NativeAbilities.Find(Clock.AcceptedAbilityKey)!=&Ability ||
        !RecordNativeCooldownClock(Clock,EOGCombatLogEventType::CooldownClockArmed,-1,Error)) return false;
    NativeCooldownClocks.Add(Key,MoveTemp(Clock));
    return true;
}

bool FOGTurnBattle::ValidateNativeCooldownClock(const FString& Key,const FNativeCooldownClock& Clock,FString& Error) const
{
    const auto Fail=[&](const TCHAR* Message){Error=Message; return false;};
    const auto* Source=FindUnit(Clock.SourceUnitId);
    const auto* Specification=WorldAbilities.Find(Clock.WorldDefinitionId);
    const auto* Ability=NativeAbilities.Find(Clock.AcceptedAbilityKey);
    int64 WorldUnits=0,ActionUnits=0;
    if (!Source || !Specification || !Ability || Key!=CooldownKey(Clock.SourceUnitId,Clock.SkillId) ||
        !Clock.OriginActionId.IsValid() || !Clock.AcceptedVersion.IsValid() || Clock.Mode!=State.ExecutionMode ||
        Clock.SkillId!=Specification->SkillId || Clock.SkillId!=Ability->SkillId ||
        !Ability->MatchesSource(Source->IdentityId,Clock.AcceptedVersion) ||
        !Specification->ValidatePackets(*Ability,Error) || !Specification->ReadCooldownClockUnits(WorldUnits,ActionUnits,Error))
        return Fail(TEXT("Retained cooldown has no exact accepted source and authored conversion law."));
    auto Accepted=*Source; Accepted.SkillSet.CurrentForm=Clock.AcceptedVersion;
    if (!Specification->Matches(Accepted) || Clock.RemainingUnits<=0 ||
        Clock.RemainingUnits>Specification->CooldownMilliseconds*WorldUnits ||
        Clock.AnchorWorldMilliseconds<0 || Clock.AnchorWorldMilliseconds>State.WorldElapsedMilliseconds ||
        Clock.AnchorOwnerActions<0 || !OGCheckedCombatClock::IsNextActionReady(
            NativeOwnerActions.FindRef(Clock.SourceUnitId),Clock.AnchorOwnerActions) ||
        Clock.LastSequence<0 || Clock.LastSequence>=Log.GetNextSequence())
        return Fail(TEXT("Retained cooldown changed its original duration, source frontier or causal sequence."));
    int64 Expected=0;
    const auto* Deadline=Clock.Mode==EOGCombatExecutionMode::World?WorldAbilityReadyAt.Find(Key):NativeAbilityReadyActions.Find(Key);
    const int64 Delay=NativeBoundary(Clock.RemainingUnits,Clock.Mode==EOGCombatExecutionMode::World?WorldUnits:ActionUnits);
    if (!Deadline || !OGCheckedCombatClock::TryAdd(
        Clock.Mode==EOGCombatExecutionMode::World?Clock.AnchorWorldMilliseconds:Clock.AnchorOwnerActions,Delay,Expected) ||
        (Clock.Mode==EOGCombatExecutionMode::Turn && !OGCheckedCombatClock::TryAdd(Expected,int64(1),Expected)) || *Deadline!=Expected)
        return Fail(TEXT("Retained cooldown deadline differs from its exact remaining fraction and native frontier."));
    const int64 First=Log.GetEvents().IsEmpty()?Log.GetNextSequence():Log.GetEvents()[0].Sequence;
    const auto* Event=Log.GetEvents().FindByPredicate([&](const auto& Entry){return Entry.Sequence==Clock.LastSequence;});
    if (!Event) return Clock.LastSequence<First || Fail(TEXT("Retained cooldown lost its actual latest clock event."));
    TSharedPtr<FJsonObject> Data;
    if ((Event->Type!=EOGCombatLogEventType::CooldownClockArmed && Event->Type!=EOGCombatLogEventType::CooldownClockConverted) ||
        Event->SourceUnitId!=Clock.SourceUnitId || Event->SkillId!=Clock.SkillId || Event->AcceptedSkillVersionId!=Clock.AcceptedVersion ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event->PayloadJson),Data) || !Data ||
        !Text(Data,TEXT("schema"),TEXT("noworld.native_cooldown_clock.v1")) ||
        !Text(Data,TEXT("origin_action_id"),Clock.OriginActionId.ToString()) ||
        !Text(Data,TEXT("accepted_native_ability_key"),Clock.AcceptedAbilityKey) ||
        !Text(Data,TEXT("world_definition_id"),Clock.WorldDefinitionId.ToString()) ||
        !Text(Data,TEXT("mode"),Clock.Mode==EOGCombatExecutionMode::World?TEXT("world"):TEXT("turn")) ||
        !Exact(Data,TEXT("remaining_clock_units_exact"),Clock.RemainingUnits) ||
        !Exact(Data,TEXT("units_per_world_ms_exact"),WorldUnits) || !Exact(Data,TEXT("units_per_owner_action_exact"),ActionUnits) ||
        !Exact(Data,TEXT("world_anchor_exact"),Clock.AnchorWorldMilliseconds) ||
        !Exact(Data,TEXT("owner_action_anchor_exact"),Clock.AnchorOwnerActions))
        return Fail(TEXT("Retained cooldown differs from its original immutable clock witness."));
    int64 Previous=-1;
    if (!ReadExact(Data,TEXT("previous_clock_sequence_exact"),Previous) ||
        (Event->Type==EOGCombatLogEventType::CooldownClockArmed?
            (Previous!=-1 || Clock.RemainingUnits!=Specification->CooldownMilliseconds*WorldUnits):
            (Previous<0 || Previous>=Clock.LastSequence)))
        return Fail(TEXT("Retained cooldown has no original arm or ordered conversion ancestry."));
    if (Previous>=First)
    {
        const auto* Prior=Log.GetEvents().FindByPredicate([&](const auto& Entry){return Entry.Sequence==Previous;});
        TSharedPtr<FJsonObject> Before; int64 PriorRemaining=0,PriorWorld=0,PriorActions=0;
        if (!Prior || (Prior->Type!=EOGCombatLogEventType::CooldownClockArmed && Prior->Type!=EOGCombatLogEventType::CooldownClockConverted) ||
            Prior->SourceUnitId!=Clock.SourceUnitId || Prior->SkillId!=Clock.SkillId || Prior->AcceptedSkillVersionId!=Clock.AcceptedVersion ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Prior->PayloadJson),Before) || !Before ||
            !Text(Before,TEXT("origin_action_id"),Clock.OriginActionId.ToString()) ||
            !Text(Before,TEXT("accepted_native_ability_key"),Clock.AcceptedAbilityKey) ||
            !Text(Before,TEXT("world_definition_id"),Clock.WorldDefinitionId.ToString()) ||
            !Text(Before,TEXT("mode"),Clock.Mode==EOGCombatExecutionMode::World?TEXT("turn"):TEXT("world")) ||
            !ReadExact(Before,TEXT("remaining_clock_units_exact"),PriorRemaining) || PriorRemaining<Clock.RemainingUnits ||
            !ReadExact(Before,TEXT("world_anchor_exact"),PriorWorld) || PriorWorld<0 || PriorWorld>Clock.AnchorWorldMilliseconds ||
            !ReadExact(Before,TEXT("owner_action_anchor_exact"),PriorActions) || PriorActions<0 || PriorActions>Clock.AnchorOwnerActions ||
            !Exact(Before,TEXT("units_per_world_ms_exact"),WorldUnits) || !Exact(Before,TEXT("units_per_owner_action_exact"),ActionUnits))
            return Fail(TEXT("Cooldown conversion ancestry changed its actual accepted source or clock progress."));
        const int64 Elapsed=Clock.Mode==EOGCombatExecutionMode::World?
            Clock.AnchorOwnerActions-PriorActions:Clock.AnchorWorldMilliseconds-PriorWorld;
        const int64 Unit=Clock.Mode==EOGCombatExecutionMode::World?ActionUnits:WorldUnits;
        if (Elapsed>=NativeBoundary(PriorRemaining,Unit) || PriorRemaining-Elapsed*Unit!=Clock.RemainingUnits)
            return Fail(TEXT("Cooldown conversion discarded or manufactured an exact remaining clock fraction."));
    }
    int64 Remaining=0; return ReadNativeCooldownRemaining(Clock,Remaining,Error);
}

bool FOGTurnBattle::ConvertNativeCooldownClocks(EOGCombatExecutionMode Destination,FString& Error)
{
    if (Destination==State.ExecutionMode) return true;
    TArray<FString> Keys;
    if (State.ExecutionMode==EOGCombatExecutionMode::World) WorldAbilityReadyAt.GetKeys(Keys);
    else NativeAbilityReadyActions.GetKeys(Keys);
    Keys.Sort();
    for (const auto& Key:Keys)
    {
        auto* Clock=NativeCooldownClocks.Find(Key);
        FString OwnerText,SkillText; FGuid OwnerGuid;
        if (!Key.Split(TEXT("|"),&OwnerText,&SkillText) || !FGuid::Parse(OwnerText,OwnerGuid) || !OwnerGuid.IsValid())
        { Error=TEXT("A live cooldown lost its actual original owner."); return false; }
        const FOGEntityId Owner(OwnerGuid);
        const bool Ready=State.ExecutionMode==EOGCombatExecutionMode::World?
            WorldAbilityReadyAt.FindChecked(Key)<=State.WorldElapsedMilliseconds:
            OGCheckedCombatClock::IsNextActionReady(NativeOwnerActions.FindRef(Owner),NativeAbilityReadyActions.FindChecked(Key));
        if (Ready)
        {
            NativeCooldownClocks.Remove(Key); WorldAbilityReadyAt.Remove(Key); NativeAbilityReadyActions.Remove(Key); continue;
        }
        if (!Clock || !ValidateNativeCooldownClock(Key,*Clock,Error))
        { if (Error.IsEmpty()) Error=TEXT("This active cooldown has no original source-authorized clock conversion."); return false; }
        int64 Remaining=0,WorldUnits=0,ActionUnits=0;
        if (!ReadNativeCooldownRemaining(*Clock,Remaining,Error) || Remaining<=0 ||
            !WorldAbilities.FindChecked(Clock->WorldDefinitionId).ReadCooldownClockUnits(WorldUnits,ActionUnits,Error)) return false;
        const int64 Previous=Clock->LastSequence;
        Clock->RemainingUnits=Remaining; Clock->Mode=Destination;
        Clock->AnchorWorldMilliseconds=State.WorldElapsedMilliseconds;
        Clock->AnchorOwnerActions=NativeOwnerActions.FindRef(Owner);
        int64 Deadline=0;
        const int64 Delay=NativeBoundary(Remaining,Destination==EOGCombatExecutionMode::World?WorldUnits:ActionUnits);
        if (!OGCheckedCombatClock::TryAdd(Destination==EOGCombatExecutionMode::World?
                Clock->AnchorWorldMilliseconds:Clock->AnchorOwnerActions,Delay,Deadline) ||
            (Destination==EOGCombatExecutionMode::Turn && !OGCheckedCombatClock::TryAdd(Deadline,int64(1),Deadline)))
        { Error=TEXT("The source-authorized cooldown cannot be represented on the destination native clock."); return false; }
        if (Destination==EOGCombatExecutionMode::World)
        { WorldAbilityReadyAt.Add(Key,Deadline); NativeAbilityReadyActions.Remove(Key); }
        else { NativeAbilityReadyActions.Add(Key,Deadline); WorldAbilityReadyAt.Remove(Key); }
        if (!RecordNativeCooldownClock(*Clock,EOGCombatLogEventType::CooldownClockConverted,Previous,Error)) return false;
    }
    return true;
}
