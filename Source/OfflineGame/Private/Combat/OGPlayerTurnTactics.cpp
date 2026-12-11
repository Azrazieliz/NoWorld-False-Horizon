#include "Combat/OGPlayerTurnTactics.h"

#include "Combat/OGNativeBattleCommands.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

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
        if (!bLegacy)
        {
            int32 Focus;
            if (!ReadInteger(**RuleObject, TEXT("focus"), 0, static_cast<int32>(EOGPlayerTurnFocus::DefeatedAlly), Focus) ||
                !ReadInteger(**RuleObject, TEXT("max_focus_hp_percent"), 0, 100, Rule.MaximumFocusHpPercent))
                return false;
            Rule.Focus = static_cast<EOGPlayerTurnFocus>(Focus);
        }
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
        Object->SetStringField(TEXT("label"), Rule.Label);
        Object->SetNumberField(TEXT("max_own_hp_percent"), Rule.MaximumOwnHpPercent);
        Object->SetNumberField(TEXT("focus"), static_cast<int32>(Rule.Focus));
        Object->SetNumberField(TEXT("max_focus_hp_percent"), Rule.MaximumFocusHpPercent);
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
    const TArray<FOGNativeBattleCommand>& Commands, TArray<FOGPlayerTurnRule>& Out) const
{
    Out.Reset();
    auto AppendCompatible = [&](const FOGPlayerTurnPolicy& Policy)
    {
        for (const FOGPlayerTurnRule& Rule : Policy.Rules)
            if (Commands.ContainsByPredicate([&](const FOGNativeBattleCommand& Candidate) { return Rule.Matches(Candidate); }))
                Out.Add(Rule);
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
