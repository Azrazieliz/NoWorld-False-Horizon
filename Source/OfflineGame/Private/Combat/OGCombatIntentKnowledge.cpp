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

bool ReadMoveChoice(const FString& Resolution,FName& Branch,FName& Mode,
    FString* RawBranch=nullptr,FString* RawMode=nullptr)
{
    FString BranchText,ModeText;
    if (!Resolution.IsEmpty())
    {
        TSharedPtr<FJsonObject> Context;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Resolution),Context) || !Context)
            return false;
        Context->TryGetStringField(TEXT("branch"),BranchText);
        Context->TryGetStringField(TEXT("mode"),ModeText);
    }
    Branch=FName(*BranchText);
    Mode=FName(*ModeText);
    if (RawBranch) *RawBranch=MoveTemp(BranchText);
    if (RawMode) *RawMode=MoveTemp(ModeText);
    return true;
}

bool ReadMoveScope(const FJsonObject& Json,const FOGCombatUnitState& Source,
    const TCHAR* IdentityField,const TCHAR* VersionField)
{
    FString Identity,Version;
    return Json.TryGetStringField(IdentityField,Identity) && Identity==Source.IdentityId.ToString() &&
        Json.TryGetStringField(VersionField,Version) && Version==Source.SkillSet.CurrentForm.ToString();
}

FObservedMove ReadMove(const FOGCombatUnitState& Source, const FOGResolvedCombatAction& Action)
{
    FObservedMove Move;
    if (!Source.IdentityId.IsValid() || !Source.SkillSet.CurrentForm.IsValid() || !Action.SkillId.IsValid() ||
        Source.UnitEntityId != Action.SourceUnitId)
        return Move;

    // Preserve the original hash preimage, including empty branch or mode.
    // FName's NAME_None spelling cannot substitute for the raw empty string.
    FString Branch, Mode;
    if (!ReadMoveChoice(Action.ResolutionJson,Move.Branch,Move.Mode,&Branch,&Mode)) return Move;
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

bool CheckObservedMoveReceipt(const IOGWorldStore& Store,const FOGEntityId& Ruler,
    const FOGCombatUnitState& Source,const FOGContentId& Skill,const FObservedMove& Move,
    const FOGKnowledgeFactRecord& Fact,bool& Proven,FString& Error)
{
    Proven=false;
    if (Fact.BeliefState!=TEXT("confirmed") || !Fact.SourceEventId.IsValid() || !Fact.SourceEntityId.IsValid() ||
        Fact.LearnedWorldTick<0 || Fact.UpdatedWorldTick<Fact.LearnedWorldTick ||
        (Fact.bHasEvidenceWorldTick && Fact.EvidenceWorldTick!=Fact.UpdatedWorldTick)) return true;

    TSharedPtr<FJsonObject> Value;
    FString Ability,Branch,Mode;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Fact.ValueJson),Value) || !Value ||
        !ReadMoveScope(*Value,Source,TEXT("identity_id"),TEXT("version_id")) ||
        !Value->TryGetStringField(TEXT("ability_id"),Ability) || Ability!=Skill.ToString() ||
        !Value->TryGetStringField(TEXT("branch"),Branch) || FName(*Branch)!=Move.Branch ||
        !Value->TryGetStringField(TEXT("mode"),Mode) || FName(*Mode)!=Move.Mode) return true;

    bool Found=false;
    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId,Found,Receipt,Error)) return false;
    const bool bWorldContact=Receipt.EventType==TEXT("combat.world_impact_resolved") || Receipt.EventType==TEXT("combat.world_projectile_contact");
    if (!Found || (!bWorldContact && Receipt.EventType!=TEXT("combat.turn_action_resolved")) || Receipt.PrimaryEntity!=Ruler ||
        Receipt.WorldTick!=Fact.UpdatedWorldTick || !Receipt.RelatedEntities.Contains(Fact.SourceEntityId)) return true;

    TSharedPtr<FJsonObject> Payload;
    FString ReceiptSource,ReceiptSkill,Resolution;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("source_unit_id"),ReceiptSource) || ReceiptSource!=Fact.SourceEntityId.ToString() ||
        !Payload->TryGetStringField(TEXT("skill_id"),ReceiptSkill) || ReceiptSkill!=Skill.ToString() ||
        !Payload->TryGetStringField(TEXT("resolution_json"),Resolution)) return true;
    // Older exact action receipts carry source and move choice but not separate
    // identity/version fields; their typed observed fact retains that scope.
    const bool bHasNewScope=bWorldContact || Payload->HasField(TEXT("source_identity_id")) || Payload->HasField(TEXT("source_version_id"));
    if (bHasNewScope && !ReadMoveScope(*Payload,Source,TEXT("source_identity_id"),TEXT("source_version_id"))) return true;
    if (bWorldContact)
    {
        FString TargetText; FGuid TargetId;
        const TArray<TSharedPtr<FJsonValue>>* Targets=nullptr;
        if (!Value->TryGetStringField(TEXT("observed_target_id"),TargetText) ||
            !FGuid::Parse(TargetText,TargetId) || !TargetId.IsValid() ||
            !Receipt.RelatedEntities.Contains(FOGEntityId(TargetId)) ||
            !Payload->TryGetArrayField(TEXT("target_unit_ids"),Targets) || !Targets ||
            !Targets->ContainsByPredicate([&](const auto& Entry)
                { return Entry && Entry->Type==EJson::String && Entry->AsString()==TargetText; }))
            return true;
    }
    FName WitnessBranch,WitnessMode;
    Proven=ReadMoveChoice(Resolution,WitnessBranch,WitnessMode) && WitnessBranch==Move.Branch && WitnessMode==Move.Mode;
    return true;
}

}

