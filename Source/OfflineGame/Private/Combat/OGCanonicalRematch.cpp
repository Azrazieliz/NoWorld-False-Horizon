#include "Combat/OGCanonicalRematch.h"
#include "Combat/OGCombatHistory.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCombatActionJournal.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSovereigntyJson.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

using namespace OGSovereigntyJson;

bool UOGCanonicalRematchDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || DisplayName.IsEmpty() ||
        !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("A canonical recurrence requires an explicit sourced law."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto& Cost:Costs)
    { if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Seen.Contains(Cost.ResourceId))
        { Error=TEXT("Canonical rematch costs must be exact, nonnegative and distinct."); return false; } Seen.Add(Cost.ResourceId); }
    return true;
}
bool FOGCanonicalRematchService::Preview(const FOGEntityId& History,const FOGEntityId& Ruler,int64 Tick,
    FOGCanonicalRematchPreview& Out,FString& Error,FOGOptionalPackageHost* Host) const
{
    const UOGNativeEncounterDefinition* Encounter=nullptr; TArray<FOGResolvedEncounterParticipant> Participants;
    return Prepare(History,Ruler,Tick,Out,Encounter,Participants,Error,Host);
}
bool FOGCanonicalRematchService::Prepare(const FOGEntityId& History,const FOGEntityId& Ruler,int64 Tick,
    FOGCanonicalRematchPreview& Out,const UOGNativeEncounterDefinition*& Encounter,
    TArray<FOGResolvedEncounterParticipant>& Participants,FString& Error,FOGOptionalPackageHost* Host) const
{
    Out={}; Out.HistoricalBattleId=History; Encounter=nullptr; Participants.Reset();
    FOGCombatHistoryView Previous; TSharedPtr<FJsonObject> Archive;
    if (!FOGCombatHistoryService(Store).LoadArchive(History,Ruler,Archive,Previous,Error)) return false;
    const auto Unavailable=[&](const TCHAR* Why){Out.UnavailableReason=Why; Out.bAvailable=false; return true;};
    if (!Previous.bCompleted) return Unavailable(TEXT("The original encounter has not concluded."));
    auto* Library=UOGDefinitionLibrary::Get();
    Encounter=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),Previous.EncounterId)):nullptr;
    if (!Encounter || !Encounter->CanonicalRematch.Id.IsValid()) return Unavailable(TEXT("This encounter cannot currently be repeated."));
    auto* Rule=Cast<UOGCanonicalRematchDefinition>(Library->Resolve(UOGCanonicalRematchDefinition::SystemId(),Encounter->CanonicalRematch.Id));
    if (!Rule || !Rule->ValidateDefinition(Error) || !Encounter->ValidateDefinition(Error)) return false;
    Out.EncounterId=Encounter->DefinitionId; Out.DisplayName=Rule->DisplayName; Out.Costs=Rule->Costs;
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    TSharedPtr<FJsonObject> EncounterSource;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Encounter,Host,EncounterSource,Error)) return false;
    FString InitialText; TArray<uint8> Bytes;
    if (!Archive->TryGetStringField(TEXT("initial_state_base64"),InitialText) || !FBase64::Decode(InitialText,Bytes)) return false;
    FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Reader(Memory,false);
    FOGTurnBattleState Initial; FOGTurnBattleState::StaticStruct()->SerializeItem(Reader,&Initial,nullptr);
    if (Reader.IsError() || Memory.Tell()!=Memory.TotalSize()) { Error=TEXT("The original encounter's participant roles are unreadable."); return false; }
    if (Initial.ParticipantRoles.Num()!=Initial.Units.Num()) return Unavailable(TEXT("This older encounter cannot be repeated from its history. Return to its location to seek another meeting."));
    auto Quote=MakeShared<FJsonObject>(); Quote->SetStringField(TEXT("history_id"),History.ToString());
    Quote->SetStringField(TEXT("completion_id"),Previous.CompletionReceipt.ToString()); Quote->SetStringField(TEXT("ruler_id"),Ruler.ToString());
    Quote->SetStringField(TEXT("encounter_id"),Encounter->DefinitionId.ToString()); Quote->SetObjectField(TEXT("source"),Provenance);
    Quote->SetObjectField(TEXT("encounter_source"),EncounterSource);
    Quote->SetStringField(TEXT("eligibility"),Rule->EligibilityJson); TArray<TSharedPtr<FJsonValue>> Members,Costs;
    FOGStrategicRuleContext Context; Context.ActorId=Ruler; Context.SubjectId=Ruler; Context.WorldTick=Tick; Context.PackageHost=Host;
    Context.Facts=MakeShared<FJsonObject>(); Context.Evidence=MakeShared<FJsonObject>();
    bool Found=false; FOGWorldEvent Completion; TSharedPtr<FJsonObject> CompletionPayload;
    if (!Store.TryReadWorldEvent(Previous.CompletionReceipt,Found,Completion,Error) || !Found ||
        !OGSovereigntyJson::Read(Completion.PayloadJson,CompletionPayload,Error)) return false;
    Context.Facts->SetObjectField(TEXT("source_outcome"),CompletionPayload);
    for (int32 Index=0;Index<Initial.Units.Num();++Index)
    {
        const auto& Old=Initial.Units[Index]; FOGWorldIndividualView Current;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(Old.UnitEntityId,Tick,Current,Error)) return false;
        if (!Current.bAvailable) return Unavailable(TEXT("An original participant is currently dead, defeated, captured, missing or otherwise unavailable. Recurrence requires an actual recovery or other legitimate World mechanism."));
        if (Old.UnitEntityId==Ruler) Context.LocationId=Current.LocationId;
        else if (!Previous.OriginalTeam.Contains(Old.UnitEntityId) && !Context.TargetId.IsValid()) Context.TargetId=Old.UnitEntityId;
        Context.Bindings.Add(FName(*(TEXT("participant_")+LexToString(Index))),Old.UnitEntityId);
        FOGCharacterManifestationRecord Copy; FOGContentId Identity,Version;
        if (!Store.TryReadCharacterManifestation(Old.UnitEntityId,Found,Copy,Error)) return false;
        if (Found) { Identity=Copy.IdentityId; Version=Copy.ActiveVersionId; }
        else
        {
            TSharedPtr<FJsonObject> State; FString IdentityText,VersionText;
            if (!OGSovereigntyJson::Read(Current.StateJson,State,Error) ||
                !State->TryGetStringField(Encounter->CanonicalIdentityField.ToString(),IdentityText) ||
                !State->TryGetStringField(Encounter->CanonicalVersionField.ToString(),VersionText))
                return Unavailable(TEXT("An original participant's current form is unavailable for this encounter."));
            Identity=FOGContentId(IdentityText); Version=FOGContentId(VersionText);
        }
        if (Identity!=Old.IdentityId) return Unavailable(TEXT("An original individual no longer has the same continuing combat Identity."));
        const auto* Kit=UOGCharacterGameplayDefinition::Find(Identity,Version,Error); if (!Kit) return false;
        FOGResolvedEncounterParticipant Member; Member.Role=Initial.ParticipantRoles.FindChecked(Old.UnitEntityId);
        Member.Unit.UnitEntityId=Old.UnitEntityId; Member.Unit.IdentityId=Identity; Member.Unit.SkillSet=Kit->Skills;
        Member.Unit.Stats=Kit->EncounterBaseStats; Member.Unit.CurrentHp=Kit->EncounterBaseStats.MaxHp;
        Member.Unit.DefaultActionDelay=Kit->EncounterActionDelay; Member.OpeningActionValue=Old.NextActionValue;
        Member.bWorldActive=Old.Presence==EOGCombatPresence::Active;
        for (const auto& Team:Initial.Teams) if (Team.TeamIndex==Old.TeamIndex)
        {
            Member.bTeamLeader=Team.LeaderUnitId==Old.UnitEntityId;
            for (const auto& Lane:Team.Lanes)
            { const int32 Depth=Lane.OrderedUnitIds.IndexOfByKey(Old.UnitEntityId); if (Depth!=INDEX_NONE) Member.FormationIndex=Depth*FOGTurnTeamState::MaxActiveSize+Lane.LaneIndex; }
        }
        Participants.Add(MoveTemp(Member)); auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("entity_id"),Old.UnitEntityId.ToString());
        Row->SetStringField(TEXT("version_id"),Version.ToString()); Row->SetStringField(TEXT("current_state"),Current.StateJson);
        Row->SetStringField(TEXT("current_life"),Current.LifecycleJson); Members.Add(MakeShared<FJsonValueObject>(Row));
    }
    if (!Context.LocationId.IsValid())
    { FOGWorldPresenceRecord Presence; if (!Store.TryReadWorldPresence(Ruler,Found,Presence,Error)) return false; if (Found) Context.LocationId=Presence.LocationId; }
    if (Context.LocationId.IsValid())
    { FOGLocationRecord Location; if (!Store.TryReadLocation(Context.LocationId,Found,Location,Error)) return false; if (Found) Context.TerritoryId=Location.TerritoryId; }
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->EligibilityJson,Context,Eligible,Error)) return false;
    if (!Eligible) return Unavailable(TEXT("The encounter's conditions do not currently permit another meeting."));
    for (const auto& Cost:Rule->Costs)
    {
        int64 Balance=0; if (!Store.TryReadResourceBalance(Ruler,Cost.ResourceId,Found,Balance,Error,Tick)) return false;
        if (Balance<Cost.Amount) return Unavailable(TEXT("You do not have the entry resources required by this encounter."));
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource"),Cost.ResourceId.ToString());
        PutInteger(Row,TEXT("amount"),Cost.Amount); PutInteger(Row,TEXT("balance"),Balance); Costs.Add(MakeShared<FJsonValueObject>(Row));
    }
    Quote->SetArrayField(TEXT("participants"),Members); Quote->SetArrayField(TEXT("costs"),Costs);
    FTCHARToUTF8 Text(*Write(Quote)); FSHAHash Digest; FSHA1::HashBuffer(Text.Get(),Text.Length(),Digest.Hash);
    Out.ConfirmationToken=Digest.ToString(); Out.bAvailable=true; return true;
}
bool FOGCanonicalRematchService::Admit(const FOGEntityId& History,const FString& Confirmation,const FOGEntityId& Ruler,
    const FOGTurnBattleState& ActualOpening,int64 Tick,FString& Error,FOGOptionalPackageHost* Host)
{
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Canonical recurrence admission requires the actual encounter opening transaction."); return false; }
    FOGCanonicalRematchPreview Quote; const UOGNativeEncounterDefinition* Encounter=nullptr; TArray<FOGResolvedEncounterParticipant> Participants;
    if (!Prepare(History,Ruler,Tick,Quote,Encounter,Participants,Error,Host)) return false;
    if (!Quote.bAvailable || Quote.ConfirmationToken!=Confirmation || !Encounter || ActualOpening.EncounterDefinitionId!=Encounter->DefinitionId ||
        Participants.Num()!=ActualOpening.Units.Num())
    { Error=TEXT("The real rematch situation changed. Review its current participants and entry terms again."); return false; }
    for (const auto& Participant:Participants)
        if (!ActualOpening.Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Participant.Unit.UnitEntityId &&
            Unit.IdentityId==Participant.Unit.IdentityId && Unit.SkillSet.CurrentForm==Participant.Unit.SkillSet.CurrentForm;}))
        { Error=TEXT("Canonical recurrence cannot substitute another individual or Version."); return false; }
    if (!Spend(Store,Ruler,Quote.Costs,Tick,Error)) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("battle_id"),ActualOpening.BattleId.ToString());
    Payload->SetStringField(TEXT("historical_battle_id"),History.ToString()); Payload->SetStringField(TEXT("rule_id"),Encounter->CanonicalRematch.Id.ToString());
    Payload->SetStringField(TEXT("confirmation"),Confirmation); Payload->SetBoolField(TEXT("canonical"),true);
    TArray<TSharedPtr<FJsonValue>> Paid;
    for (const auto& Cost:Quote.Costs)
    { auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource_id"),Cost.ResourceId.ToString()); PutInteger(Row,TEXT("amount"),Cost.Amount); Paid.Add(MakeShared<FJsonValueObject>(Row)); }
    Payload->SetArrayField(TEXT("consumed_resources"),Paid);
    auto* Library=UOGDefinitionLibrary::Get(); auto* Rule=Library?Cast<UOGCanonicalRematchDefinition>(Library->Resolve(
        UOGCanonicalRematchDefinition::SystemId(),Encounter->CanonicalRematch.Id)):nullptr;
    TSharedPtr<FJsonObject> Provenance;
    if (!Rule || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
    return Emit(Store,StableId(TEXT("canonical_rematch_admission"),ActualOpening.BattleId.ToString()),TEXT("combat.canonical_rematch_admitted"),Ruler,Tick,
        Payload,{ActualOpening.BattleId,History,FOGCombatActionJournal::EncounterOpeningReceiptId(ActualOpening.BattleId)},Error);
}
