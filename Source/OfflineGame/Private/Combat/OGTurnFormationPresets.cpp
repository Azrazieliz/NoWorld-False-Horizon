#include "Combat/OGTurnFormationPresets.h"

#include "Combat/OGTurnBattle.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/SecureHash.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FName FormationKind(TEXT("ruler_turn_formations"));

FOGEntityId LibraryId(const FOGEntityId& Ruler)
{
    const FString Key = TEXT("noworld.ruler.turn_formations:") + Ruler.ToString();
    FGuid Id;
    FGuid::ParseExact(FMD5::HashAnsiString(*Key), EGuidFormats::Digits, Id);
    return FOGEntityId(Id);
}

bool DecodeId(const FString& Text, FOGEntityId& Out, bool bAllowEmpty)
{
    Out = FOGEntityId();
    if (Text.IsEmpty()) return bAllowEmpty;
    FGuid Guid;
    if (!FGuid::Parse(Text, Guid) || !Guid.IsValid()) return false;
    Out = FOGEntityId(Guid);
    return true;
}

bool ValidateCommandSlots(const TArray<FOGContentId>& Slots, FString& Error)
{
    if (Slots.IsEmpty()) return true;
    if (Slots.Num() != UOGRulerTurnCommand::SlotCount)
    {
        Error = TEXT("Prepare all five Ruler Command positions.");
        return false;
    }
    TSet<FOGContentId> Commands;
    for (const auto& Id : Slots)
    {
        if (Id.IsEmpty()) continue;
        if (!Id.IsValid() || Commands.Contains(Id))
        {
            Error = TEXT("Each equipped Ruler Command must be valid and distinct.");
            return false;
        }
        Commands.Add(Id);
    }
    return true;
}

bool ReadLibrary(IOGWorldStore& Store, const FOGEntityId& Ruler,
    FOGTurnFormationPresets& Out, int64& Created, FString& Error)
{
    Out = FOGTurnFormationPresets();
    if (!Ruler.IsValid())
    {
        Error = TEXT("Select the local Ruler before editing formations.");
        return false;
    }
    bool bFound = false;
    FName Kind;
    FString Payload;
    if (!Store.TryReadEntity(LibraryId(Ruler), bFound, Kind, Payload, Created, Error)) return false;
    if (!bFound) return true;

    TSharedPtr<FJsonObject> Root;
    FString Owner, Active, Revision;
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (Kind != FormationKind ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload), Root) || !Root ||
        !Root->TryGetStringField(TEXT("owner_id"), Owner) || Owner != Ruler.ToString() ||
        !Root->TryGetStringField(TEXT("active_id"), Active) || !DecodeId(Active, Out.Active, true) ||
        !Root->TryGetStringField(TEXT("revision"), Revision) || !LexTryParseString(Out.Revision, *Revision) ||
        Out.Revision <= 0 || Revision != LexToString(Out.Revision) ||
        !Root->TryGetArrayField(TEXT("presets"), Rows))
    {
        Error = TEXT("The saved formations could not be opened.");
        return false;
    }
    if (Root->HasField(TEXT("ruler_commands")))
    {
        const TArray<TSharedPtr<FJsonValue>>* Slots = nullptr;
        if (!Root->TryGetArrayField(TEXT("ruler_commands"), Slots))
        {
            Error = TEXT("Saved Ruler Commands could not be opened.");
            return false;
        }
        for (const auto& Value : *Slots)
        {
            FString Id;
            if (!Value || !Value->TryGetString(Id))
            {
                Error = TEXT("A saved Ruler Command has an invalid identity.");
                return false;
            }
            Out.CommandSlots.Add(FOGContentId(MoveTemp(Id)));
        }
        if (!ValidateCommandSlots(Out.CommandSlots, Error)) return false;
    }
    TSet<FOGEntityId> PresetIds;
    for (const auto& Value : *Rows)
    {
        const TSharedPtr<FJsonObject>* Row = nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Slots = nullptr;
        FString Id;
        FOGTurnFormationPreset Preset;
        if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !(*Row)->TryGetStringField(TEXT("id"), Id) || !DecodeId(Id, Preset.Id, false) ||
            PresetIds.Contains(Preset.Id) || !(*Row)->TryGetStringField(TEXT("name"), Preset.Name) ||
            !(*Row)->TryGetArrayField(TEXT("slots"), Slots))
        {
            Error = TEXT("A saved formation could not be opened.");
            return false;
        }
        for (const auto& Slot : *Slots)
        {
            FString Text;
            FOGEntityId Unit;
            if (!Slot || !Slot->TryGetString(Text) || !DecodeId(Text, Unit, true))
            {
                Error = TEXT("A saved formation slot has an invalid participant.");
                return false;
            }
            Preset.Slots.Add(Unit);
        }
        if ((*Row)->HasField(TEXT("leader_id")))
        {
            FString Leader;
            if (!(*Row)->TryGetStringField(TEXT("leader_id"), Leader) || !DecodeId(Leader, Preset.Leader, true))
            {
                Error = TEXT("The formation's Leader identity is invalid.");
                return false;
            }
        }
        if (!Preset.Validate(Error)) return false;
        PresetIds.Add(Preset.Id);
        Out.Presets.Add(MoveTemp(Preset));
    }
    if (Out.Active.IsValid() && !PresetIds.Contains(Out.Active))
    {
        Error = TEXT("The active formation is missing from this Ruler's presets.");
        return false;
    }
    return true;
}

