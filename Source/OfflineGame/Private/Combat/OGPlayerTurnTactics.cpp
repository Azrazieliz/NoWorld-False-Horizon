#include "Combat/OGPlayerTurnTactics.h"

#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGTurnBattle.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "JsonObjectConverter.h"

namespace
{
constexpr const TCHAR* LibraryField = TEXT("turn_policy_library_v1");
constexpr const TCHAR* LegacyRulesField = TEXT("turn_rules_v1");

bool ReadInteger(const FJsonObject& Object, const TCHAR* Field, int32 Minimum, int32 Maximum, int32& Out)
{
    double Number;
    if (!Object.TryGetNumberField(Field, Number) || !FMath::IsFinite(Number) ||
        Number < Minimum || Number > Maximum || Number != FMath::FloorToDouble(Number))
        return false;
    Out = static_cast<int32>(Number);
    return true;
}

bool DecodeCondition(const FJsonObject& Parent,const TCHAR* Field,FOGNativeMechanicalCondition& Out)
{
    const TSharedPtr<FJsonObject>* Object=nullptr; FString Error;
    return Parent.TryGetObjectField(Field,Object) && Object && Object->IsValid() &&
        FJsonObjectConverter::JsonObjectToUStruct(Object->ToSharedRef(),FOGNativeMechanicalCondition::StaticStruct(),&Out,0,0) &&
        Out.Validate(Error);
}
TSharedPtr<FJsonValue> EncodeCondition(const FOGNativeMechanicalCondition& Condition)
{
    auto Object=MakeShared<FJsonObject>();
    if (!FJsonObjectConverter::UStructToJsonObject(FOGNativeMechanicalCondition::StaticStruct(),&Condition,Object,0,0))
        return MakeShared<FJsonValueNull>();
    return MakeShared<FJsonValueObject>(Object);
}

bool DecodeRules(const FJsonObject& Object, const TCHAR* Field, bool bLegacy, TArray<FOGPlayerTurnRule>& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
    if (!Object.TryGetArrayField(Field, Items)) return false;
    for (const auto& Item : *Items)
    {
        const TSharedPtr<FJsonObject>* RuleObject = nullptr;
        FString Command;
        FOGPlayerTurnRule Rule;
        if (!Item || !Item->TryGetObject(RuleObject) || !RuleObject || !RuleObject->IsValid() ||
            !(*RuleObject)->TryGetStringField(TEXT("skill"), Rule.Skill.Value) || !Rule.Skill.IsValid() ||
            !(*RuleObject)->TryGetStringField(TEXT("command"), Command) || Command.IsEmpty() || Command.Len() >= NAME_SIZE ||
            !(*RuleObject)->TryGetStringField(TEXT("label"), Rule.Label) ||
            !ReadInteger(**RuleObject, TEXT("max_own_hp_percent"), 0, 100, Rule.MaximumOwnHpPercent))
            return false;
        Rule.Command = FName(*Command);
        if (Rule.Command.IsNone()) return false;
        const auto Member=[&](const TCHAR* Key,FOGEntityId& Target)
        {
            if (!(*RuleObject)->HasField(Key)) return true;
            FString Id;
            return !bLegacy && (*RuleObject)->TryGetStringField(Key,Id) &&
                FGuid::Parse(Id,Target.Value) && Target.IsValid();
        };
        if (!Member(TEXT("participant_id"),Rule.Participant) ||
            !Member(TEXT("preceding_ally_id"),Rule.PrecedingAlly)) return false;
        if ((*RuleObject)->HasField(TEXT("team_sequence")))
        {
            const TSharedPtr<FJsonObject>* Sequence=nullptr;
            const TArray<TSharedPtr<FJsonValue>>* Steps=nullptr;
            if (bLegacy || !(*RuleObject)->TryGetObjectField(TEXT("team_sequence"),Sequence) || !Sequence || !*Sequence ||
                !(*Sequence)->TryGetStringField(TEXT("finisher_version"),Rule.FinisherVersion.Value) ||
                !(*Sequence)->HasTypedField<EJson::Boolean>(TEXT("prefer_setups")) ||
                !(*Sequence)->TryGetBoolField(TEXT("prefer_setups"),Rule.bPreferSetups) ||
                !(*Sequence)->TryGetArrayField(TEXT("ordered_setups"),Steps) || !Steps || Steps->IsEmpty()) return false;
            for (const auto& Value:*Steps)
            {
                const TSharedPtr<FJsonObject>* Entry=nullptr;
                FOGPlayerTurnSetup Setup; FString Actor,SetupCommand;
                if (!Value || !Value->TryGetObject(Entry) || !Entry || !*Entry ||
                    !(*Entry)->TryGetStringField(TEXT("participant"),Actor) || !FGuid::Parse(Actor,Setup.Participant.Value) ||
                    !(*Entry)->TryGetStringField(TEXT("skill"),Setup.Skill.Value) ||
                    !(*Entry)->TryGetStringField(TEXT("version"),Setup.Version.Value) ||
                    !(*Entry)->TryGetStringField(TEXT("command"),SetupCommand) || SetupCommand.IsEmpty() || SetupCommand.Len()>=NAME_SIZE ||
                    !(*Entry)->HasTypedField<EJson::Boolean>(TEXT("require_able")) ||
                    !(*Entry)->TryGetBoolField(TEXT("require_able"),Setup.bRequireAble) ||
                    !DecodeCondition(**Entry,TEXT("formation"),Setup.Formation)) return false;
                Setup.Command=FName(*SetupCommand);
                Rule.Setups.Add(MoveTemp(Setup));
            }
        }
        if (!bLegacy)
        {
            int32 Focus;
            if (!ReadInteger(**RuleObject, TEXT("focus"), 0, static_cast<int32>(EOGPlayerTurnFocus::DefeatedAlly), Focus) ||
                !ReadInteger(**RuleObject, TEXT("max_focus_hp_percent"), 0, 100, Rule.MaximumFocusHpPercent))
                return false;
            Rule.Focus = static_cast<EOGPlayerTurnFocus>(Focus);
        }
        if ((*RuleObject)->HasField(TEXT("condition")) && !DecodeCondition(**RuleObject,TEXT("condition"),Rule.Condition)) return false;
        if ((*RuleObject)->HasField(TEXT("group_conditions")))
        {
            const TArray<TSharedPtr<FJsonValue>>* Groups=nullptr;
            if (!(*RuleObject)->TryGetArrayField(TEXT("group_conditions"),Groups)) return false;
            for (const auto& Value:*Groups)
            {
                const auto Group=Value->AsObject(); FOGPlayerTurnGroupCondition Parsed; int32 Relation=0,Participants=0;
                if (!Group || !ReadInteger(*Group,TEXT("relation"),0,static_cast<int32>(EOGPlayerTurnFocus::DefeatedAlly),Relation) ||
                    !ReadInteger(*Group,TEXT("participants"),0,static_cast<int32>(EOGPlayerTurnParticipantSet::AllPresent),Participants) ||
                    !ReadInteger(*Group,TEXT("minimum"),0,MAX_int32,Parsed.Minimum) ||
                    !ReadInteger(*Group,TEXT("maximum"),-1,MAX_int32,Parsed.Maximum) ||
                    !DecodeCondition(*Group,TEXT("condition"),Parsed.Condition)) return false;
                Parsed.Relation=static_cast<EOGPlayerTurnFocus>(Relation); Parsed.Participants=static_cast<EOGPlayerTurnParticipantSet>(Participants);
                Rule.GroupConditions.Add(MoveTemp(Parsed));
            }
        }
        if ((*RuleObject)->HasField(TEXT("committed_skill")) && !(*RuleObject)->TryGetStringField(TEXT("committed_skill"),Rule.CommittedSkill.Value)) return false;
        if ((*RuleObject)->HasField(TEXT("commitment_scope")))
        {
            int32 Scope=0;
            if (!ReadInteger(**RuleObject,TEXT("commitment_scope"),0,
                static_cast<int32>(EOGPlayerTurnCommitmentScope::CastsAndIndependentDeliveries),Scope)) return false;
            Rule.CommitmentScope=static_cast<EOGPlayerTurnCommitmentScope>(Scope);
        }
        if ((*RuleObject)->HasField(TEXT("minimum_other_ally_commitments")) &&
            !ReadInteger(**RuleObject,TEXT("minimum_other_ally_commitments"),0,MAX_int32,Rule.MinimumOtherAllyCommitments)) return false;
        if ((*RuleObject)->HasField(TEXT("maximum_other_ally_commitments")) &&
            !ReadInteger(**RuleObject,TEXT("maximum_other_ally_commitments"),-1,MAX_int32,Rule.MaximumOtherAllyCommitments)) return false;
        FString ConditionError;
        if (!Rule.ValidateConditions(ConditionError)) return false;
        Out.Add(MoveTemp(Rule));
    }
    return true;
}

bool DecodeLibrary(const TSharedPtr<FJsonObject>& Root, FOGPlayerTurnTactics& Out)
{
    Out = FOGPlayerTurnTactics();
    if (!Root) return false;

    FOGPlayerTurnTactics Parsed;
    if (!Root->HasField(LibraryField))
    {
        if (!Root->HasField(LegacyRulesField)) return true;

        FOGPlayerTurnPolicy Policy;
        Policy.Id = FGuid(0, 0, 0, 1);
        Policy.Label = TEXT("Global tactics");
        if (!DecodeRules(*Root, LegacyRulesField, true, Policy.Rules)) return false;
        if (!Policy.Rules.IsEmpty()) Parsed.Policies.Add(MoveTemp(Policy));
        Out = MoveTemp(Parsed);
        return true;
    }

    const TSharedPtr<FJsonObject>* Library = nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Policies = nullptr;
    int32 Preset;
    if (!Root->TryGetObjectField(LibraryField, Library) || !Library || !Library->IsValid() ||
        !ReadInteger(**Library, TEXT("preset"), 0, static_cast<int32>(EOGPlayerTurnPreset::Recovery), Preset) ||
        !(*Library)->TryGetArrayField(TEXT("policies"), Policies))
        return false;
    Parsed.Preset = static_cast<EOGPlayerTurnPreset>(Preset);
    if ((*Library)->HasField(TEXT("playback_rate")) &&
        !ReadInteger(**Library, TEXT("playback_rate"), 1, 3, Parsed.PlaybackRate)) return false;

    TSet<FGuid> PolicyIds;
    for (const auto& Item : *Policies)
    {
        FOGPlayerTurnPolicy Policy;
        const TSharedPtr<FJsonObject>* Object = nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Team = nullptr;
        FString Id;
        if (!Item || !Item->TryGetObject(Object) || !Object || !Object->IsValid() ||
            !(*Object)->TryGetStringField(TEXT("id"), Id) || !FGuid::Parse(Id, Policy.Id) ||
            !Policy.Id.IsValid() || PolicyIds.Contains(Policy.Id) ||
            !(*Object)->TryGetStringField(TEXT("label"), Policy.Label) || Policy.Label.TrimStartAndEnd().IsEmpty() ||
            !(*Object)->TryGetArrayField(TEXT("team"), Team) ||
            !DecodeRules(**Object, TEXT("rules"), false, Policy.Rules))
            return false;

        if ((*Object)->HasField(TEXT("adaptive_plan_json")))
        {
            FString Error;
            if (!(*Object)->TryGetStringField(TEXT("adaptive_plan_json"),Policy.AdaptivePlanJson) ||
                !FOGPlayerTurnTactics::ValidateAdaptivePlan(Policy.AdaptivePlanJson,Error)) return false;
        }
        PolicyIds.Add(Policy.Id);
        TSet<FOGEntityId> Members;
        for (const auto& Member : *Team)
        {
            FString MemberId;
            FOGEntityId Entity;
            if (!Member || !Member->TryGetString(MemberId) || !FGuid::Parse(MemberId, Entity.Value) ||
                !Entity.IsValid() || Members.Contains(Entity))
                return false;
            Members.Add(Entity);
            Policy.Team.Add(Entity);
        }
        Policy.Team.Sort([](const FOGEntityId& A, const FOGEntityId& B) { return A.ToString() < B.ToString(); });
        for (const auto& Rule:Policy.Rules)
            if ((Rule.Participant.IsValid() && !Members.Contains(Rule.Participant)) ||
                (Rule.PrecedingAlly.IsValid() && !Members.Contains(Rule.PrecedingAlly)) ||
                Rule.Setups.ContainsByPredicate([&](const auto& Step){return !Members.Contains(Step.Participant);})) return false;
        Parsed.Policies.Add(MoveTemp(Policy));
    }
    Out = MoveTemp(Parsed);
    return true;
}

TArray<TSharedPtr<FJsonValue>> EncodeRules(const TArray<FOGPlayerTurnRule>& Rules)
{
    TArray<TSharedPtr<FJsonValue>> Items;
    for (const FOGPlayerTurnRule& Rule : Rules)
    {
        auto Object = MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("skill"), Rule.Skill.Value);
        Object->SetStringField(TEXT("command"), Rule.Command.ToString());
        if (Rule.Participant.IsValid()) Object->SetStringField(TEXT("participant_id"),Rule.Participant.ToString());
        if (Rule.PrecedingAlly.IsValid()) Object->SetStringField(TEXT("preceding_ally_id"),Rule.PrecedingAlly.ToString());
        if (!Rule.Setups.IsEmpty())
        {
            auto Sequence=MakeShared<FJsonObject>();
            Sequence->SetStringField(TEXT("finisher_version"),Rule.FinisherVersion.ToString());
            Sequence->SetBoolField(TEXT("prefer_setups"),Rule.bPreferSetups);
            TArray<TSharedPtr<FJsonValue>> Steps;
            for (const auto& Setup:Rule.Setups)
            {
                auto Entry=MakeShared<FJsonObject>();
                Entry->SetStringField(TEXT("participant"),Setup.Participant.ToString());
                Entry->SetStringField(TEXT("skill"),Setup.Skill.ToString());
                Entry->SetStringField(TEXT("version"),Setup.Version.ToString());
                Entry->SetStringField(TEXT("command"),Setup.Command.ToString());
                Entry->SetBoolField(TEXT("require_able"),Setup.bRequireAble);
                Entry->SetField(TEXT("formation"),EncodeCondition(Setup.Formation));
                Steps.Add(MakeShared<FJsonValueObject>(Entry));
            }
            Sequence->SetArrayField(TEXT("ordered_setups"),MoveTemp(Steps));
            Object->SetObjectField(TEXT("team_sequence"),Sequence);
        }
        Object->SetStringField(TEXT("label"), Rule.Label);
        Object->SetNumberField(TEXT("max_own_hp_percent"), Rule.MaximumOwnHpPercent);
        Object->SetNumberField(TEXT("focus"), static_cast<int32>(Rule.Focus));
        Object->SetNumberField(TEXT("max_focus_hp_percent"), Rule.MaximumFocusHpPercent);
        Object->SetField(TEXT("condition"),EncodeCondition(Rule.Condition));
        TArray<TSharedPtr<FJsonValue>> Groups;
        for (const auto& Group:Rule.GroupConditions)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("relation"),static_cast<int32>(Group.Relation));
            Row->SetNumberField(TEXT("participants"),static_cast<int32>(Group.Participants));
            Row->SetNumberField(TEXT("minimum"),Group.Minimum); Row->SetNumberField(TEXT("maximum"),Group.Maximum);
            Row->SetField(TEXT("condition"),EncodeCondition(Group.Condition)); Groups.Add(MakeShared<FJsonValueObject>(Row));
        }
        Object->SetArrayField(TEXT("group_conditions"),MoveTemp(Groups));
        Object->SetStringField(TEXT("committed_skill"),Rule.CommittedSkill.ToString());
        if (Rule.CommitmentScope!=EOGPlayerTurnCommitmentScope::ActiveCasts)
            Object->SetNumberField(TEXT("commitment_scope"),static_cast<uint8>(Rule.CommitmentScope));
        Object->SetNumberField(TEXT("minimum_other_ally_commitments"),Rule.MinimumOtherAllyCommitments);
        Object->SetNumberField(TEXT("maximum_other_ally_commitments"),Rule.MaximumOtherAllyCommitments);
        Items.Add(MakeShared<FJsonValueObject>(Object));
    }
    return Items;
}
}

