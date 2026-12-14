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
    int64 Tick,bool& Present,FString& Error)
{
    Present=false;
    if (!Person.IsValid() || !Location.IsValid()) return true;
    bool Found=false; FOGWorldPresenceRecord Position;
    if (!Store.TryReadWorldPresence(Person,Found,Position,Error)) return false;
    if (!Found || !OGNarrativePlayerControl::PresentAt(Position,Person,Tick) || Position.LocationId!=Location) return true;
    FOGWorldIndividualView Life;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Person,Tick,Life,Error)) return false;
    Present=Life.EntityId==Person && Life.bAvailable;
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