bool IsAdmittedCopy(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGEntityId& Unit,
    bool& bAdmitted, FString& Error)
{
    bAdmitted = Unit == Ruler;
    if (bAdmitted) return true;
    FOGCharacterManifestationRecord Copy;
    bool bFound = false;
    if (!Store.TryReadCharacterManifestation(Unit, bFound, Copy, Error)) return false;
    bAdmitted = bFound && Copy.OwningRulerId == Ruler && Copy.LifecycleState == TEXT("active");
    if (!bAdmitted) return true;

    FOGManifestationManagementMetadataRecord Metadata;
    if (!Store.TryReadManifestationManagementMetadata(Unit, bFound, Metadata, Error)) return false;
    bAdmitted = !bFound || !Metadata.bLocked;
    return true;
}

bool WriteLibrary(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 Created,
    const FOGTurnFormationPresets& Library, FString& Error)
{
    auto Root = MakeShared<FJsonObject>();
    Root->SetStringField(TEXT("owner_id"), Ruler.ToString());
    Root->SetStringField(TEXT("active_id"), Library.Active.IsValid() ? Library.Active.ToString() : FString());
    Root->SetStringField(TEXT("revision"), LexToString(Library.Revision));
    if (!Library.CommandSlots.IsEmpty())
    {
        TArray<TSharedPtr<FJsonValue>> Commands;
        for (const auto& Id : Library.CommandSlots) Commands.Add(MakeShared<FJsonValueString>(Id.ToString()));
        Root->SetArrayField(TEXT("ruler_commands"), MoveTemp(Commands));
    }
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Preset : Library.Presets)
    {
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("id"), Preset.Id.ToString());
        Row->SetStringField(TEXT("name"), Preset.Name);
        if (Preset.Leader.IsValid()) Row->SetStringField(TEXT("leader_id"), Preset.Leader.ToString());
        TArray<TSharedPtr<FJsonValue>> Slots;
        for (const FOGEntityId& Unit : Preset.Slots)
            Slots.Add(MakeShared<FJsonValueString>(Unit.IsValid() ? Unit.ToString() : FString()));
        Row->SetArrayField(TEXT("slots"), MoveTemp(Slots));
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Root->SetArrayField(TEXT("presets"), MoveTemp(Rows));
    FString Payload;
    if (!FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Payload)))
    {
        Error = TEXT("Could not save these formations.");
        return false;
    }
    return Store.UpsertEntity(LibraryId(Ruler), FormationKind, Created, Payload, Error);
}
}