bool FOGPlayerTurnRule::Matches(const FOGNativeBattleCommand& Candidate) const
{
    return Skill == Candidate.SkillId && Command == Candidate.Id;
}

void FOGPlayerTurnTactics::CollectRules(const TArray<FOGEntityId>& Team,
    const TArray<FOGNativeBattleCommand>& Commands,TArray<FOGPlayerTurnRule>& Out,
    const FOGTurnBattle* Battle,const FOGEntityId& Actor) const
{
    Out.Reset();
    auto AppendCompatible = [&](const FOGPlayerTurnPolicy& Policy)
    {
        for (const FOGPlayerTurnRule& Rule : Policy.Rules)
        {
            if (!Rule.Setups.IsEmpty())
            {
                if (!Battle || !Actor.IsValid() || Policy.Team.IsEmpty() ||
                    !Team.Contains(Actor) || !Team.Contains(Rule.Participant) ||
                    Rule.Setups.ContainsByPredicate([&](const auto& Step){return !Team.Contains(Step.Participant);})) continue;
                if (Actor!=Rule.Participant && (!Rule.bPreferSetups ||
                    !Rule.Setups.ContainsByPredicate([&](const auto& Step){return Step.Participant==Actor;}))) continue;
                FOGTeamSequenceReview Progress; FString Why;
                if (!Battle->ReviewTeamSequence(Rule,Progress,Why) || Progress.Role!=Actor) continue;
                if (Progress.WantsSetup() && Rule.bPreferSetups && Rule.Setups.IsValidIndex(Progress.Completed))
                {
                    // This is a preference on the normal Auto list, not a
                    // forced cast. Neither an unowned participant nor a prior
                    // decision may bypass fresh action/target preflight.
                    const auto& Step=Rule.Setups[Progress.Completed];
                    if (Step.Participant!=Actor) continue;
                    const auto* Choice=Commands.FindByPredicate([&](const auto& C)
                        {return C.SkillId==Step.Skill && C.Id==Step.Command;});
                    if (!Choice) continue;
                    auto& Setup=Out.AddDefaulted_GetRef();
                    Setup.Participant=Actor; Setup.Skill=Step.Skill; Setup.Command=Step.Command; Setup.Label=Choice->Label;
                    continue;
                }
                if (Progress.State!=EOGTeamSequenceState::Ready || Actor!=Rule.Participant) continue;
                if (!Commands.ContainsByPredicate([&](const auto& Candidate){return Rule.Matches(Candidate);})) continue;
                // This list belongs only to the current Auto decision.
                // Resolve the target-independent team chain once, not again
                // for every focus. All final live target filters still run.
                auto& Current=Out.Add_GetRef(Rule);
                Current.Setups.Reset(); Current.FinisherVersion={}; Current.bPreferSetups=false;
                continue;
            }
            if (Commands.ContainsByPredicate([&](const FOGNativeBattleCommand& Candidate) { return Rule.Matches(Candidate); }))
                Out.Add(Rule);
        }
    };
    ApplicablePolicies(Team,AppendCompatible);
}

