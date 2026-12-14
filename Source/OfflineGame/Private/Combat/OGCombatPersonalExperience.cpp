#include "OGCombatPersonalExperience.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGTurnBattle.h"
#include "Progression/OGCharacterAdvancementDefinition.h"
#include "World/OGSovereigntyService.h"
#include "../World/OGSovereigntyJson.h"

namespace
{
constexpr const TCHAR* PersonalExperienceSchema=TEXT("noworld.combat.personal_experience.v1");
constexpr const TCHAR* PersonalExperienceSeals=TEXT("participant_experience_seals");

FString PersonalChecksum(const FOGWorldEvent& Row)
{
    // Same local consistency checksum as the encounter archive. Authority
    // remains the WorldStore's linked, committed opening and terminal.
    const FString Binding=Row.EventId.ToString()+TEXT("|")+Row.PrimaryEntity.ToString()+
        TEXT("|")+LexToString(Row.WorldTick)+TEXT("|")+Row.PayloadJson;
    FTCHARToUTF8 Bytes(*Binding); FSHAHash Value;
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Value.Hash);
    return Value.ToString();
}

bool HasPersonalSeal(const FJsonObject& Terminal,const FOGWorldEvent& Event)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Terminal.TryGetArrayField(PersonalExperienceSeals,Rows) || !Rows) return false;
    const auto Check=PersonalChecksum(Event);
    bool Matched=false;
    for (const auto& Value:*Rows)
    {
        if (!Value || Value->Type!=EJson::String) return false;
        if (!Value->AsString().Equals(Check,ESearchCase::CaseSensitive)) continue;
        if (Matched) return false;
        Matched=true;
    }
    return Matched;
}

bool PersonalAmount(const FJsonObject& Contribution,const TCHAR* Key,FOGLargeNumber& Out)
{
    FString Exact;
    return Contribution.TryGetStringField(Key,Exact) && FOGLargeNumber::TryParseExactString(Exact,Out) &&
        Out.HasValidExactEncoding() && Out.GetSign()>=0 && Out.ToExactString()==Exact;
}
}

FOGEntityId FOGCombatPersonalExperience::IdFor(const FOGEntityId& Battle,const FOGEntityId& Subject)
{
    return OGSovereigntyJson::StableId(TEXT("combat_personal_experience"),Battle.ToString()+TEXT(":")+Subject.ToString());
}

