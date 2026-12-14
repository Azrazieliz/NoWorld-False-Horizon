// Initial authority is the ordinary local player creation transaction,
// never a generated biography, a historical return or a suggested identity.
bool PlayerOrigin(IOGWorldStore& Store,const FOGEntityId& Player,const FOGWorldEvent& Origin,bool& Verified,FString& Error)
{
    Verified=false;
    if (Origin.EventType!=TEXT("ruler.created") || Origin.PrimaryEntity!=Player || !Player.IsValid()) return true;
    FObject Body; FString Schema,Identity; bool Requested=false;
    if (!Parse(Origin.PayloadJson,Body,Error)) return false;
    if (!Body->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.player-origin.v1") ||
        !Body->TryGetStringField(TEXT("origin"),Identity) || Identity!=TEXT("player_self") ||
        !Body->TryGetBoolField(TEXT("opening_authorship_requested"),Requested) || !Requested) return true;
    bool Found=false; FOGEntityId Local;
    if (!FOGGate12LocalRulerBootstrap::TryLoad(Store,Found,Local,Error)) return false;
    Verified=Found && Local==Player;
    return true;
}

// Other people's conjectures remain conjectures. No authored truth can
// rewrite this player's actual origin or add facts to it by describing them
// inside the value of an otherwise valid predicate.
bool AdmitsOrigin(IOGWorldStore& Store,const FOGEntityId& Subject,const FObject& Item,
    const FValues& EvidenceRows,int64 Tick,FString& Error)
{
    bool Found=false; FOGEntityId Player;
    if (!FOGGate12LocalRulerBootstrap::TryLoad(Store,Found,Player,Error)) return false;
    if (!Found || Player!=Subject) return true;
    const FObject* Value=nullptr; FString Origin;
    if (Item->TryGetObjectField(TEXT("value"),Value) && Value && *Value && (*Value)->Values.Num()==1 &&
        (*Value)->TryGetStringField(TEXT("origin"),Origin) && Origin==TEXT("player_self"))
    {
        for (const auto& Ref:EvidenceRows)
        {
            FGuid Guid; FOGWorldEvent Actual; bool Verified=false;
            if (!Ref || !FGuid::Parse(Ref->AsString(),Guid) || !Event(Store,FOGEntityId(Guid),Tick,Actual,Error) ||
                !PlayerOrigin(Store,Player,Actual,Verified,Error)) return false;
            if (Verified) return true;
        }
    }
    Error=TEXT("A statement about the player's actual origin must retain the unaltered self-origin and its receipt.");
    return false;
}

bool OpeningParticipant(IOGWorldStore& Store,const FOGEntityId& Person,const FOGEntityId& Location,
    int64 Tick,FObject& Present,FString& Error)
{
    Present.Reset();
    if (!Person.IsValid() || !Location.IsValid()) return true;
    bool Found=false; FOGWorldPresenceRecord Position;
    if (!Store.TryReadWorldPresence(Person,Found,Position,Error)) return false;
    if (!Found || !OGNarrativePlayerControl::PresentAt(Position,Person,Tick) || Position.LocationId!=Location) return true;
    FName Kind; FString Raw; int64 Revision=0;
    if (!Store.TryReadEntity(Person,Found,Kind,Raw,Revision,Error)) return false;
    if (!Found || (Kind!=TEXT("ruler") && Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation"))) return true;
    FObject Entity;
    if (!Parse(Raw,Entity,Error)) return false;
    if (Entity->HasField(TEXT("diagnosticFixture"))) return true;
    FOGWorldIndividualView Life;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Person,Tick,Life,Error)) return false;
    if (Life.EntityId!=Person || Life.EntityKind!=Kind || !Life.bAvailable ||
        !Life.LifeId.IsValid() || Life.LocationId!=Location) return true;
    auto Row=MakeShared<FJsonObject>();
    Row->SetStringField(TEXT("id"),Person.ToString());
    Row->SetStringField(TEXT("kind"),Kind.ToString());
    Row->SetStringField(TEXT("life_id"),Life.LifeId.ToString());
    Row->SetStringField(TEXT("location_id"),Location.ToString());
    Row->SetStringField(TEXT("presence_tick"),LexToString(Position.UpdatedWorldTick));
    if (Life.OriginDefinitionId.IsValid()) Row->SetStringField(TEXT("origin_id"),Life.OriginDefinitionId.ToString());
    if (Kind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Person,Found,Copy,Error)) return false;
        if (!Found || Copy.ManifestationId!=Person || !Copy.IdentityId.IsValid() || !Copy.ActiveVersionId.IsValid() ||
            !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick) return true;
        Row->SetStringField(TEXT("identity_id"),Copy.IdentityId.ToString());
        Row->SetStringField(TEXT("version_id"),Copy.ActiveVersionId.ToString());
    }
    Present=Row;
    return true;
}