void FOGPlayerTurnTactics::ApplicablePolicies(const TArray<FOGEntityId>& Team,
    TFunctionRef<void(const FOGPlayerTurnPolicy&)> Visit) const
{
    for (const FOGPlayerTurnPolicy& Policy : Policies)
        if (!Policy.Team.IsEmpty() && Policy.Team == Team) Visit(Policy);
    for (const FOGPlayerTurnPolicy& Policy : Policies)
        if (Policy.Team.IsEmpty()) Visit(Policy);
}

TSharedRef<FJsonObject> FOGPlayerTurnTactics::EncodeApplicableRules(const TArray<FOGEntityId>& Team) const
{
    auto Result=MakeShared<FJsonObject>();
    Result->SetNumberField(TEXT("preset"),static_cast<uint8>(Preset));
    TArray<TSharedPtr<FJsonValue>> Ordered;
    ApplicablePolicies(Team,[&](const FOGPlayerTurnPolicy& Policy)
    {
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("policy_id"),Policy.Id.ToString(EGuidFormats::DigitsWithHyphensLower));
        Row->SetBoolField(TEXT("team_specific"),!Policy.Team.IsEmpty());
        Row->SetArrayField(TEXT("rules"),EncodeRules(Policy.Rules));
        if (!Policy.AdaptivePlanJson.IsEmpty()) Row->SetStringField(TEXT("adaptive_plan_json"),Policy.AdaptivePlanJson);
        Ordered.Add(MakeShared<FJsonValueObject>(Row));
    });
    Result->SetArrayField(TEXT("applicable_policies"),MoveTemp(Ordered));
    return Result;
}