bool FOGCombatPersonalExperience::Gather(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGWorldEvent& Terminal,TArray<FOGWorldEvent>& Rows,FString& Error)
{
    using namespace OGSovereigntyJson;
    Rows.Reset();
    const auto& State=Battle.GetState();
    if (State.Status!=EOGTurnBattleStatus::Completed || Battle.GetLog().IsRecapPartial()) return true;
    if (!Store.IsWriteTransactionActive() || !State.BattleId.IsValid() || !Terminal.EventId.IsValid() ||
        !Terminal.PrimaryEntity.IsValid() || Terminal.WorldTick<0 || !Terminal.RelatedEntities.Contains(State.BattleId) ||
        !FOGCombatActionJournal::IsEncounterReceipt(Terminal.EventType))
    { Error=TEXT("Personal combat evidence requires the owning completed encounter transaction."); return false; }
    TSet<int32> Standing;
    for (const auto& Unit:State.Units)
        if (State.KeepsTeamInContention(Unit)) Standing.Add(Unit.TeamIndex);
    const auto Opening=FOGCombatActionJournal::EncounterOpeningReceiptId(State.BattleId);
    TArray<FOGEntityId> RecapOwners;
    bool bResolvedRecapOwners=false;
    for (const auto& Unit:State.Units)
    {
        const auto Subject=Unit.UnitEntityId;
        const auto Actual=Battle.GetLog().GetContribution(Subject);
        for (const auto* Value:{&Actual.DirectDamage,&Actual.PeriodicDamage,&Actual.Healing})
            if (!Value->HasValidExactEncoding() || Value->GetSign()<0)
            { Error=TEXT("Individual contribution lost its exact settled magnitude."); return false; }

        // Completion maps hold the latest actual ordinary completion for
        // each skill, not the current kit and not canceled World casts.
        TArray<TSharedPtr<FJsonValue>> Uses;
        if (const auto* Skills=Battle.NativeCompletedSkills.Find(Subject))
        {
            TArray<FOGContentId> Keys;
            Skills->GetKeys(Keys);
            Keys.Sort([](const auto& A,const auto& B){return A.Value.Compare(B.Value,ESearchCase::CaseSensitive)<0;});
            for (const auto& Key:Keys)
            {
                const auto Sequence=Skills->FindChecked(Key);
                const auto* Author=Battle.NativeCompletionVersions.Find(Sequence);
                if (!Author || !Author->IsValid()) continue; // An older image proves no exact version.
                if (!Key.IsValid() || Sequence<0 || Sequence>=Battle.GetLog().GetNextSequence())
                { Error=TEXT("A personal skill use has no committed encounter sequence."); return false; }
                auto Use=MakeShared<FJsonObject>();
                Use->SetStringField(TEXT("skill_id"),Key.ToString());
                Use->SetStringField(TEXT("accepted_version_id"),Author->ToString());
                PutInteger(Use,TEXT("latest_sequence_exact"),Sequence);
                Uses.Add(MakeShared<FJsonValueObject>(Use));
            }
        }
        // Reservation, being targeted, or merely sharing the winning team
        // does not imply actual experience. No automatic award for idling.
        if (Uses.IsEmpty() && Actual.DirectDamage.IsZero() && Actual.PeriodicDamage.IsZero() &&
            Actual.Healing.IsZero()) continue;
        bool Found=false; FName Kind; FString BodyJson; int64 Revision=0;
        if (!Store.TryReadEntity(Subject,Found,Kind,BodyJson,Revision,Error)) return false;
        if (!Found || (Kind!=TEXT("ruler") && Kind!=TEXT("protagonist") &&
            Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation"))) continue;
        TSharedPtr<FJsonObject> Body;
        if (!Read(BodyJson,Body,Error)) return false;
        if (Body->HasField(TEXT("diagnosticFixture"))) continue;
        FOGEntityId Life;
        if (!FOGCombatVitalityService::TryReadCurrentLife(Store,Subject,Found,Life,Error) || !Found) return false;

        auto Proof=MakeShared<FJsonObject>();
        Proof->SetStringField(TEXT("schema"),PersonalExperienceSchema);
        Proof->SetStringField(TEXT("subject_id"),Subject.ToString());
        // Only the Ruler and copies covered by the actual result reader's
        // contract scope may later disclose their totals in that history.
        bool bRecap=Subject==Terminal.PrimaryEntity;
        if (!bRecap && Kind==TEXT("character_manifestation"))
        {
            FOGCharacterManifestationRecord Copy;
            if (!Store.TryReadCharacterManifestation(Subject,Found,Copy,Error)) return false;
            if (Found && !bResolvedRecapOwners)
            {
                if (!FOGSovereigntyService(Store).ListContractRulers(Terminal.PrimaryEntity,Terminal.WorldTick,
                    NAME_None,RecapOwners,Error)) return false;
                bResolvedRecapOwners=true;
            }
            bRecap=Found && RecapOwners.Contains(Copy.OwningRulerId);
        }
        if (bRecap) Proof->SetStringField(TEXT("recap_ruler_id"),Terminal.PrimaryEntity.ToString());
        Proof->SetStringField(TEXT("life_id"),Life.ToString());
        Proof->SetStringField(TEXT("identity_id"),Unit.IdentityId.ToString());
        Proof->SetStringField(TEXT("version_id"),Unit.SkillSet.CurrentForm.ToString());
        Proof->SetStringField(TEXT("battle_id"),State.BattleId.ToString());
        if (State.EncounterDefinitionId.IsValid())
            Proof->SetStringField(TEXT("encounter_definition_id"),State.EncounterDefinitionId.ToString());
        Proof->SetStringField(TEXT("opening_event_id"),Opening.ToString());
        Proof->SetStringField(TEXT("completion_event_id"),Terminal.EventId.ToString());
        Proof->SetStringField(TEXT("root_cause_event_id"),Terminal.EventId.ToString());
        Proof->SetBoolField(TEXT("only_standing_team"),Standing.Num()==1 && Standing.Contains(Unit.TeamIndex));
        Proof->SetBoolField(TEXT("personally_defeated"),Unit.Presence==EOGCombatPresence::Defeated && !Unit.IsAlive());
        Proof->SetBoolField(TEXT("removed"),Unit.Presence==EOGCombatPresence::Removed);
        auto Amounts=MakeShared<FJsonObject>();
        Amounts->SetStringField(TEXT("direct_damage_exact"),Actual.DirectDamage.ToExactString());
        Amounts->SetStringField(TEXT("periodic_damage_exact"),Actual.PeriodicDamage.ToExactString());
        Amounts->SetStringField(TEXT("healing_exact"),Actual.Healing.ToExactString());
        Proof->SetObjectField(TEXT("private_contribution"),Amounts);
        Proof->SetArrayField(TEXT("completed_skills"),MoveTemp(Uses));
        auto& Row=Rows.AddDefaulted_GetRef();
        Row.EventId=IdFor(State.BattleId,Subject); Row.EventType=EventType();
        Row.WorldTick=Terminal.WorldTick; Row.PrimaryEntity=Subject; Row.bChronicleEligible=false;
        Row.RelatedEntities={State.BattleId,Opening,Terminal.EventId}; Row.PayloadJson=Write(Proof);
        if (Row.PayloadJson.IsEmpty())
        { Error=TEXT("The own-participant combat record could not be preserved."); return false; }
    }
    Rows.Sort([](const auto& A,const auto& B){return A.PrimaryEntity.ToString()<B.PrimaryEntity.ToString();});
    return true;
}

bool FOGCombatPersonalExperience::Seal(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGWorldEvent& Terminal,FJsonObject& Payload,FString& Error)
{
    if (Battle.GetState().Status!=EOGTurnBattleStatus::Completed ||
        Terminal.EventType==TEXT("combat.encounter_started")) return true;
    TArray<FOGWorldEvent> Rows;
    if (!Gather(Store,Battle,Terminal,Rows,Error)) return false;
    if (Rows.IsEmpty()) return true;
    TArray<TSharedPtr<FJsonValue>> Seals;
    for (const auto& Row:Rows) Seals.Add(MakeShared<FJsonValueString>(PersonalChecksum(Row)));
    Payload.SetArrayField(PersonalExperienceSeals,MoveTemp(Seals));
    return true;
}

bool FOGCombatPersonalExperience::Publish(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGWorldEvent& Terminal,const FJsonObject& Payload,TSet<FOGEntityId>& Issued,FString& Error)
{
    Issued.Reset();
    if (!Payload.HasField(PersonalExperienceSeals)) return true; // An older result never earns a made-up new receipt.
    TArray<FOGWorldEvent> Rows;
    if (!Gather(Store,Battle,Terminal,Rows,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Seals=nullptr;
    if (!Payload.TryGetArrayField(PersonalExperienceSeals,Seals) || !Seals || Seals->Num()!=Rows.Num())
    { Error=TEXT("Personal evidence changed after terminal admission."); return false; }
    for (int32 Index=0;Index<Rows.Num();++Index)
    {
        const auto& Row=Rows[Index];
        const auto& Seal=(*Seals)[Index];
        if (!Seal || Seal->Type!=EJson::String || !Seal->AsString().Equals(PersonalChecksum(Row),ESearchCase::CaseSensitive))
        { Error=TEXT("The individual or contribution changed during combat settlement."); return false; }
        bool Exists=false; FOGWorldEvent Prior;
        if (!Store.TryReadWorldEvent(Row.EventId,Exists,Prior,Error)) return false;
        // The archive caller only publishes at the first new completion.
        // An existing personal row here would be an orphan, not a retry.
        if (Exists) { Error=TEXT("Personal experience already exists without its settled encounter history."); return false; }
        if (!Store.AppendWorldEvent(Row,Error)) return false;
        TSharedPtr<FJsonObject> Scope; FOGEntityId Viewer;
        if (!OGSovereigntyJson::Read(Row.PayloadJson,Scope,Error)) return false;
        if (OGSovereigntyJson::Id(Scope,TEXT("recap_ruler_id"),Viewer) && Viewer==Terminal.PrimaryEntity)
            Issued.Add(Row.PrimaryEntity);
    }
    return true;
}

bool FOGCombatPersonalExperience::Verify(IOGWorldStore& Store,const FOGWorldEvent& Event,
    const FOGEntityId& Subject,const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    using namespace OGSovereigntyJson;
    if (Event.EventType!=EventType()) return true;
    const auto Invalid=[&]()
    { Error=TEXT("Individual combat experience does not match the subject and original completed encounter."); return false; };
    FOGEntityId Actor,Life,Battle,Opening,Completion,Root;
    FString Schema,Identity,Version;
    if (!Payload || !Subject.IsValid() || Event.PrimaryEntity!=Subject || Event.bChronicleEligible ||
        Event.WorldTick<0 || !Payload->TryGetStringField(TEXT("schema"),Schema) || Schema!=PersonalExperienceSchema ||
        !Id(Payload,TEXT("subject_id"),Actor) || Actor!=Subject || !Id(Payload,TEXT("life_id"),Life) ||
        !Payload->TryGetStringField(TEXT("identity_id"),Identity) || !FOGContentId(Identity).IsValid() ||
        !Payload->TryGetStringField(TEXT("version_id"),Version) || !FOGContentId(Version).IsValid() ||
        !Id(Payload,TEXT("battle_id"),Battle) || !Id(Payload,TEXT("opening_event_id"),Opening) ||
        !Id(Payload,TEXT("completion_event_id"),Completion) || !Id(Payload,TEXT("root_cause_event_id"),Root) ||
        Root!=Completion || Completion==Opening || Opening!=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle) ||
        Event.EventId!=IdFor(Battle,Subject) || Event.RelatedEntities.Num()!=3 ||
        !Event.RelatedEntities.Contains(Battle) || !Event.RelatedEntities.Contains(Opening) ||
        !Event.RelatedEntities.Contains(Completion)) return Invalid();

    bool Found=false;
    FOGWorldEvent Start,Terminal;
    if (!Store.TryReadWorldEvent(Opening,Found,Start,Error)) return false;
    if (!Found || Start.EventId!=Opening || Start.EventType!=TEXT("combat.encounter_started") || !Start.PrimaryEntity.IsValid() ||
        Start.WorldTick<0 || Start.WorldTick>Event.WorldTick || !Start.RelatedEntities.Contains(Battle)) return Invalid();
    if (!Store.TryReadWorldEvent(Completion,Found,Terminal,Error)) return false;
    TSharedPtr<FJsonObject> End;
    double Status=-1; FOGEntityId Confirmed;
    if (!Found || Terminal.EventId!=Completion || !FOGCombatActionJournal::IsEncounterReceipt(Terminal.EventType) ||
        Terminal.PrimaryEntity!=Start.PrimaryEntity || Terminal.WorldTick!=Event.WorldTick ||
        !Terminal.RelatedEntities.Contains(Battle) || !Read(Terminal.PayloadJson,End,Error) ||
        !Id(End,TEXT("battle_id"),Confirmed) || Confirmed!=Battle ||
        !End->TryGetNumberField(TEXT("battle_status_after"),Status) ||
        Status!=static_cast<uint8>(EOGTurnBattleStatus::Completed) || !HasPersonalSeal(*End,Event)) return Invalid();
    bool Comparable=false,Earlier=false;
    if (!Store.WasEventAppendedBefore(Opening,Completion,Comparable,Earlier,Error)) return false;
    if (!Comparable || !Earlier) return Invalid();
    if (!Store.WasEventAppendedBefore(Completion,Event.EventId,Comparable,Earlier,Error)) return false;
    return (Comparable && Earlier) || Invalid();
}

bool FOGCombatPersonalExperience::Satisfies(const FOGAdvancementCombatExperience& Terms,
    const FJsonObject& Evidence,bool& Eligible,FString& Error)
{
    Eligible=false;
    const TSharedPtr<FJsonObject>* Amounts=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Skills=nullptr;
    FOGLargeNumber Direct,Periodic,Healing;
    bool OnlyTeam=false,Defeated=false;
    if (!Evidence.TryGetObjectField(TEXT("private_contribution"),Amounts) || !Amounts || !Amounts->IsValid() ||
        !PersonalAmount(**Amounts,TEXT("direct_damage_exact"),Direct) ||
        !PersonalAmount(**Amounts,TEXT("periodic_damage_exact"),Periodic) ||
        !PersonalAmount(**Amounts,TEXT("healing_exact"),Healing) ||
        !Evidence.TryGetBoolField(TEXT("only_standing_team"),OnlyTeam) ||
        !Evidence.TryGetBoolField(TEXT("personally_defeated"),Defeated) ||
        !Evidence.TryGetArrayField(TEXT("completed_skills"),Skills) || !Skills ||
        (Direct.IsZero() && Periodic.IsZero() && Healing.IsZero() && Skills->IsEmpty()))
    { Error=TEXT("The individual's combat record lost genuine performance evidence."); return false; }
    FString Encounter;
    if ((Terms.EncounterDefinition.IsValid() && (!Evidence.TryGetStringField(TEXT("encounter_definition_id"),Encounter) ||
        FOGContentId(Encounter)!=Terms.EncounterDefinition)) || (Terms.bRequireOnlyStandingTeam && !OnlyTeam) ||
        (Terms.bRequirePersonalDefeat && !Defeated) || FOGLargeNumber::Compare(Direct,Terms.MinimumDirectDamage)<0 ||
        FOGLargeNumber::Compare(Periodic,Terms.MinimumPeriodicDamage)<0 ||
        FOGLargeNumber::Compare(Healing,Terms.MinimumHealing)<0) return true;
    bool Matched=Terms.CompletedOwnSkill.IsEmpty();
    TSet<FOGContentId> Seen;
    for (const auto& Value:*Skills)
    {
        const auto Use=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FString Id,Author; int64 Sequence=-1;
        if (!Use || !Use->TryGetStringField(TEXT("skill_id"),Id) || !FOGContentId(Id).IsValid() ||
            Seen.Contains(FOGContentId(Id)) || !Use->TryGetStringField(TEXT("accepted_version_id"),Author) ||
            !FOGContentId(Author).IsValid() ||
            !OGSovereigntyJson::Integer(Use,TEXT("latest_sequence_exact"),Sequence,-1) || Sequence<0)
        { Error=TEXT("The individual's skill completion is malformed or repeated."); return false; }
        Seen.Add(FOGContentId(Id));
        Matched|=Terms.CompletedOwnSkill==FOGContentId(Id) &&
            (Terms.CompletedOwnVersion.IsEmpty() || Terms.CompletedOwnVersion==FOGContentId(Author));
    }
    Eligible=Matched;
    return true;
}
