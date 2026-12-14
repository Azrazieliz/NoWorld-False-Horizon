#include "Progression/OGGrandCompetition.h"
#include "Progression/OGClassRecognitionService.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCombatActionJournal.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

namespace
{
const FName CompetitionKind=TEXT("grand_competition");
FOGEntityId Key(const FOGEntityId& Battle) { return StableId(TEXT("grand_competition"),Battle.ToString()); }
FString RuleWitness(const UOGGrandCompetitionDefinition& Rule)
{
    FString Text=Rule.ClassId.ToString()+TEXT("|")+Rule.OriginalSourceReference+TEXT("|")+Rule.EligibilityJson+TEXT("|")+Rule.MandateStateJson;
    for (const int32 Team:Rule.ContenderTeams) Text+=TEXT("|")+LexToString(Team);
    return Text+TEXT("|")+(Rule.bAllowVacantSeat?TEXT("vacant"):TEXT("occupied"))+TEXT("|")+
        (Rule.bRequireIncumbentContender?TEXT("incumbent"):TEXT("eligible"));
}
FString SeatWitness(bool Found,const FOGGrandClassSeatRecord& Seat)
{
    if (!Found) return TEXT("vacant");
    return Seat.BearerEntityId.ToString()+TEXT("|")+LexToString(Seat.AppointedWorldTick)+TEXT("|")+
        Seat.SeatState.ToString()+TEXT("|")+Seat.MandateStateJson;
}
TSharedPtr<FJsonObject> SeatEvidence(bool Found,const FOGGrandClassSeatRecord& Seat)
{
    auto Proof=MakeShared<FJsonObject>(); Proof->SetBoolField(TEXT("occupied"),Found);
    if (Found)
    {
        Proof->SetStringField(TEXT("class_id"),Seat.ClassId.ToString()); Proof->SetStringField(TEXT("bearer_id"),Seat.BearerEntityId.ToString());
        PutInteger(Proof,TEXT("appointed_world_tick"),Seat.AppointedWorldTick);
        Proof->SetStringField(TEXT("seat_state"),Seat.SeatState.ToString()); Proof->SetStringField(TEXT("mandate_json"),Seat.MandateStateJson);
    }
    return Proof;
}
bool Decode(const TSharedPtr<FJsonObject>& O,FOGGrandCompetitionView& V,FString& Error)
{
    V={}; FString Text; const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Id(O,TEXT("battle_id"),V.BattleId) || !Id(O,TEXT("previous_bearer"),V.PreviousBearer,false) ||
        !Id(O,TEXT("winner"),V.Winner,false) || !Id(O,TEXT("completion_receipt"),V.CompletionReceipt,false) ||
        !Integer(O,TEXT("updated_tick"),V.UpdatedWorldTick) || V.UpdatedWorldTick<0 ||
        !O->TryGetStringField(TEXT("rule_id"),Text)) return false;
    V.RuleId=FOGContentId(Text);
    if (!O->TryGetStringField(TEXT("class_id"),Text)) return false; V.ClassId=FOGContentId(Text);
    if (!O->TryGetStringField(TEXT("state"),Text)) return false; V.State=FName(*Text);
    if (!V.RuleId.IsValid() || !V.ClassId.IsValid() || !O->TryGetArrayField(TEXT("contenders"),Rows) || !Rows) return false;
    TSet<FOGEntityId> Seen;
    for (const auto& Row:*Rows)
    {
        const auto Entry=Row && Row->Type==EJson::Object?Row->AsObject():TSharedPtr<FJsonObject>(); FOGEntityId Candidate;
        if (!Entry || !Id(Entry,TEXT("entity_id"),Candidate) || Seen.Contains(Candidate))
        { Error=TEXT("The competition has an invalid retained contender."); return false; }
        Seen.Add(Candidate); V.Contenders.Add(Candidate);
    }
    const bool Completed=V.State==TEXT("appointed") || V.State==TEXT("incumbent_retained") ||
        V.State==TEXT("no_qualified_winner") || V.State==TEXT("superseded");
    if (V.Contenders.Num()<2 || (!Completed && V.State!=TEXT("active")) || Completed!=V.CompletionReceipt.IsValid() ||
        ((V.State==TEXT("appointed") || V.State==TEXT("incumbent_retained"))!=V.Winner.IsValid()) ||
        (V.Winner.IsValid() && !V.Contenders.Contains(V.Winner)))
    { Error=TEXT("The competition result does not match its retained qualified contenders and completion."); return false; }
    return true;
}
bool Eligible(IOGWorldStore& Store,const UOGGrandCompetitionDefinition& Rule,const FOGEntityId& Candidate,
    const FOGEntityId& Ruler,const FOGWorldEvent& Cause,FOGOptionalPackageHost* Host,bool& Out,TSharedPtr<FJsonObject>& Proof,FString& Error)
{
    Out=false; Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("contender_id"),Candidate.ToString());
    Proof->SetBoolField(TEXT("qualified"),false);
    Proof->SetStringField(TEXT("source_event_id"),Cause.EventId.ToString()); PutInteger(Proof,TEXT("world_tick"),Cause.WorldTick);
    bool Found=false; FOGEntityClassRecord Class;
    if (!Store.TryReadEntityClass(Candidate,Rule.ClassId,Found,Class,Error)) return false;
    Proof->SetBoolField(TEXT("class_recognition_found"),Found);
    if (Found)
    {
        auto Mastery=MakeShared<FJsonObject>(); Mastery->SetStringField(TEXT("class_id"),Class.ClassId.ToString());
        Mastery->SetStringField(TEXT("owner_id"),Class.OwnerEntityId.ToString()); Mastery->SetStringField(TEXT("tier"),Class.AttainedTier.ToString());
        Mastery->SetStringField(TEXT("expression"),Class.CurrentExpressionState.ToString());
        PutInteger(Mastery,TEXT("recognized_world_tick"),Class.RecognizedWorldTick); PutInteger(Mastery,TEXT("updated_world_tick"),Class.UpdatedWorldTick);
        Mastery->SetStringField(TEXT("state_json"),Class.StateJson); Proof->SetObjectField(TEXT("class_recognition"),Mastery);
    }
    if (Found && (Class.OwnerEntityId!=Candidate || Class.ClassId!=Rule.ClassId ||
        Class.RecognizedWorldTick<0 || Class.UpdatedWorldTick<Class.RecognizedWorldTick ||
        Class.RecognizedWorldTick>Cause.WorldTick || Class.UpdatedWorldTick>Cause.WorldTick))
    { Error=TEXT("The claimant's recorded Class mastery is inconsistent with this individual or observation tick."); return false; }
    if (!Found || Class.AttainedTier!=TEXT("crown")) return true;
    FOGWorldIndividualView Life;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Candidate,Cause.WorldTick,Life,Error)) return false;
    Proof->SetStringField(TEXT("life_state"),Life.LifeState.ToString()); Proof->SetStringField(TEXT("individual_state_json"),Life.StateJson);
    Proof->SetStringField(TEXT("lifecycle_json"),Life.LifecycleJson);
    Proof->SetStringField(TEXT("life_id"),Life.LifeId.ToString());
    Proof->SetBoolField(TEXT("available"),Life.bAvailable);
    if (Life.LifeState!=TEXT("alive")) return true;
    if (Life.EntityKind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Candidate,Found,Copy,Error)) return false;
        if (!Found || !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Cause.WorldTick) return true;
    }
    FOGStrategicRuleContext Context;
    Context.ActorId=Ruler; Context.SubjectId=Candidate; Context.WorldTick=Cause.WorldTick; Context.PackageHost=Host;
    Context.LocationId=Life.LocationId; Context.Facts=MakeShared<FJsonObject>(); Context.Evidence=MakeShared<FJsonObject>();
    Context.Facts->SetStringField(TEXT("class_id"),Rule.ClassId.ToString());
    TSharedPtr<FJsonObject> Source;
    if (!OGSovereigntyJson::Read(Cause.PayloadJson,Source,Error)) return false;
    Context.Facts->SetObjectField(TEXT("source_outcome"),Source);
    Context.Bindings.Add(TEXT("source_primary"),Cause.PrimaryEntity);
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.EligibilityJson,Context,Out,Error)) return false;
    Proof->SetObjectField(TEXT("class_law_inputs"),Context.Evidence); Proof->SetBoolField(TEXT("qualified"),Out); return true;
}
bool SaveReceipt(IOGWorldStore& Store,const FOGEntityId& Battle,const FOGEntityId& Ruler,
    const FOGWorldEvent& Cause,const TSharedPtr<FJsonObject>& State,const FName Type,FString& Error)
{
    const auto Receipt=StableId(TEXT("grand_competition_transition"),Battle.ToString()+TEXT(":")+Cause.EventId.ToString()+TEXT(":")+Type.ToString());
    State->SetStringField(TEXT("state_receipt"),Receipt.ToString()); PutInteger(State,TEXT("updated_tick"),Cause.WorldTick);
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("battle_id"),Battle.ToString());
    Payload->SetStringField(TEXT("source_event_id"),Cause.EventId.ToString()); Payload->SetStringField(TEXT("state_json"),Write(State));
    FString Status; State->TryGetStringField(TEXT("state"),Status);
    Payload->SetStringField(TEXT("player_summary"),Type==TEXT("class.grand_competition_opened")?TEXT("A Grand contest began between qualified claimants."):
        Status==TEXT("appointed")?TEXT("The contest concluded with the appointment of a new Grand bearer."):
        Status==TEXT("incumbent_retained")?TEXT("The incumbent prevailed and retained the Grand mandate."):
        Status==TEXT("superseded")?TEXT("The opening Grand mandate is no longer established as current. This result made no new appointment."):
        TEXT("The Grand contest concluded without a qualified successor."));
    TArray<FOGEntityId> Related={Battle,Cause.EventId}; const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!State->TryGetArrayField(TEXT("contenders"),Rows) || !Rows) return false;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>(); FOGEntityId Contender;
        if (!Row || !Id(Row,TEXT("entity_id"),Contender)) return false; Related.AddUnique(Contender);
    }
    return Save(Store,Key(Battle),CompetitionKind,Cause.WorldTick,State,Error) &&
        Emit(Store,Receipt,Type,Ruler,Cause.WorldTick,Payload,Related,Error);
}
bool VerifyGrandResult(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,FString& Error)
{
    // Older contests are still witnessed by their native terminal. A present
    // linked settlement, however, cannot fall back to that legacy contract.
    if (!State->HasField(TEXT("contest_settlement_schema"))) return true;
    FOGGrandCompetitionView View; FString Schema; FOGEntityId Prior,Vacancy,Result;
    const TSharedPtr<FJsonObject>* Seat=nullptr; bool Occupied=false,Active=false;
    if (!State->TryGetStringField(TEXT("contest_settlement_schema"),Schema) ||
        !Schema.Equals(TEXT("noworld.grand_office_result.v1"),ESearchCase::CaseSensitive) ||
        !Decode(State,View,Error) || !View.CompletionReceipt.IsValid() ||
        !State->TryGetObjectField(TEXT("settlement_seat_evidence"),Seat) || !Seat || !Seat->IsValid() ||
        !(*Seat)->TryGetBoolField(TEXT("occupied"),Occupied) || !State->TryGetBoolField(TEXT("settlement_mandate_active"),Active) ||
        !State->HasTypedField<EJson::String>(TEXT("settlement_seat_transition_receipt")) ||
        !State->HasTypedField<EJson::String>(TEXT("vacancy_transition")) ||
        !State->HasTypedField<EJson::String>(TEXT("resulting_office_transition")) ||
        !Id(State,TEXT("settlement_seat_transition_receipt"),Prior,false) || !Id(State,TEXT("vacancy_transition"),Vacancy,false) ||
        !Id(State,TEXT("resulting_office_transition"),Result,false) || (Occupied && !Prior.IsValid()) || (!Occupied && Active)) return false;
    if (!View.Winner.IsValid()) return !Vacancy.IsValid() && Result==Prior;
    const TSharedPtr<FJsonObject>* Qualification=nullptr;
    bool Qualified=false; FOGEntityId Claimant,Cause,LifeId,Incumbent;
    if (!State->TryGetObjectField(TEXT("winning_claim_qualification"),Qualification) || !Qualification || !Qualification->IsValid() ||
        !(*Qualification)->TryGetBoolField(TEXT("qualified"),Qualified) || !Qualified ||
        !Id(*Qualification,TEXT("contender_id"),Claimant) || Claimant!=View.Winner ||
        !Id(*Qualification,TEXT("source_event_id"),Cause) || Cause!=View.CompletionReceipt ||
        !Id(*Qualification,TEXT("life_id"),LifeId) || !Result.IsValid() ||
        (Occupied && (!Active || !Id(*Seat,TEXT("bearer_id"),Incumbent))) || Incumbent!=View.PreviousBearer) return false;
    if (View.State==TEXT("incumbent_retained"))
        return Occupied && View.Winner==Incumbent && Result==Prior && !Vacancy.IsValid();
    if (View.State!=TEXT("appointed") || View.Winner==Incumbent || Occupied!=Vacancy.IsValid() ||
        Result==Prior || Result==Vacancy) return false;
    // Inspect historical transitions, not today's possibly different Grand
    // seat. Only the exact qualified handover can account for an appointment.
    const auto ReadEdge=[&](const FOGEntityId& Edge,FName Type,const FOGEntityId& Bearer,
        const FOGEntityId& Previous,TSharedPtr<FJsonObject>& Data)
    {
        FOGWorldEvent Event; bool Found=false; FOGEntityId Actual,Predecessor; FString Class;
        return Store.TryReadWorldEvent(Edge,Found,Event,Error) && Found && Event.EventId==Edge && Event.EventType==Type &&
            Event.PrimaryEntity==Bearer && Event.WorldTick==View.UpdatedWorldTick &&
            OGSovereigntyJson::Read(Event.PayloadJson,Data,Error) && Id(Data,TEXT("bearer_entity_id"),Actual) && Actual==Bearer &&
            Data->TryGetStringField(TEXT("class"),Class) && FOGContentId(Class)==View.ClassId &&
            Data->HasTypedField<EJson::String>(TEXT("previous_grand_transition_id")) &&
            Id(Data,TEXT("previous_grand_transition_id"),Predecessor,false) && Predecessor==Previous;
    };
    TSharedPtr<FJsonObject> Edge,Mandate; FString Reason,Json,Rule;
    if (Occupied && (!ReadEdge(Vacancy,TEXT("class.grand_vacated"),Incumbent,Prior,Edge) ||
        !Edge->TryGetStringField(TEXT("reason"),Reason) || Reason!=TEXT("competitive_succession"))) return false;
    FOGEntityId Battle,Completion;
    return ReadEdge(Result,TEXT("class.grand_appointed"),View.Winner,Occupied?Vacancy:Prior,Edge) &&
        Edge->TryGetStringField(TEXT("mandate_state_json"),Json) && OGSovereigntyJson::Read(Json,Mandate,Error) &&
        Id(Mandate,TEXT("competition_battle_id"),Battle) && Battle==View.BattleId &&
        Id(Mandate,TEXT("competition_completion_receipt"),Completion) && Completion==View.CompletionReceipt &&
        Mandate->TryGetStringField(TEXT("competition_rule_id"),Rule) && FOGContentId(Rule)==View.RuleId;
}
bool VerifyState(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,FString& Error)
{
    FOGEntityId Receipt,Battle,Ruler,Opening,Source,PayloadBattle; bool Found=false;
    FOGWorldEvent Event,Cause,Beginning; TSharedPtr<FJsonObject> Payload; FString Original; int64 Updated=-1;
    if (!Id(State,TEXT("state_receipt"),Receipt) || !Id(State,TEXT("battle_id"),Battle) || !Id(State,TEXT("ruler_id"),Ruler) ||
        !Id(State,TEXT("opening_receipt"),Opening) || !Store.TryReadWorldEvent(Receipt,Found,Event,Error)) return false;
    if (!Found || Event.EventId!=Receipt ||
        (Event.EventType!=TEXT("class.grand_competition_opened") && Event.EventType!=TEXT("class.grand_competition_resolved")) ||
        Event.PrimaryEntity!=Ruler || !Event.RelatedEntities.Contains(Battle) || !OGSovereigntyJson::Read(Event.PayloadJson,Payload,Error) ||
        !Id(Payload,TEXT("battle_id"),PayloadBattle) || PayloadBattle!=Battle || !Id(Payload,TEXT("source_event_id"),Source) ||
        !Event.RelatedEntities.Contains(Source) || !Integer(State,TEXT("updated_tick"),Updated) || Updated!=Event.WorldTick ||
        Receipt!=StableId(TEXT("grand_competition_transition"),Battle.ToString()+TEXT(":")+Source.ToString()+TEXT(":")+Event.EventType.ToString()) ||
        !Payload->TryGetStringField(TEXT("state_json"),Original) || !Original.Equals(Write(State),ESearchCase::CaseSensitive))
    { Error=TEXT("The competition state has no exact committed transition receipt."); return false; }
    if (!Store.TryReadWorldEvent(Opening,Found,Beginning,Error)) return false;
    if (!Found || Beginning.EventType!=TEXT("combat.encounter_started") || Beginning.PrimaryEntity!=Ruler ||
        Opening!=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle) || Beginning.WorldTick>Event.WorldTick)
    { Error=TEXT("The competition lost its actual opening encounter witness."); return false; }
    if (!Store.TryReadWorldEvent(Source,Found,Cause,Error)) return false;
    if (!Found || Cause.EventId!=Source || Cause.PrimaryEntity!=Ruler || Cause.WorldTick!=Event.WorldTick ||
        !FOGCombatActionJournal::IsEncounterReceipt(Cause.EventType) || !Cause.RelatedEntities.Contains(Battle))
    { Error=TEXT("The competition has no authentic native cause at its recorded transition."); return false; }
    if (Event.EventType==TEXT("class.grand_competition_opened"))
    { if (Source!=Opening) { Error=TEXT("The competition opening differs from the native encounter opening."); return false; } }
    else
    {
        FOGEntityId Completion,TerminalBattle; FString Expected,Actual; double Status=0;
        if (!Id(State,TEXT("completion_receipt"),Completion) || Completion!=Source ||
            !OGSovereigntyJson::Read(Cause.PayloadJson,Payload,Error) ||
            !Id(Payload,TEXT("battle_id"),TerminalBattle) || TerminalBattle!=Battle ||
            !Payload->TryGetNumberField(TEXT("battle_status_after"),Status) || Status!=static_cast<uint8>(EOGTurnBattleStatus::Completed) ||
            !Payload->TryGetStringField(TEXT("terminal_reward_roster_proof"),Actual) || Actual.IsEmpty()) return false;
        // Earlier competition records retain their immutable native source;
        // new ones additionally preserve the exact terminal roster witness.
        if (State->HasField(TEXT("terminal_roster_proof")) &&
            (!State->TryGetStringField(TEXT("terminal_roster_proof"),Expected) || !Expected.Equals(Actual,ESearchCase::CaseSensitive)))
        { Error=TEXT("The competition outcome differs from the authentic terminal combat roster."); return false; }
        if (!VerifyGrandResult(Store,State,Error))
        { if (Error.IsEmpty()) Error=TEXT("The competition's recorded office outcome lost its succession evidence."); return false; }
    }
    return true;
}
}