bool FOGPlayerTurnTactics::Read(const FString& Preset, FOGPlayerTurnTactics& Out)
{
    TSharedPtr<FJsonObject> Root;
    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Preset), Root);
    return DecodeLibrary(Root, Out);
}

bool FOGPlayerTurnTactics::Save(const FOGPlayerTurnTactics& Displayed,
    const FOGPlayerTurnTactics& Replacement, FString& Error)
{
    FOGPlayerProfileSettings Settings;
    const FString Path = FOGPlayerProfileSettingsService::DefaultProfilePath();
    if (!FOGPlayerProfileSettingsService::Load(Path, Settings, Error)) return false;

    TSharedPtr<FJsonObject> Root;
    FOGPlayerTurnTactics Current;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Settings.AutoCombatPresetJson), Root) ||
        !DecodeLibrary(Root, Current) || !(Current == Displayed))
    {
        Error = TEXT("Turn tactics changed. Reopen tactics to edit the current policies.");
        return false;
    }

    auto Library = MakeShared<FJsonObject>();
    Library->SetNumberField(TEXT("preset"), static_cast<int32>(Replacement.Preset));
    Library->SetNumberField(TEXT("playback_rate"), Replacement.PlaybackRate);
    TArray<TSharedPtr<FJsonValue>> Policies;
    for (const FOGPlayerTurnPolicy& Policy : Replacement.Policies)
    {
        auto Object = MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("id"), Policy.Id.ToString());
        Object->SetStringField(TEXT("label"), Policy.Label);
        TArray<TSharedPtr<FJsonValue>> Team;
        for (const FOGEntityId& Member : Policy.Team)
            Team.Add(MakeShared<FJsonValueString>(Member.ToString()));
        Object->SetArrayField(TEXT("team"), MoveTemp(Team));
        Object->SetArrayField(TEXT("rules"), EncodeRules(Policy.Rules));
        if (!Policy.AdaptivePlanJson.IsEmpty()) Object->SetStringField(TEXT("adaptive_plan_json"),Policy.AdaptivePlanJson);
        Policies.Add(MakeShared<FJsonValueObject>(Object));
    }
    Library->SetArrayField(TEXT("policies"), MoveTemp(Policies));
    Root->SetObjectField(LibraryField, Library);

    FOGPlayerTurnTactics Decoded;
    FString Saved;
    if (!DecodeLibrary(Root, Decoded) || !(Decoded == Replacement) ||
        !FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Saved)))
    {
        Error = TEXT("Could not save invalid turn tactics.");
        return false;
    }

    Settings.AutoCombatPresetJson = MoveTemp(Saved);
    return FOGPlayerProfileSettingsService::Save(Path, Settings, Error);
}
