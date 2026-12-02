#include "Combat/OGPlayerTurnTactics.h"

#include "Combat/OGNativeBattleCommands.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
constexpr const TCHAR* PlayerTurnRulesField = TEXT("turn_rules_v1");

bool DecodePlayerTurnRules(const TSharedPtr<FJsonObject>& Root, TArray<FOGPlayerTurnRule>& Out)
{
    Out.Reset();
    if (!Root) return false;
    if (!Root->HasField(PlayerTurnRulesField)) return true;
    const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
    if (!Root->TryGetArrayField(PlayerTurnRulesField, Items)) return false;
    TArray<FOGPlayerTurnRule> Parsed;
    for (const auto& Item : *Items)
    {
        const TSharedPtr<FJsonObject>* Object = nullptr;
        FString Command;
        double Percent;
        FOGPlayerTurnRule Rule;
        if (!Item || !Item->TryGetObject(Object) || !Object || !Object->IsValid() ||
            !(*Object)->TryGetStringField(TEXT("skill"), Rule.Skill.Value) || !Rule.Skill.IsValid() ||
            !(*Object)->TryGetStringField(TEXT("command"), Command) || Command.IsEmpty() || Command.Len() >= NAME_SIZE ||
            !(*Object)->TryGetStringField(TEXT("label"), Rule.Label) ||
            !(*Object)->TryGetNumberField(TEXT("max_own_hp_percent"), Percent) ||
            !FMath::IsFinite(Percent) || Percent < 0 || Percent > 100 || Percent != FMath::FloorToDouble(Percent))
            return false;
        Rule.Command = FName(*Command);
        if (Rule.Command.IsNone()) return false;
        Rule.MaximumOwnHpPercent = static_cast<int32>(Percent);
        Parsed.Add(MoveTemp(Rule));
    }
    Out = MoveTemp(Parsed);
    return true;
}
}

bool FOGPlayerTurnRule::Matches(const FOGNativeBattleCommand& Candidate) const
{
    return Skill == Candidate.SkillId && Command == Candidate.Id;
}

bool FOGPlayerTurnTactics::Read(const FString& Preset, TArray<FOGPlayerTurnRule>& Rules)
{
    TSharedPtr<FJsonObject> Root;
    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Preset), Root);
    return DecodePlayerTurnRules(Root, Rules);
}

bool FOGPlayerTurnTactics::Save(const TArray<FOGPlayerTurnRule>& Displayed,
    const TArray<FOGPlayerTurnRule>& Replacement, FString& Error)
{
    FOGPlayerProfileSettings Settings;
    const FString Path = FOGPlayerProfileSettingsService::DefaultProfilePath();
    if (!FOGPlayerProfileSettingsService::Load(Path, Settings, Error)) return false;
    TSharedPtr<FJsonObject> Root;
    TArray<FOGPlayerTurnRule> Current;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Settings.AutoCombatPresetJson), Root) ||
        !DecodePlayerTurnRules(Root, Current) || Current != Displayed)
    {
        Error = TEXT("Tactics have changed or could not be read. Reopen tactics to edit them.");
        return false;
    }
    TArray<TSharedPtr<FJsonValue>> Items;
    for (const auto& Rule : Replacement)
    {
        auto Object = MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("skill"), Rule.Skill.Value);
        Object->SetStringField(TEXT("command"), Rule.Command.ToString());
        Object->SetStringField(TEXT("label"), Rule.Label);
        Object->SetNumberField(TEXT("max_own_hp_percent"), Rule.MaximumOwnHpPercent);
        Items.Add(MakeShared<FJsonValueObject>(Object));
    }
    Root->SetArrayField(PlayerTurnRulesField, MoveTemp(Items));
    FString Saved;
    if (!FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Saved)))
    {
        Error = TEXT("Could not save turn tactics.");
        return false;
    }
    Settings.AutoCombatPresetJson = MoveTemp(Saved);
    return FOGPlayerProfileSettingsService::Save(Path, Settings, Error);
}
