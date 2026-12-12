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
    return V.Contenders.Num()>=2;
}
bool Eligible(IOGWorldStore& Store,const UOGGrandCompetitionDefinition& Rule,const FOGEntityId& Candidate,
    const FOGEntityId& Ruler,const FOGWorldEvent& Cause,FOGOptionalPackageHost* Host,bool& Out,FString& Error)
{
    Out=false; bool Found=false; FOGEntityClassRecord Class;
    if (!Store.TryReadEntityClass(Candidate,Rule.ClassId,Found,Class,Error)) return false;
    if (!Found || Class.AttainedTier!=TEXT("crown") || Class.RecognizedWorldTick>Cause.WorldTick || Class.UpdatedWorldTick>Cause.WorldTick) return true;
    FOGWorldIndividualView Life;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Candidate,Cause.WorldTick,Life,Error)) return false;
    if (Life.LifeState!=TEXT("alive")) return true;
    FOGStrategicRuleContext Context;
    Context.ActorId=Ruler; Context.SubjectId=Candidate; Context.WorldTick=Cause.WorldTick; Context.PackageHost=Host;
    Context.LocationId=Life.LocationId; Context.Facts=MakeShared<FJsonObject>(); Context.Evidence=MakeShared<FJsonObject>();
    Context.Facts->SetStringField(TEXT("class_id"),Rule.ClassId.ToString());
    TSharedPtr<FJsonObject> Source;
    if (!OGSovereigntyJson::Read(Cause.PayloadJson,Source,Error)) return false;
    Context.Facts->SetObjectField(TEXT("source_outcome"),Source);
    Context.Bindings.Add(TEXT("source_primary"),Cause.PrimaryEntity);
    return FOGStrategicRuleExecution::Evaluate(Store,Rule.EligibilityJson,Context,Out,Error);
}
bool SaveReceipt(IOGWorldStore& Store,const FOGEntityId& Battle,const FOGEntityId& Ruler,
    const FOGWorldEvent& Cause,const TSharedPtr<FJsonObject>& State,const FName Type,FString& Error)
{
    const auto Receipt=StableId(TEXT("grand_competition_transition"),Battle.ToString()+TEXT(":")+Cause.EventId.ToString()+TEXT(":")+Type.ToString());
    State->SetStringField(TEXT("state_receipt"),Receipt.ToString()); PutInteger(State,TEXT("updated_tick"),Cause.WorldTick);
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("battle_id"),Battle.ToString());
    Payload->SetStringField(TEXT("source_event_id"),Cause.EventId.ToString()); Payload->SetStringField(TEXT("state_json"),Write(State));
    return Save(Store,Key(Battle),CompetitionKind,Cause.WorldTick,State,Error) &&
        Emit(Store,Receipt,Type,Ruler,Cause.WorldTick,Payload,{Battle,Cause.EventId},Error);
}
bool VerifyState(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,FString& Error)
{
    FOGEntityId Receipt; bool Found=false; FOGWorldEvent Event; TSharedPtr<FJsonObject> Payload; FString Original;
    if (!Id(State,TEXT("state_receipt"),Receipt) || !Store.TryReadWorldEvent(Receipt,Found,Event,Error)) return false;
    if (!Found || (Event.EventType!=TEXT("class.grand_competition_opened") && Event.EventType!=TEXT("class.grand_competition_resolved")) ||
        !OGSovereigntyJson::Read(Event.PayloadJson,Payload,Error) || !Payload->TryGetStringField(TEXT("state_json"),Original) || Original!=Write(State))
    { Error=TEXT("The competition state has no exact committed transition receipt."); return false; }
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
    return !Found || (VerifyState(Store,State,Error) && Decode(State,Out,Error));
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
    Out.Sort([](const auto& A,const auto& B){return A.UpdatedWorldTick>B.UpdatedWorldTick;}); return true;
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
    bool HasSeat=false; FOGGrandClassSeatRecord Seat;
    if (!Store.TryReadGrandClassSeat(Rule->ClassId,HasSeat,Seat,Error)) return false;
    if (HasSeat)
    {
        bool Active=false;
        if (!FOGClassRecognitionService::ReadActiveMandateAt(Store,Rule->ClassId,Seat.BearerEntityId,Receipt.WorldTick,Active,Error)) return false;
        if (!Active) { Error=TEXT("The Grand seat has no current attested mandate."); return false; }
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
            bool Qualified=false;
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
            if (!Eligible(Store,*Rule,Unit->UnitEntityId,Ruler,Receipt,Host,Qualified,Error)) return false;
            if (!Qualified) { Error=TEXT("A contender does not meet the Class's actual Crown and succession requirements."); return false; }
            Contenders.Add(Unit->UnitEntityId); auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("entity_id"),Unit->UnitEntityId.ToString()); Row->SetNumberField(TEXT("team_index"),TeamIndex);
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
    if (!Payload->TryGetStringField(TEXT("terminal_reward_roster_proof"),Proof) || Proof!=FOGCombatActionJournal::TerminalRewardRosterProof(State) ||
        !Record->TryGetStringField(TEXT("rule_witness"),RetainedRule) || RetainedRule!=RuleWitness(*Rule) ||
        !Record->TryGetObjectField(TEXT("source"),OriginalSource) || !OriginalSource || Write(*OriginalSource)!=Write(Provenance) ||
        !Record->TryGetStringField(TEXT("seat_witness"),OriginalWitness) || !Record->TryGetStringField(TEXT("eligibility_json"),Eligibility) ||
        Eligibility!=Rule->EligibilityJson || !Record->TryGetStringField(TEXT("mandate_json"),Mandate) || Mandate!=Rule->MandateStateJson)
    { Error=TEXT("Competitive succession lacks its exact committed terminal roster or retained Class law."); return false; }
    Record->SetStringField(TEXT("completion_receipt"),Receipt.EventId.ToString());
    Record->SetStringField(TEXT("state"),TEXT("no_qualified_winner"));
    TSet<int32> SurvivingTeams;
    for (const auto& Unit:State.Units) if (State.KeepsTeamInContention(Unit)) SurvivingTeams.Add(Unit.TeamIndex);
    if (OriginalWitness!=SeatWitness(HasSeat,Seat)) Record->SetStringField(TEXT("state"),TEXT("superseded"));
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
            bool Qualified=false; if (!Eligible(Store,*Rule,Winner,Ruler,Receipt,Host,Qualified,Error)) return false;
            if (!Qualified) break;
            auto Appointment=MakeShared<FJsonObject>();
            if (!OGSovereigntyJson::Read(Mandate,Appointment,Error)) return false;
            Appointment->SetStringField(TEXT("competition_battle_id"),State.BattleId.ToString());
            Appointment->SetStringField(TEXT("competition_completion_receipt"),Receipt.EventId.ToString());
            Appointment->SetStringField(TEXT("competition_rule_id"),RuleId.ToString()); Appointment->SetObjectField(TEXT("competition_source"),Provenance);
            FOGClassRecognitionService Classes(Store);
            if (HasSeat && Seat.BearerEntityId!=Winner && !Classes.VacateGrandSeat(Rule->ClassId,Receipt.WorldTick,TEXT("competitive_succession"),Error)) return false;
            if ((!HasSeat || Seat.BearerEntityId!=Winner) && !Classes.AppointGrandSeat(Rule->ClassId,Winner,Receipt.WorldTick,Write(Appointment),Error)) return false;
            Record->SetStringField(TEXT("winner"),Winner.ToString());
            Record->SetStringField(TEXT("state"),HasSeat && Seat.BearerEntityId==Winner?TEXT("incumbent_retained"):TEXT("appointed"));
            break;
        }
    }
    return SaveReceipt(Store,State.BattleId,Ruler,Receipt,Record,TEXT("class.grand_competition_resolved"),Error);
}