bool FOGTurnFormationPreset::Validate(FString& Error) const
{
    if (Name.TrimStartAndEnd().IsEmpty() || Slots.Num() != FOGTurnTeamState::MaxRosterSize)
    {
        Error = TEXT("Provide a formation name and the complete eighteen-position layout.");
        return false;
    }
    TSet<FOGEntityId> Units;
    for (int32 Lane = 0; Lane < FOGTurnTeamState::MaxLaneCount; ++Lane)
    {
        bool bGap = false;
        for (int32 Depth = 0; Depth < FOGTurnTeamState::MaxLaneSize; ++Depth)
        {
            const auto& Unit = Slots[Lane + Depth * FOGTurnTeamState::MaxLaneCount];
            if (!Unit.IsValid())
            {
                bGap = true;
                continue;
            }
            if (bGap || Units.Contains(Unit))
            {
                Error = TEXT("Each copy needs one position. Fill a lane from its opening position before using reserves.");
                return false;
            }
            Units.Add(Unit);
        }
    }
    if (Leader.IsValid() && !Units.Contains(Leader))
    {
        Error = TEXT("The Leader must occupy a position in this formation.");
        return false;
    }
    if (Units.IsEmpty())
    {
        Error = TEXT("Place at least one character in the formation.");
        return false;
    }
    return true;
}

bool FOGTurnFormationPresets::Read(IOGWorldStore& Store, const FOGEntityId& Ruler,
    FOGTurnFormationPresets& Out, FString& Error)
{
    int64 Created = 0;
    return ReadLibrary(Store, Ruler, Out, Created, Error);
}

bool FOGTurnFormationPresets::Save(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 ExpectedRevision,
    const FOGTurnFormationPreset* Draft, int64 Tick, FOGTurnFormationPresets& Out, FString& Error)
{
    Error.Reset();
    if (Tick < 0 || Store.IsWriteTransactionActive() || (Draft && !Draft->Validate(Error)))
    {
        if (Error.IsEmpty()) Error = TEXT("The current World must be available to save formations.");
        return false;
    }
    if (!Store.BeginTransaction(Error)) return false;
    const auto Rollback = [&]() { FString Ignored; Store.RollbackTransaction(Ignored); return false; };
    FOGTurnFormationPresets Current;
    int64 Created = 0;
    if (!ReadLibrary(Store, Ruler, Current, Created, Error)) return Rollback();
    if (Current.Revision != ExpectedRevision || Current.Revision == MAX_int64)
    {
        Error = TEXT("The saved formations changed. Reopen the editor to load them.");
        return Rollback();
    }
    if (Draft)
    {
        for (const FOGEntityId& Unit : Draft->Slots)
        {
            if (!Unit.IsValid()) continue;
            bool bAdmitted = false;
            if (!IsAdmittedCopy(Store, Ruler, Unit, bAdmitted, Error)) return Rollback();
            if (!bAdmitted)
            {
                Error = TEXT("An assigned character is no longer available in the owned roster.");
                return Rollback();
            }
        }

        if (Draft->Id.IsValid())
        {
            auto* Existing = Current.Presets.FindByPredicate([&](const auto& Preset) { return Preset.Id == Draft->Id; });
            if (!Existing)
            {
                Error = TEXT("The selected formation no longer exists.");
                return Rollback();
            }
            *Existing = *Draft;
            Current.Active = Existing->Id;
        }
        else
        {
            Current.Presets.Add(*Draft);
            Current.Presets.Last().Id = FOGEntityId::NewId();
            Current.Active = Current.Presets.Last().Id;
        }
    }
    else Current.Active = FOGEntityId();

    if (Current.Revision == 0) Created = Tick;
    ++Current.Revision;
    if (!WriteLibrary(Store, Ruler, Created, Current, Error) || !Store.CommitTransaction(Error)) return Rollback();
    Out = MoveTemp(Current);
    return true;
}

bool FOGTurnFormationPresets::SaveCommandSlots(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 ExpectedRevision,
    const TArray<FOGContentId>& Slots, int64 Tick, FOGTurnFormationPresets& Out, FString& Error)
{
    Error.Reset();
    if (!Ruler.IsValid() || Tick < 0 || Store.IsWriteTransactionActive() || !ValidateCommandSlots(Slots, Error))
    {
        if (Error.IsEmpty()) Error = TEXT("The local World must be available to save command preparations.");
        return false;
    }
    if (!Store.BeginTransaction(Error)) return false;
    const auto Rollback = [&]() { FString Ignored; Store.RollbackTransaction(Ignored); return false; };
    FOGTurnFormationPresets Current;
    int64 Created = 0;
    if (!ReadLibrary(Store, Ruler, Current, Created, Error)) return Rollback();
    if (Current.Revision != ExpectedRevision || Current.Revision == MAX_int64)
    {
        Error = TEXT("Saved preparations changed. Reopen them to continue.");
        return Rollback();
    }
    const auto* Library = UOGDefinitionLibrary::Get();
    for (const auto& Id : Slots)
    {
        if (Id.IsEmpty()) continue;
        const auto* Command = Library ? Cast<UOGRulerTurnCommand>(Library->Resolve(UOGRulerTurnCommand::SystemId(), Id)) : nullptr;
        bool bKnown = false;
        if (!Command || !Command->ValidateDefinition(Error) || !Command->IsKnownTo(Store, Ruler, bKnown, Error) || !bKnown)
        {
            if (Error.IsEmpty()) Error = TEXT("An equipped Ruler Command is no longer available.");
            return Rollback();
        }
    }
    Current.CommandSlots = Slots;
    if (Current.Revision == 0) Created = Tick;
    ++Current.Revision;
    if (!WriteLibrary(Store, Ruler, Created, Current, Error) || !Store.CommitTransaction(Error)) return Rollback();
    Out = MoveTemp(Current);
    return true;
}

