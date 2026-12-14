#include "Combat/OGCanonicalRematch.h"
#include "Combat/OGCombatHistory.h"
#include "Combat/OGCanonicalRecurrenceEvidence.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "World/OGWorldIndividualDefinitions.h"
#include "World/OGSovereigntyService.h"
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
    TSet<FString> Slots;
    for (const auto& Need:Requirements)
    {
        const auto Key=Need.Role.ToString().ToLower()+TEXT(":")+LexToString(Need.RoleOrdinal);
        const auto& Source=Need.SourceRule;
        if (Need.Role.IsNone() || Need.RoleOrdinal<0 || Slots.Contains(Key) ||
            !Need.HistoricalIdentity.IsValid() || !Need.HistoricalVersion.IsValid() ||
            !Source.Id.IsValid() || Source.MinimumVersion<1 ||
            (Need.Use!=EOGRecurrenceUse::OncePerOccurrence && Need.Use!=EOGRecurrenceUse::WhileEligible))
        { Error=TEXT("Recurrence terms need unique historical role slots and an explicit occurrence-use law."); return false; }
        Slots.Add(Key);
        if (Need.Mechanism==EOGRecurrenceSource::GeneratedIndividual)
        {
            if (Source.System!=UOGWorldIndividualOriginDefinition::SystemId() || Need.OriginOrdinal<0 ||
                !Need.GeneratedIdentity.IsValid() || !Need.GeneratedVersion.IsValid())
            { Error=TEXT("A reconstruction needs its actual origin operand and exact published participant."); return false; }
        }
        else if (Need.Mechanism!=EOGRecurrenceSource::Regression ||
            Source.System!=UOGIndividualLifecycleRuleDefinition::SystemId() || Need.OriginOrdinal!=INDEX_NONE ||
            !Need.GeneratedIdentity.IsEmpty() || !Need.GeneratedVersion.IsEmpty())
        { Error=TEXT("A temporal recurrence needs the continuing individual's own Regression law."); return false; }
    }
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
    Out={};
    FOGCanonicalReadStamp Begin,End;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Begin) ||
        !Prepare(History,Ruler,Tick,Out,Encounter,Participants,Error,Host) ||
        !Store.TryGetCanonicalReadStamp(End) || Begin!=End)
    { Out={}; if (Error.IsEmpty()) Error=TEXT("Reopen the original battle after the current World action."); return false; }
    return true;
}
bool FOGCanonicalRematchService::Prepare(const FOGEntityId& History,const FOGEntityId& Ruler,int64 Tick,
    FOGCanonicalRematchPreview& Out,const UOGNativeEncounterDefinition*& Encounter,
    TArray<FOGResolvedEncounterParticipant>& Participants,FString& Error,FOGOptionalPackageHost* Host,
    FOGRecurrenceAdmission* Admission) const
{
    Out={}; Out.HistoricalBattleId=History; Encounter=nullptr; Participants.Reset(); Error.Reset();
    if (!IsInGameThread() || Tick<0 || !History.IsValid() || !Ruler.IsValid() || !Store.IsOpen())
    { Error=TEXT("Canonical rematch review requires a valid World, owner and completed battle."); return false; }
    FOGCombatHistoryView Previous; TSharedPtr<FJsonObject> Archive;
    if (!FOGCombatHistoryService(Store).LoadArchive(History,Ruler,Archive,Previous,Error)) return false;
    const auto Unavailable=[&](const TCHAR* Why){Out.UnavailableReason=Why; Out.bAvailable=false; return true;};
    if (!Previous.bCompleted || Previous.EndedWorldTick>Tick)
        return Unavailable(TEXT("The original encounter has not concluded in this World."));
    auto* Library=UOGDefinitionLibrary::Get();
    Encounter=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),Previous.EncounterId)):nullptr;
    if (!Encounter || !Encounter->CanonicalRematch.Id.IsValid()) return Unavailable(TEXT("This encounter cannot currently be repeated."));
    auto* Rule=Cast<UOGCanonicalRematchDefinition>(Library->Resolve(UOGCanonicalRematchDefinition::SystemId(),Encounter->CanonicalRematch.Id));
    if (!Rule || !Rule->ValidateDefinition(Error) || !Encounter->ValidateDefinition(Error) ||
        !Rule->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error)) return false;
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
    if (Initial.BattleId!=History || Initial.EncounterDefinitionId!=Previous.EncounterId ||
        Initial.Units.IsEmpty() || Initial.ExecutionMode!=Encounter->Mode)
        return Unavailable(TEXT("This recorded opening does not match the currently admitted encounter."));
    FOGRecurrenceAdmission Proof; FString Missing;
    if (!OGCanonicalRecurrence::Resolve(Store,*Rule,Previous,Initial,Tick,Host,Proof,Missing,Error)) return false;
    if (!Missing.IsEmpty()) return Unavailable(*Missing);
    Proof.Source=Provenance; Proof.EncounterSource=EncounterSource;
    Out.ParticipantCount=Initial.Units.Num();
    auto Quote=MakeShared<FJsonObject>(); Quote->SetStringField(TEXT("history_id"),History.ToString());
    Quote->SetStringField(TEXT("completion_id"),Previous.CompletionReceipt.ToString()); Quote->SetStringField(TEXT("ruler_id"),Ruler.ToString());
    Quote->SetStringField(TEXT("encounter_id"),Encounter->DefinitionId.ToString()); Quote->SetObjectField(TEXT("source"),Provenance);
    Quote->SetObjectField(TEXT("encounter_source"),EncounterSource);
    Quote->SetStringField(TEXT("eligibility"),Rule->EligibilityJson); TArray<TSharedPtr<FJsonValue>> Members,Costs;
    FOGStrategicRuleContext Context; Context.ActorId=Ruler; Context.SubjectId=Ruler; Context.WorldTick=Tick; Context.PackageHost=Host;
    Context.Facts=MakeShared<FJsonObject>(); Context.Evidence=MakeShared<FJsonObject>();
    bool Found=false; FOGWorldEvent Completion; TSharedPtr<FJsonObject> CompletionPayload;
    if (!Store.TryReadWorldEvent(Previous.CompletionReceipt,Found,Completion,Error) || !Found ||
        Completion.EventId!=Previous.CompletionReceipt || Completion.PrimaryEntity!=Ruler ||
        Completion.WorldTick!=Previous.EndedWorldTick || !Completion.RelatedEntities.Contains(History) ||
        !OGSovereigntyJson::Read(Completion.PayloadJson,CompletionPayload,Error)) return false;
    Context.Facts->SetObjectField(TEXT("source_outcome"),CompletionPayload);
    Context.Bindings.Add(TEXT("historical_battle"),History);
    Context.Bindings.Add(TEXT("historical_completion"),Completion.EventId);
    TArray<TSharedPtr<FJsonValue>> Links;
    for (int32 Index=0;Index<Initial.Units.Num();++Index)
    {
        const auto& Old=Initial.Units[Index]; auto& Link=Proof.Members[Index];
        const auto* Plan=Encounter->Roles.FindByPredicate([&](const auto& Role){return Role.Role==Link.Role;});
        if (!Plan || Plan->TeamIndex!=Old.TeamIndex)
            return Unavailable(TEXT("The current encounter no longer preserves the recorded participant roles."));
        const auto& Id=Link.Actual;
        const bool Generated=Link.Requirement && Link.Requirement->Mechanism==EOGRecurrenceSource::GeneratedIndividual;
        if (Generated) ++Out.ReconstructedParticipants;
        else if (Link.Requirement) ++Out.RegressedParticipants;
        if (Link.Consumption.IsValid()) ++Out.SingleUseOccurrences;
        FOGWorldIndividualView Current;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(Id,Tick,Current,Error)) return false;
        if (!Current.bAvailable) return Unavailable(TEXT("A required participant needs a real recovery or another legitimate World mechanism."));
        const bool PreviouslyOwned=Previous.OriginalTeam.Contains(Old.UnitEntityId);
        if (Id==Ruler) Context.LocationId=Current.LocationId;
        else if (!PreviouslyOwned && !Context.TargetId.IsValid()) Context.TargetId=Id;
        Context.Bindings.Add(FName(*(TEXT("participant_")+LexToString(Index))),Id);
        Context.Bindings.Add(FName(*(TEXT("original_participant_")+LexToString(Index))),Old.UnitEntityId);
        if (Link.Occurrence.IsValid()) Context.Bindings.Add(FName(*(TEXT("occurrence_")+LexToString(Index))),Link.Occurrence);
        FOGCharacterManifestationRecord Copy; FOGContentId Identity,Version;
        bool Controlled=Id==Ruler;
        if (!Store.TryReadCharacterManifestation(Id,Found,Copy,Error)) return false;
        if (Found)
        {
            if (!FOGSovereigntyService(Store).CanCommandManifestation(Ruler,Id,Tick,NAME_None,Controlled,Error)) return false;
            Identity=Copy.IdentityId; Version=Copy.ActiveVersionId;
        }
        else
        {
            if (!Controlled && !FOGCharacterWorldStateService(Store).CanCommandIndividual(Ruler,Id,Tick,NAME_None,Controlled,Error)) return false;
            TSharedPtr<FJsonObject> State; FString IdentityText,VersionText;
            if (!OGSovereigntyJson::Read(Current.StateJson,State,Error)) return false;
            auto IdentityField=Encounter->CanonicalIdentityField,VersionField=Encounter->CanonicalVersionField;
            const auto Hint=Generated?Link.Requirement->GeneratedVersion:Old.SkillSet.CurrentForm;
            const auto* PriorKit=Cast<UOGCharacterGameplayDefinition>(Library->Resolve(TEXT("character"),Hint));
            if (Id!=Ruler && PriorKit && PriorKit->TurnPolicy.Id.IsValid())
            {
                const auto& Ref=PriorKit->TurnPolicy;
                const auto* Policy=Cast<UOGNativeTurnPolicy>(Library->Resolve(Ref.System,Ref.Id));
                if (!Policy || !Policy->Validate(Error)) return false;
                IdentityField=Policy->CanonicalIdentityField; VersionField=Policy->CanonicalVersionField;
            }
            if (!State->TryGetStringField(IdentityField.ToString(),IdentityText) ||
                !State->TryGetStringField(VersionField.ToString(),VersionText))
                return Unavailable(TEXT("A required participant's current form is not available for this encounter."));
            Identity=FOGContentId(IdentityText); Version=FOGContentId(VersionText);
        }
        if (Controlled!=PreviouslyOwned)
            return Unavailable(TEXT("Authority over the original sides changed. A rematch cannot transfer control."));
        if (Generated?(Identity!=Link.Requirement->GeneratedIdentity || Version!=Link.Requirement->GeneratedVersion):Identity!=Old.IdentityId)
            return Unavailable(TEXT("A participant no longer has the Identity or form required for this encounter."));
        Link.CurrentLife=Current.LifeId; Link.Identity=Identity; Link.Version=Version;
        auto* Kit=Cast<UOGCharacterGameplayDefinition>(Library->Resolve(TEXT("character"),Version));
        if (!Kit || Kit->IdentityId!=Identity || Kit->DefinitionId!=Version || !Kit->ValidateDefinition(Error) ||
            Kit->EncounterBaseStats.MaxHp.GetSign()<=0 || Kit->EncounterActionDelay<1)
        { if (Error.IsEmpty()) Error=TEXT("The required participant's current gameplay definition is unavailable."); return false; }
        TSharedPtr<FJsonObject> KitSource;
        if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Kit,Host,KitSource,Error)) return false;
        FOGResolvedEncounterParticipant Member; Member.Role=Link.Role;
        Member.Unit.UnitEntityId=Id; Member.Unit.IdentityId=Identity; Member.Unit.SkillSet=Kit->Skills;
        Member.Unit.Stats=Kit->EncounterBaseStats; Member.Unit.CurrentHp=Kit->EncounterBaseStats.MaxHp;
        Member.Unit.DefaultActionDelay=Kit->EncounterActionDelay; Member.OpeningActionValue=Old.NextActionValue;
        Member.bWorldActive=Old.Presence==EOGCombatPresence::Active;
        bool HasFormation=false;
        for (const auto& Team:Initial.Teams) if (Team.TeamIndex==Old.TeamIndex)
        {
            Member.bTeamLeader=Team.LeaderUnitId==Old.UnitEntityId;
            for (const auto& Lane:Team.Lanes)
            {
                const int32 Depth=Lane.OrderedUnitIds.IndexOfByKey(Old.UnitEntityId); if (Depth==INDEX_NONE) continue;
                if (HasFormation || Lane.LaneIndex<0 || Lane.LaneIndex>=FOGTurnTeamState::MaxActiveSize ||
                    Depth>=FOGTurnTeamState::MaxRosterSize/FOGTurnTeamState::MaxActiveSize)
                { Error=TEXT("The original formation no longer identifies an exact lane."); return false; }
                Member.FormationIndex=Depth*FOGTurnTeamState::MaxActiveSize+Lane.LaneIndex; HasFormation=true;
            }
        }
        if (Initial.ExecutionMode==EOGCombatExecutionMode::Turn && !HasFormation)
            return Unavailable(TEXT("The historical opening did not retain the required formation."));
        Participants.Add(MoveTemp(Member)); auto Row=OGCanonicalRecurrence::MemberEvidence(Link);
        Links.Add(MakeShared<FJsonValueObject>(OGCanonicalRecurrence::MemberEvidence(Link)));
        Row->SetStringField(TEXT("location_id"),Current.LocationId.ToString());
        Row->SetStringField(TEXT("current_state"),Current.StateJson); Row->SetStringField(TEXT("current_life"),Current.LifecycleJson);
        Row->SetObjectField(TEXT("kit_source"),KitSource); Row->SetBoolField(TEXT("controlled"),Controlled);
        FOGStoredCombatVitality Vitality;
        if (!FOGCombatVitalityService(Store).Read(Id,Found,Vitality,Error)) return false;
        if (Found)
        {
            if (Vitality.EntityId!=Id || Vitality.WorldTick>Tick || Vitality.CurrentHp.GetSign()<=0)
                return Unavailable(TEXT("A required participant's vitality is not ready for a real encounter."));
            Row->SetStringField(TEXT("vitality_receipt"),Vitality.ReceiptId.ToString());
            Row->SetStringField(TEXT("hp_exact"),Vitality.CurrentHp.ToExactString());
            Row->SetStringField(TEXT("maximum_hp_exact"),Vitality.MaximumHpAtCommit.ToExactString());
        }
        Members.Add(MakeShared<FJsonValueObject>(Row));
    }
    Context.Facts->SetArrayField(TEXT("recurrence_participants"),Links);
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
        if (!Found) Balance=0;
        Out.CurrentBalances.Add(Balance);
        if (Balance<Cost.Amount) return Unavailable(TEXT("You do not have the entry resources required by this encounter."));
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource"),Cost.ResourceId.ToString());
        PutInteger(Row,TEXT("amount"),Cost.Amount); PutInteger(Row,TEXT("balance"),Balance); Costs.Add(MakeShared<FJsonValueObject>(Row));
    }
    Quote->SetStringField(TEXT("location_id"),Context.LocationId.ToString());
    Quote->SetStringField(TEXT("territory_id"),Context.TerritoryId.ToString());
    Quote->SetArrayField(TEXT("participants"),Members); Quote->SetArrayField(TEXT("costs"),Costs);
    FTCHARToUTF8 Text(*Write(Quote)); FSHAHash Digest; FSHA1::HashBuffer(Text.Get(),Text.Length(),Digest.Hash);
    Out.ConfirmationToken=Digest.ToString(); Out.bAvailable=true;
    if (Admission) { Proof.Evidence=Context.Evidence; *Admission=MoveTemp(Proof); }
    return true;
}
bool FOGCanonicalRematchService::Admit(const FOGEntityId& History,const FString& Confirmation,const FOGEntityId& Ruler,
    const FOGTurnBattleState& ActualOpening,int64 Tick,FString& Error,FOGOptionalPackageHost* Host)
{
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Canonical recurrence admission requires the actual encounter opening transaction."); return false; }
    FOGCanonicalRematchPreview Quote; const UOGNativeEncounterDefinition* Encounter=nullptr; TArray<FOGResolvedEncounterParticipant> Participants;
    FOGRecurrenceAdmission Proof;
    if (!Prepare(History,Ruler,Tick,Quote,Encounter,Participants,Error,Host,&Proof)) return false;
    const auto Battle=ActualOpening.BattleId,Admission=OGCanonicalRecurrence::AdmissionId(Battle);
    const auto Opening=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle);
    if (!Quote.bAvailable || Confirmation.IsEmpty() || !Quote.ConfirmationToken.Equals(Confirmation,ESearchCase::CaseSensitive) ||
        !Encounter || !Battle.IsValid() || Battle==History || ActualOpening.EncounterDefinitionId!=Encounter->DefinitionId ||
        ActualOpening.ExecutionMode!=Encounter->Mode || Participants.Num()!=ActualOpening.Units.Num() ||
        Proof.Members.Num()!=ActualOpening.ParticipantRoles.Num())
    { Error=TEXT("The real rematch situation changed. Review its current participants and entry terms again."); return false; }
    bool Exists=false; FOGWorldEvent Prior;
    if (!Store.TryReadWorldEvent(Admission,Exists,Prior,Error) || Exists || !Store.TryReadWorldEvent(Opening,Exists,Prior,Error) || Exists)
    { if (Error.IsEmpty()) Error=TEXT("This encounter opening has already been admitted."); return false; }
    TArray<TSharedPtr<FJsonValue>> Rows; TArray<FOGEntityId> Related={Battle,History,Opening,Proof.HistoricalCompletion};
    for (const auto& Link:Proof.Members)
    {
        if (ActualOpening.ParticipantRoles.FindRef(Link.Actual)!=Link.Role ||
            !ActualOpening.Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Link.Actual &&
                Unit.IdentityId==Link.Identity && Unit.SkillSet.CurrentForm==Link.Version && Unit.TeamIndex==Link.Team;}))
        { Error=TEXT("The recurrence cannot substitute another individual, role, side or Version."); return false; }
        Related.AddUnique(Link.Actual); Related.AddUnique(Link.Original);
        if (Link.Occurrence.IsValid()) Related.AddUnique(Link.Occurrence);
        if (Link.Consumption.IsValid()) Related.AddUnique(Link.Consumption);
        Rows.Add(MakeShared<FJsonValueObject>(OGCanonicalRecurrence::MemberEvidence(Link)));
    }
    // The opening owns rollback of debit, occurrence consumption, registration,
    // current life projection, history capture and all scripted consequences.
    if (!Spend(Store,Ruler,Quote.Costs,Tick,Error)) return false;
    for (const auto& Link:Proof.Members)
        if (!OGCanonicalRecurrence::Consume(Store,Link,Ruler,Battle,History,Tick,Error)) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("battle_id"),Battle.ToString());
    Payload->SetStringField(TEXT("schema"),TEXT("noworld.canonical_recurrence.v2"));
    Payload->SetStringField(TEXT("opening_id"),Opening.ToString());
    Payload->SetStringField(TEXT("historical_completion_id"),Proof.HistoricalCompletion.ToString());
    Payload->SetStringField(TEXT("historical_battle_id"),History.ToString());
    Payload->SetStringField(TEXT("encounter_id"),Encounter->DefinitionId.ToString());
    Payload->SetStringField(TEXT("rule_id"),Encounter->CanonicalRematch.Id.ToString());
    Payload->SetStringField(TEXT("confirmation"),Confirmation); Payload->SetBoolField(TEXT("canonical"),true);
    Payload->SetArrayField(TEXT("participants"),Rows);
    TArray<TSharedPtr<FJsonValue>> Paid;
    for (int32 Index=0;Index<Quote.Costs.Num();++Index)
    {
        const auto& Cost=Quote.Costs[Index]; const int64 Before=Quote.CurrentBalances[Index];
        bool Found=false; int64 After=0;
        if (!Store.TryReadResourceBalance(Ruler,Cost.ResourceId,Found,After,Error,Tick) ||
            (!Found && Cost.Amount!=0) || After!=Before-Cost.Amount)
        { if (Error.IsEmpty()) Error=TEXT("The recurrence debit differs from the reviewed price."); return false; }
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource_id"),Cost.ResourceId.ToString());
        PutInteger(Row,TEXT("amount"),Cost.Amount); PutInteger(Row,TEXT("balance_before"),Before); PutInteger(Row,TEXT("balance_after"),After);
        Paid.Add(MakeShared<FJsonValueObject>(Row));
    }
    Payload->SetArrayField(TEXT("consumed_resources"),Paid);
    Payload->SetObjectField(TEXT("definition_provenance"),Proof.Source);
    Payload->SetObjectField(TEXT("encounter_source"),Proof.EncounterSource);
    Payload->SetObjectField(TEXT("eligibility_evidence"),Proof.Evidence);
    return Emit(Store,Admission,TEXT("combat.canonical_rematch_admitted"),Ruler,Tick,Payload,Related,Error);
}