// Stage addresses belong only to the opening problem. Do not insert them
// into the general participant/target set, grant a command over anyone, or
// teach the player or an individual that these people have been present.
bool ProjectOpeningStage(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FObject& Snapshot,
    const FObject& Anchor,const FObject& Frame,int64 Tick,TArray<FOGEntityId>& Speakers,
    int32& Count,int64& Bytes,bool& Complete,FString& Error)
{
    Speakers.Reset();
    FValues Addresses,Here;
    Frame->SetArrayField(TEXT("present_subject_ids"),Addresses);
    Frame->SetArrayField(TEXT("stage_subjects"),Here);
    if (!Anchor) return true;
    const auto Location=Id(Anchor,TEXT("location_id"));
    // Leave a share of the current admission envelope for compatible media.
    // These are inspected opportunities; never a population or location cap.
    const int32 Remaining=FMath::Max(0,D.MaximumAuthorshipRecords-Count);
    const int32 Allowance=Remaining-Remaining/2;
    const int64 Budget=FMath::Max<int64>(0,D.MaximumAuthorshipBytes-Bytes);
    int64 Used=0;
    TSet<FOGEntityId> Examined;
    auto Add=[&](const FOGEntityId& Candidate)
    {
        if (!Candidate.IsValid() || Examined.Contains(Candidate)) return true;
        if (Speakers.Num()>=Allowance) { Complete=false; return true; }
        Examined.Add(Candidate);
        FObject Evidence;
        if (!OpeningParticipant(Store,Candidate,Location,Tick,Evidence,Error)) return false;
        if (!Evidence) return true;
        const int64 Extent=FTCHARToUTF8(*Encode(Evidence)).Length()+42;
        if (Extent>Budget-Budget/2-Used) { Complete=false; return true; }
        Used+=Extent;
        Speakers.Add(Candidate);
        Addresses.Add(MakeShared<FJsonValueString>(Candidate.ToString()));
        Here.Add(MakeShared<FJsonValueObject>(Evidence));
        return true;
    };
    if (!Add(Id(Anchor,TEXT("body_id")))) return false;
    const FValues* Participants=nullptr;
    if (Snapshot->TryGetArrayField(TEXT("participants"),Participants) && Participants)
        for (const auto& Value:*Participants)
        {
            if (!Value || Value->Type!=EJson::Object) return false;
            const auto Kind=Value->AsObject()->GetStringField(TEXT("kind"));
            if ((Kind==TEXT("ruler") || Kind==TEXT("npc") || Kind==TEXT("character_manifestation")) &&
                !Add(Id(Value->AsObject(),TEXT("id")))) return false;
        }
    if (Allowance>Speakers.Num() && D.MaximumContextFacts>0)
    {
        // Interleave materialized individuals and active Manifestations.
        // Seek only the occupied location; each row is then independently
        // reopened and joined to current life and availability.
        TArray<FOGEntityId> Individuals,Copies; FOGEntityId MoreIndividuals,MoreCopies;
        if (!Store.ListPresentEntityIdsPage(Location,TEXT("npc"),{},D.MaximumContextFacts,Individuals,MoreIndividuals,Error) ||
            !Store.ListPresentEntityIdsPage(Location,TEXT("character_manifestation"),{},D.MaximumContextFacts,Copies,MoreCopies,Error)) return false;
        if (MoreIndividuals.IsValid() || MoreCopies.IsValid()) Complete=false;
        for (int32 Index=0;Index<FMath::Max(Individuals.Num(),Copies.Num());++Index)
        {
            if (Speakers.Num()>=Allowance) { Complete=false; break; }
            if (Individuals.IsValidIndex(Index) && !Add(Individuals[Index])) return false;
            if (Copies.IsValidIndex(Index) && !Add(Copies[Index])) return false;
        }
    }
    else Complete=false;
    Count+=Speakers.Num(); Bytes+=Used;
    Frame->SetArrayField(TEXT("present_subject_ids"),Addresses);
    Frame->SetArrayField(TEXT("stage_subjects"),Here);
    return true;
}