bool FOGTurnFormationPresets::ApplyToOpening(IOGWorldStore& Store, const FOGEntityId& Ruler,
    FOGTurnBattleState& State, FString& Error)
{
    if (State.ExecutionMode != EOGCombatExecutionMode::Turn || !Ruler.IsValid()) return true;
    FOGTurnFormationPresets Library;
    if (!Read(Store, Ruler, Library, Error)) return false;
    if (!Library.Active.IsValid()) return true;
    const auto* Preset = Library.Presets.FindByPredicate([&](const auto& Row) { return Row.Id == Library.Active; });
    if (!Preset) return true;

    TMap<FOGEntityId, int32> Slots;
    for (int32 Index = 0; Index < Preset->Slots.Num(); ++Index)
        if (Preset->Slots[Index].IsValid()) Slots.Add(Preset->Slots[Index], Index);
    TOptional<int32> TeamId;
    int32 Matched = 0;
    for (const auto& Unit : State.Units)
    {
        if (!Slots.Contains(Unit.UnitEntityId)) continue;
        if ((TeamId.IsSet() && TeamId.GetValue() != Unit.TeamIndex) || Unit.Presence == EOGCombatPresence::Removed)
            return true;
        bool bOwned = false;
        if (!IsAdmittedCopy(Store, Ruler, Unit.UnitEntityId, bOwned, Error)) return false;
        if (!bOwned) return true;
        TeamId = Unit.TeamIndex;
        ++Matched;
    }
    if (!TeamId.IsSet() || Matched != Slots.Num()) return true;
    const int32 ExactTeam = TeamId.GetValue();
    if (State.Units.ContainsByPredicate([&](const auto& Unit)
        { return Unit.TeamIndex == ExactTeam && !Slots.Contains(Unit.UnitEntityId); })) return true;

    FOGTurnTeamState Team;
    Team.TeamIndex = ExactTeam;
    Team.LeaderUnitId = Preset->Leader;
    for (int32 Lane = 0; Lane < FOGTurnTeamState::MaxLaneCount; ++Lane)
    {
        if (!Preset->Slots[Lane].IsValid()) continue;
        auto& Entry = Team.Lanes.AddDefaulted_GetRef();
        Entry.LaneIndex = Lane;
        for (int32 Depth = 0; Depth < FOGTurnTeamState::MaxLaneSize; ++Depth)
        {
            const auto& Unit = Preset->Slots[Lane + Depth * FOGTurnTeamState::MaxLaneCount];
            if (Unit.IsValid()) Entry.OrderedUnitIds.Add(Unit);
        }
    }

    auto* Existing = State.Teams.FindByPredicate([&](const auto& Row) { return Row.TeamIndex == ExactTeam; });
    if (!Existing) return true;
    *Existing = MoveTemp(Team);
    for (auto& Unit : State.Units)
    {
        const int32* Slot = Slots.Find(Unit.UnitEntityId);
        if (!Slot) continue;
        const bool bActive = Unit.IsAlive() && *Slot < FOGTurnTeamState::MaxActiveSize;
        Unit.Presence = !Unit.IsAlive() ? EOGCombatPresence::Defeated :
            bActive ? EOGCombatPresence::Active : EOGCombatPresence::Reserve;
        Unit.OccupiedLaneIndex = bActive ? *Slot : INDEX_NONE;
    }
    return true;
}
