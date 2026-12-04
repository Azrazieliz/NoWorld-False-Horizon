#include "Combat/OGCombatIntentKnowledge.h"

#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGTurnBattle.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
struct FObservedMove
{
    FName Key, Branch, Mode;
};

FObservedMove ReadMove(const FOGCombatUnitState& Source, const FOGResolvedCombatAction& Action)
{
    FObservedMove Move;
    if (!Source.IdentityId.IsValid() || !Source.SkillSet.CurrentForm.IsValid() || !Action.SkillId.IsValid() ||
        Source.UnitEntityId != Action.SourceUnitId)
        return Move;

    FString Branch, Mode;
    if (!Action.ResolutionJson.IsEmpty())
    {
        TSharedPtr<FJsonObject> Context;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Action.ResolutionJson), Context) || !Context)
            return Move;
        Context->TryGetStringField(TEXT("branch"), Branch);
        Context->TryGetStringField(TEXT("mode"), Mode);
    }
    Move.Branch = FName(*Branch);
    Move.Mode = FName(*Mode);
    const FString ExactMove = Source.IdentityId.ToString() + TEXT("|") + Source.SkillSet.CurrentForm.ToString() +
        TEXT("|") + Action.SkillId.ToString() + TEXT("|") + Branch.ToLower() + TEXT("|") + Mode.ToLower();
    Move.Key = FName(*(TEXT("combat.observed_move.") + FMD5::HashAnsiString(*ExactMove)));
    return Move;
}

bool IsPlayerOwned(const IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGEntityId& Unit,
    bool& bOwned, FString& Error)
{
    bOwned = Unit == Ruler;
    if (bOwned) return true;
    bool bFound = false;
    FOGCharacterManifestationRecord Record;
    if (!Store.TryReadCharacterManifestation(Unit, bFound, Record, Error)) return false;
    bOwned = bFound && Record.OwningRulerId == Ruler;
    return true;
}
}

bool OGCombatIntentKnowledge::RecordObservedAction(IOGWorldStore& Store, const FOGTurnBattleState& Before,
    const FOGEntityId& Ruler, const FOGResolvedCombatAction& Action, const FOGWorldEvent& Event, FString& Error)
{
    const auto* Source = Before.Units.FindByPredicate([&](const auto& Unit) { return Unit.UnitEntityId == Action.SourceUnitId; });
    if (!Source || !Source->IsLivingFieldTarget()) return true;
    const FObservedMove Move = ReadMove(*Source, Action);
    if (Move.Key.IsNone()) return true;

    bool bOwned = false;
    if (!IsPlayerOwned(Store, Ruler, Source->UnitEntityId, bOwned, Error)) return false;
    if (bOwned) return true;

    bool bObserved = false;
    for (const FOGEntityId& TargetId : Action.TargetUnitIds)
    {
        const auto* Target = Before.Units.FindByPredicate([&](const auto& Unit) { return Unit.UnitEntityId == TargetId; });
        if (!Target || !Target->IsLivingFieldTarget() || Target->TeamIndex == Source->TeamIndex) continue;
        if (!IsPlayerOwned(Store, Ruler, TargetId, bObserved, Error)) return false;
        if (bObserved) break;
    }
    if (!bObserved) return true;

    FOGKnowledgeFactRecord Fact;
    bool bFound = false;
    if (!Store.TryReadKnowledgeFact(Ruler, Move.Key, FOGEntityId(), bFound, Fact, Error)) return false;
    if (bFound && Fact.BeliefState == TEXT("confirmed") && Fact.SourceEventId.IsValid()) return true;
    auto Value = MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("identity_id"), Source->IdentityId.ToString());
    Value->SetStringField(TEXT("version_id"), Source->SkillSet.CurrentForm.ToString());
    Value->SetStringField(TEXT("ability_id"), Action.SkillId.ToString());
    Value->SetStringField(TEXT("branch"), Move.Branch.IsNone() ? FString() : Move.Branch.ToString());
    Value->SetStringField(TEXT("mode"), Move.Mode.IsNone() ? FString() : Move.Mode.ToString());
    if (!FJsonSerializer::Serialize(Value, TJsonWriterFactory<>::Create(&Fact.ValueJson)))
    {
        Error = TEXT("Could not record the observed move.");
        return false;
    }
    Fact.OwnerEntityId = Ruler;
    Fact.FactKey = Move.Key;
    if (!bFound) Fact.LearnedWorldTick = Event.WorldTick;
    Fact.UpdatedWorldTick = Event.WorldTick;
    Fact.BeliefState = TEXT("confirmed");
    Fact.ConfidenceBps = 10000;
    Fact.SourceEntityId = Source->UnitEntityId;
    Fact.SourceEventId = Event.EventId;
    Fact.bHasEvidenceWorldTick = true;
    Fact.EvidenceWorldTick = Event.WorldTick;
    return Store.UpsertKnowledgeFact(Fact, Error);
}

FString OGCombatIntentKnowledge::ReadKnownIntent(const IOGWorldStore& Store, const FOGEntityId& Ruler,
    const FOGCombatUnitState& Source, const FOGResolvedCombatAction& Action)
{
    const FObservedMove Move = ReadMove(Source, Action);
    if (Move.Key.IsNone()) return FString();
    FOGKnowledgeFactRecord Fact;
    FString Error;
    bool bFound = false;
    if (!Store.TryReadKnowledgeFact(Ruler, Move.Key, FOGEntityId(), bFound, Fact, Error) ||
        !bFound || Fact.BeliefState != TEXT("confirmed") || !Fact.SourceEventId.IsValid())
        return FString();

    FOGNativeBattleCommandSet Set;
    if (!FOGNativeBattleCommands::BuildFor(Source, Set, Error)) return FString();
    for (const auto& Command : Set.Commands)
        if (Command.SkillId == Action.SkillId && Command.Branch == Move.Branch && Command.Mode == Move.Mode &&
            !Command.Label.IsEmpty() && Command.Label != Action.SkillId.ToString())
            return Command.Label;
    return FString();
}