bool OGCombatIntentKnowledge::RecordObservedAction(IOGWorldStore& Store, const FOGTurnBattleState& Before,
    const FOGEntityId& Ruler, const FOGResolvedCombatAction& Action, const FOGWorldEvent& Event, FString& Error)
{
    const auto* Source = Before.Units.FindByPredicate([&](const auto& Unit) { return Unit.UnitEntityId == Action.SourceUnitId; });
    const bool ProjectileContact=Event.EventType==TEXT("combat.world_projectile_contact");
    if (!Source || (!ProjectileContact && !Source->IsLivingFieldTarget())) return true;
    FOGCombatUnitState AcceptedSource;
    if (ProjectileContact)
    {
        // The visible packet may outlive its original owner or source Version.
        // Observe only the exact accepted scope carried by the real contact,
        // never reinterpret that action using the owner's current form.
        TSharedPtr<FJsonObject> Payload; FString Unit,Identity,Version,Skill,Cast,Resolution;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload ||
            !Payload->HasTypedField<EJson::Object>(TEXT("native_projectile")) ||
            !Payload->TryGetStringField(TEXT("source_unit_id"),Unit) || Unit!=Source->UnitEntityId.ToString() ||
            !Payload->TryGetStringField(TEXT("source_identity_id"),Identity) || Identity!=Source->IdentityId.ToString() ||
            !Payload->TryGetStringField(TEXT("source_version_id"),Version) || !FOGContentId(Version).IsValid() ||
            !Payload->TryGetStringField(TEXT("skill_id"),Skill) || Skill!=Action.SkillId.ToString() ||
            !Payload->TryGetStringField(TEXT("action_id"),Cast) || Cast!=Action.ActionId.ToString() ||
            !Payload->TryGetStringField(TEXT("resolution_json"),Resolution) || Resolution!=Action.ResolutionJson)
        { Error=TEXT("Observed projectile contact lacks its original accepted source scope."); return false; }
        AcceptedSource=*Source; AcceptedSource.SkillSet.CurrentForm=FOGContentId(Version); Source=&AcceptedSource;
    }
    const FObservedMove Move = ReadMove(*Source, Action);
    if (Move.Key.IsNone()) return true;

    bool bOwned = false;
    if (!IsPlayerOwned(Store, Ruler, Source->UnitEntityId, bOwned, Error)) return false;
    if (bOwned) return true;

    FOGEntityId ObservedTarget;
    bool bObserved = false;
    for (const FOGEntityId& TargetId : Action.TargetUnitIds)
    {
        const auto* Target = Before.Units.FindByPredicate([&](const auto& Unit) { return Unit.UnitEntityId == TargetId; });
        if (!Target || !Target->IsLivingFieldTarget() || Target->TeamIndex == Source->TeamIndex) continue;
        if (!IsPlayerOwned(Store, Ruler, TargetId, bObserved, Error)) return false;
        if (bObserved) { ObservedTarget=TargetId; break; }
    }
    if (!bObserved) return true;

    FOGKnowledgeFactRecord Fact;
    bool bFound = false;
    if (!Store.TryReadKnowledgeFact(Ruler, Move.Key, FOGEntityId(), bFound, Fact, Error)) return false;
    if (bFound)
    {
        bool bProven=false;
        if (!CheckObservedMoveReceipt(Store,Ruler,*Source,Action.SkillId,Move,Fact,bProven,Error)) return false;
        if (bProven || Fact.UpdatedWorldTick>Event.WorldTick) return true;
    }
    auto Value = MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("identity_id"), Source->IdentityId.ToString());
    Value->SetStringField(TEXT("version_id"), Source->SkillSet.CurrentForm.ToString());
    Value->SetStringField(TEXT("ability_id"), Action.SkillId.ToString());
    Value->SetStringField(TEXT("branch"), Move.Branch.IsNone() ? FString() : Move.Branch.ToString());
    Value->SetStringField(TEXT("mode"), Move.Mode.IsNone() ? FString() : Move.Mode.ToString());
    if (Event.EventType==TEXT("combat.world_impact_resolved") || ProjectileContact)
        Value->SetStringField(TEXT("observed_target_id"),ObservedTarget.ToString());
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
    bool bProven=false;
    if (!Store.TryReadKnowledgeFact(Ruler, Move.Key, FOGEntityId(), bFound, Fact, Error) || !bFound ||
        !CheckObservedMoveReceipt(Store,Ruler,Source,Action.SkillId,Move,Fact,bProven,Error) || !bProven)
        return FString();

    FOGNativeBattleCommandSet Set;
    if (!FOGNativeBattleCommands::BuildFor(Source, Set, Error)) return FString();
    for (const auto& Command : Set.Commands)
        if (Command.SkillId == Action.SkillId && Command.Branch == Move.Branch && Command.Mode == Move.Mode &&
            !Command.Label.IsEmpty() && Command.Label != Action.SkillId.ToString())
            return Command.Label;
    return FString();
}