// Material can be absent, and a text line then remains text. If a cue is
// specified it must be a projected, current source with this exact text and
// speaking participant. This is eligibility, not proof it will play.
bool OpeningDelivery(IOGWorldStore& Store,const FObject& Frame,const FObject& Line,const FObject& Binding,
    const FOGEntityId& Speaker,bool Placed,int64 Tick,bool& Compatible,FString& Error)
{
    Compatible=false;
    const FValues* Options=nullptr;
    if (!Frame || !Frame->TryGetArrayField(TEXT("cue_options"),Options) || !Options || !Binding) return true;
    const auto Source=Binding->GetStringField(TEXT("id"));
    const auto Key=Line->GetStringField(TEXT("key"));
    const auto Hash=FOGNarrativeDeliveryEvidence::TranscriptHash(Line->GetStringField(TEXT("text")));
    if (Hash.IsEmpty()) { Error=TEXT("The exact opening transcript could not be verified."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGNarrativePresentationDefinition>(Library->Resolve(
        UOGNarrativePresentationDefinition::SystemId(),FOGContentId(Source))):nullptr;
    if (!Definition) return true;
    for (const auto& Value:*Options)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        const auto Option=Value->AsObject();
        if (Option->GetStringField(TEXT("presentation_id"))!=Source ||
            Id(Option,TEXT("admission_id"))!=Id(Binding,TEXT("admission_id")) ||
            Option->GetStringField(TEXT("semantic_revision"))!=Binding->GetStringField(TEXT("semantic_revision")) ||
            !Option->GetStringField(TEXT("line_key")).Equals(Key,ESearchCase::CaseSensitive) ||
            !Option->GetStringField(TEXT("transcript_sha256")).Equals(Hash,ESearchCase::CaseSensitive)) continue;
        if (Speaker.IsValid() && !HasReference(Option,TEXT("speaker_ids"),Speaker)) continue;
        if (!Speaker.IsValid() && !Option->GetBoolField(TEXT("narrator"))) continue;
        for (const auto& Cue:Definition->Cues)
        {
            if (Cue.DialogueId.IsValid() || !Cue.CueId.ToString().Equals(Key,ESearchCase::CaseSensitive) ||
                !Cue.TranscriptSha256.Equals(Hash,ESearchCase::CaseSensitive) ||
                Cue.SpokenLanguage.ToString()!=Option->GetStringField(TEXT("spoken_language")) ||
                (!Placed && (Cue.Voice.bSpatial || Cue.bCameraEnabled))) continue;
            bool Same=false;
            if (!FOGNarrativeDeliveryEvidence::MatchesSpeakerAt(Store,Speaker,Cue,Tick,Same,Error)) return false;
            if (Same) { Compatible=true; return true; }
        }
    }
    return true;
}