bool UOGGrandCompetitionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    TSharedPtr<FJsonObject> Mandate; TSet<int32> Seen;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !ClassId.IsValid() || ContenderTeams.Num()<2 ||
        !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) || !OGSovereigntyJson::Read(MandateStateJson,Mandate,Error))
    { if (Error.IsEmpty()) Error=TEXT("Grand competition requires an explicit Class law, opposing contenders and a valid mandate."); return false; }
    for (const int32 Team:ContenderTeams)
    { if (Seen.Contains(Team)) { Error=TEXT("Grand competition contender teams must be distinct."); return false; } Seen.Add(Team); }
    return true;
}

bool FOGGrandCompetitionService::Read(const FOGEntityId& Battle,bool& Found,FOGGrandCompetitionView& Out,FString& Error) const
{
    Found=false; Out={}; TSharedPtr<FJsonObject> State;
    if (!Load(Store,Key(Battle),CompetitionKind,Found,State,Error)) return false;
    if (!Found) return true;
    if (!VerifyState(Store,State,Error) || !Decode(State,Out,Error)) return false;
    if (Out.BattleId!=Battle) { Error=TEXT("The requested competition has a different retained battle identity."); return false; } return true;
}
bool FOGGrandCompetitionService::List(const FOGEntityId& Participant,TArray<FOGGrandCompetitionView>& Out,FString& Error) const
{
    Out.Reset(); TArray<FOGEntityId> Ids;
    if (!Participant.IsValid() || !Store.ListEntityIdsByKind(CompetitionKind,Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; TSharedPtr<FJsonObject> State; FOGGrandCompetitionView View; FOGEntityId Owner;
        if (!Load(Store,Id,CompetitionKind,Found,State,Error) || !Found || !VerifyState(Store,State,Error) ||
            !Decode(State,View,Error) || !OGSovereigntyJson::Id(State,TEXT("ruler_id"),Owner)) return false;
        if (Owner==Participant || View.Contenders.Contains(Participant)) Out.Add(View);
    }
    Out.Sort([](const auto& A,const auto& B){return A.UpdatedWorldTick!=B.UpdatedWorldTick?A.UpdatedWorldTick>B.UpdatedWorldTick:
        A.BattleId.ToString()<B.BattleId.ToString();}); return true;
}

bool FOGGrandCompetitionService::ObserveCommittedBattle(const FOGTurnBattle& Battle,const FOGEntityId& Ruler,
    const FOGWorldEvent& Receipt,bool Opening,FOGOptionalPackageHost* Host,FString& Error)
{
    const auto& State=Battle.GetState(); auto* Library=UOGDefinitionLibrary::Get();
    if (!Store.IsWriteTransactionActive() || !State.BattleId.IsValid() || Receipt.PrimaryEntity!=Ruler || Receipt.WorldTick<0)
    { Error=TEXT("Grand competition requires the owning native combat transaction."); return false; }
    const auto* Encounter=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
    bool Found=false; TSharedPtr<FJsonObject> Record;
    if (!Load(Store,Key(State.BattleId),CompetitionKind,Found,Record,Error)) return false;
    if (!Found && (!Opening || !Encounter || !Encounter->GrandCompetition.Id.IsValid())) return true;
    FOGContentId RuleId;
    if (Found)
    {
        if (!VerifyState(Store,Record,Error)) return false;
        FString RuleText; if (!Record->TryGetStringField(TEXT("rule_id"),RuleText)) return false; RuleId=FOGContentId(RuleText);
        FString Status; if (!Record->TryGetStringField(TEXT("state"),Status)) return false;
        if (Status!=TEXT("active")) return true;
        if (Opening || State.Status!=EOGTurnBattleStatus::Completed) return true;
    }
    else RuleId=Encounter->GrandCompetition.Id;
    auto* Rule=Library?Cast<UOGGrandCompetitionDefinition>(Library->Resolve(UOGGrandCompetitionDefinition::SystemId(),RuleId)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The exact competitive succession law is unavailable."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    bool HasSeat=false; FOGGrandClassSeatRecord Seat; FOGEntityId SeatTransition; int64 SeatTransitionTick=-1;
    if (!FOGClassRecognitionService::ReadGrandOfficeAt(Store,Rule->ClassId,Receipt.WorldTick,
        HasSeat,Seat,SeatTransition,SeatTransitionTick,Error)) return false;
    const FString OfficeRevision=SeatTransition.IsValid()?SeatTransition.ToString():FString();
    bool Active=false;
    if (HasSeat)
    {
        if (!FOGClassRecognitionService::ReadActiveMandateAt(Store,Rule->ClassId,Seat.BearerEntityId,Receipt.WorldTick,Active,Error)) return false;
        if (!Found && !Active) { Error=TEXT("The Grand seat has no current attested mandate at contest admission."); return false; }
    }
    if (!Found)
    {
        if (Receipt.EventType!=TEXT("combat.encounter_started") || Receipt.EventId!=FOGCombatActionJournal::EncounterOpeningReceiptId(State.BattleId))
        { Error=TEXT("A Grand competition can be admitted only with its actual native opening."); return false; }
        if (!HasSeat && !Rule->bAllowVacantSeat)
        { Error=TEXT("This competitive succession law requires a current Grand bearer."); return false; }
        Record=MakeShared<FJsonObject>(); Record->SetStringField(TEXT("schema"),TEXT("noworld.grand_competition.v1"));
        Record->SetStringField(TEXT("battle_id"),State.BattleId.ToString()); Record->SetStringField(TEXT("ruler_id"),Ruler.ToString());
        Record->SetStringField(TEXT("rule_id"),RuleId.ToString()); Record->SetStringField(TEXT("class_id"),Rule->ClassId.ToString());
        Record->SetStringField(TEXT("opening_receipt"),Receipt.EventId.ToString()); Record->SetStringField(TEXT("seat_witness"),SeatWitness(HasSeat,Seat));
        Record->SetObjectField(TEXT("opening_seat_evidence"),SeatEvidence(HasSeat,Seat));
        Record->SetStringField(TEXT("opening_seat_transition_receipt"),OfficeRevision);
        Record->SetStringField(TEXT("previous_bearer"),HasSeat?Seat.BearerEntityId.ToString():FString());
        Record->SetStringField(TEXT("winner"),FString()); Record->SetStringField(TEXT("completion_receipt"),FString());
        Record->SetStringField(TEXT("state"),TEXT("active")); Record->SetObjectField(TEXT("source"),Provenance);
        Record->SetStringField(TEXT("rule_witness"),RuleWitness(*Rule));
        Record->SetStringField(TEXT("eligibility_json"),Rule->EligibilityJson); Record->SetStringField(TEXT("mandate_json"),Rule->MandateStateJson);
        TSharedPtr<FJsonObject> OpeningPayload; const TArray<TSharedPtr<FJsonValue>>* OpeningUnits=nullptr;
        if (!OGSovereigntyJson::Read(Receipt.PayloadJson,OpeningPayload,Error) || !OpeningPayload->TryGetArrayField(TEXT("opening_units"),OpeningUnits) || !OpeningUnits) return false;
        TArray<TSharedPtr<FJsonValue>> Rows; TSet<FOGEntityId> Contenders;
        for (const int32 TeamIndex:Rule->ContenderTeams)
        {
            const auto* Team=State.Teams.FindByPredicate([&](const auto& T){return T.TeamIndex==TeamIndex;});
            const auto* Unit=Team?State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Team->LeaderUnitId && U.TeamIndex==TeamIndex;}):nullptr;
            bool Qualified=false; TSharedPtr<FJsonObject> Qualification;
            if (!Unit || !Unit->UnitEntityId.IsValid() || Contenders.Contains(Unit->UnitEntityId))
            { Error=TEXT("Every competing team requires its own living canonical contender as leader."); return false; }
            bool WasAlive=false;
            for (const auto& Value:*OpeningUnits)
            {
                const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
                FOGEntityId Id; FString Hp; FOGLargeNumber BeforeHp;
                if (Row && OGSovereigntyJson::Id(Row,TEXT("unit_id"),Id) && Id==Unit->UnitEntityId &&
                    Row->TryGetStringField(TEXT("hp_exact_before"),Hp) && FOGLargeNumber::TryParseExactString(Hp,BeforeHp))
                    WasAlive=BeforeHp>FOGLargeNumber();
            }
            if (!WasAlive) { Error=TEXT("A Grand contender was not alive at the committed native opening."); return false; }
            if (!Eligible(Store,*Rule,Unit->UnitEntityId,Ruler,Receipt,Host,Qualified,Qualification,Error)) return false;
            if (!Qualified) { Error=TEXT("A contender does not meet the Class's actual Crown and succession requirements."); return false; }
            Contenders.Add(Unit->UnitEntityId); auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("entity_id"),Unit->UnitEntityId.ToString()); Row->SetNumberField(TEXT("team_index"),TeamIndex);
            Row->SetObjectField(TEXT("qualification"),Qualification);
            Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        if (HasSeat && Rule->bRequireIncumbentContender && !Contenders.Contains(Seat.BearerEntityId))
        { Error=TEXT("This Class's contest requires its actual incumbent to contend."); return false; }
        Record->SetArrayField(TEXT("contenders"),Rows);
        if (!SaveReceipt(Store,State.BattleId,Ruler,Receipt,Record,TEXT("class.grand_competition_opened"),Error)) return false;
        return State.Status!=EOGTurnBattleStatus::Completed || ObserveCommittedBattle(Battle,Ruler,Receipt,false,Host,Error);
    }
    TSharedPtr<FJsonObject> Payload;
    if (!OGSovereigntyJson::Read(Receipt.PayloadJson,Payload,Error)) return false;
    FString Proof,OriginalWitness,Eligibility,Mandate,RetainedRule;
    const TSharedPtr<FJsonObject>* OriginalSource=nullptr;
    if (!Payload->TryGetStringField(TEXT("terminal_reward_roster_proof"),Proof) ||
        !Proof.Equals(FOGCombatActionJournal::TerminalRewardRosterProof(State),ESearchCase::CaseSensitive) ||
        !Record->TryGetStringField(TEXT("rule_witness"),RetainedRule) || !RetainedRule.Equals(RuleWitness(*Rule),ESearchCase::CaseSensitive) ||
        !Record->TryGetObjectField(TEXT("source"),OriginalSource) || !OriginalSource || !Write(*OriginalSource).Equals(Write(Provenance),ESearchCase::CaseSensitive) ||
        !Record->TryGetStringField(TEXT("seat_witness"),OriginalWitness) || !Record->TryGetStringField(TEXT("eligibility_json"),Eligibility) ||
        !Eligibility.Equals(Rule->EligibilityJson,ESearchCase::CaseSensitive) || !Record->TryGetStringField(TEXT("mandate_json"),Mandate) ||
        !Mandate.Equals(Rule->MandateStateJson,ESearchCase::CaseSensitive))
    { Error=TEXT("Competitive succession lacks its exact committed terminal roster or retained Class law."); return false; }
    Record->SetStringField(TEXT("completion_receipt"),Receipt.EventId.ToString());
    Record->SetStringField(TEXT("terminal_roster_proof"),Proof); Record->SetObjectField(TEXT("settlement_seat_evidence"),SeatEvidence(HasSeat,Seat));
    Record->SetStringField(TEXT("settlement_seat_transition_receipt"),OfficeRevision);
    Record->SetBoolField(TEXT("settlement_mandate_active"),Active);
    Record->SetStringField(TEXT("contest_settlement_schema"),TEXT("noworld.grand_office_result.v1"));
    Record->SetStringField(TEXT("resulting_office_transition"),OfficeRevision);
    Record->SetStringField(TEXT("vacancy_transition"),FString());
    FString OpeningRevision;
    bool SameOfficeRevision=false;
    if (Record->HasField(TEXT("opening_seat_transition_receipt")))
    {
        if (!Record->TryGetStringField(TEXT("opening_seat_transition_receipt"),OpeningRevision))
        { Error=TEXT("The opening office revision has malformed receipt evidence."); return false; }
        SameOfficeRevision=OpeningRevision==OfficeRevision;
    }
    else
    {
        // Legacy snapshots did not retain the exact office transition. They
        // can establish an unchanged revision only if the most recent
        // transition strictly precedes opening (or the Class has no history).
        FOGEntityId OpeningId; FOGWorldEvent OpeningEvent; bool OpeningFound=false;
        if (!Id(Record,TEXT("opening_receipt"),OpeningId) ||
            !Store.TryReadWorldEvent(OpeningId,OpeningFound,OpeningEvent,Error) || !OpeningFound) return false;
        SameOfficeRevision=!SeatTransition.IsValid() || SeatTransitionTick<OpeningEvent.WorldTick;
        Record->SetBoolField(TEXT("legacy_opening_revision_proven"),SameOfficeRevision);
    }
    Record->SetStringField(TEXT("state"),TEXT("no_qualified_winner"));
    TSet<int32> SurvivingTeams;
    for (const auto& Unit:State.Units) if (State.KeepsTeamInContention(Unit)) SurvivingTeams.Add(Unit.TeamIndex);
    if (!OriginalWitness.Equals(SeatWitness(HasSeat,Seat),ESearchCase::CaseSensitive) || !SameOfficeRevision || (HasSeat && !Active))
    {
        // A genuine change of life or authority is not a technical defeat.
        // Preserve the actual encounter and its other consequences, but
        // neither evict an absent incumbent nor invent an appointment.
        Record->SetStringField(TEXT("state"),TEXT("superseded"));
        Record->SetStringField(TEXT("supersession_reason"),HasSeat && !Active?TEXT("incumbent_mandate_unavailable"):
            SameOfficeRevision?TEXT("office_state_changed"):
            Record->HasField(TEXT("opening_seat_transition_receipt"))?TEXT("office_revision_changed"):TEXT("legacy_revision_not_proven"));
    }
    else if (SurvivingTeams.Num()==1)
    {
        const int32 WinningTeam=*SurvivingTeams.CreateConstIterator();
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Record->TryGetArrayField(TEXT("contenders"),Rows) || !Rows) return false;
        for (const auto& Value:*Rows)
        {
            const auto Row=Value->AsObject(); double Team=-1; FOGEntityId Winner;
            if (!Row || !Row->TryGetNumberField(TEXT("team_index"),Team) || !Id(Row,TEXT("entity_id"),Winner)) return false;
            if (Team!=WinningTeam) continue;
            const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Winner && U.TeamIndex==WinningTeam;});
            if (!Unit || !State.KeepsTeamInContention(*Unit)) break;
            bool Qualified=false; TSharedPtr<FJsonObject> Qualification;
            if (!Eligible(Store,*Rule,Winner,Ruler,Receipt,Host,Qualified,Qualification,Error)) return false;
            Record->SetObjectField(TEXT("winning_claim_qualification"),Qualification);
            if (!Qualified) break;
            auto Appointment=MakeShared<FJsonObject>();
            if (!OGSovereigntyJson::Read(Mandate,Appointment,Error)) return false;
            Appointment->SetStringField(TEXT("competition_battle_id"),State.BattleId.ToString());
            Appointment->SetStringField(TEXT("competition_completion_receipt"),Receipt.EventId.ToString());
            Appointment->SetStringField(TEXT("competition_rule_id"),RuleId.ToString()); Appointment->SetObjectField(TEXT("competition_source"),Provenance);
            FOGClassRecognitionService Classes(Store);
            bool Occupied=false; FOGGrandClassSeatRecord Current; FOGEntityId Revision; int64 ChangedAt=-1;
            if (HasSeat && Seat.BearerEntityId!=Winner)
            {
                if (!Classes.VacateGrandSeat(Rule->ClassId,Receipt.WorldTick,TEXT("competitive_succession"),Error) ||
                    !FOGClassRecognitionService::ReadGrandOfficeAt(Store,Rule->ClassId,Receipt.WorldTick,Occupied,Current,Revision,ChangedAt,Error) ||
                    Occupied || ChangedAt!=Receipt.WorldTick || !Revision.IsValid() || Revision==SeatTransition)
                { if (Error.IsEmpty()) Error=TEXT("Competitive succession lost its actual office vacancy."); return false; }
                Record->SetStringField(TEXT("vacancy_transition"),Revision.ToString());
            }
            if (!HasSeat || Seat.BearerEntityId!=Winner)
            {
                const FString ExactMandate=Write(Appointment);
                if (!Classes.AppointGrandSeat(Rule->ClassId,Winner,Receipt.WorldTick,ExactMandate,Error) ||
                    !FOGClassRecognitionService::ReadGrandOfficeAt(Store,Rule->ClassId,Receipt.WorldTick,Occupied,Current,Revision,ChangedAt,Error) ||
                    !Occupied || Current.BearerEntityId!=Winner || ChangedAt!=Receipt.WorldTick || !Revision.IsValid() ||
                    Revision==SeatTransition || !Current.MandateStateJson.Equals(ExactMandate,ESearchCase::CaseSensitive))
                { if (Error.IsEmpty()) Error=TEXT("Competitive succession lost its exact new appointment."); return false; }
                Record->SetStringField(TEXT("resulting_office_transition"),Revision.ToString());
            }
            Record->SetStringField(TEXT("winner"),Winner.ToString());
            Record->SetStringField(TEXT("state"),HasSeat && Seat.BearerEntityId==Winner?TEXT("incumbent_retained"):TEXT("appointed"));
            break;
        }
    }
    return SaveReceipt(Store,State.BattleId,Ruler,Receipt,Record,TEXT("class.grand_competition_resolved"),Error) &&
        VerifyState(Store,Record,Error);
}
