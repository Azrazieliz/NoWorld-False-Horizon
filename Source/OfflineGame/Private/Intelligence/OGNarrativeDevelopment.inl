// Private to OGNarrativeAuthorshipService. The author supplies the motif,
// meaning, change in emphasis and cadence. These checks do not select a
// plot or score prose. They preserve what can actually be revisited, by whom,
// and on what evidence, across invocations and interrupted presentations.
namespace OGNarrativeDevelopment
{
struct FPosition
{
    FObject Marker,Line;
    int32 Ordinal=INDEX_NONE;
    int32 LineOrdinal=INDEX_NONE;
    FString Key,LineKey;
};

bool Resolve(const FObject& Document,const FString& Key,FPosition& Out,FString& Error)
{
    Out={};
    const FValues* Rows=nullptr;
    const FValues* Lines=nullptr;
    if (!Document || !Document->TryGetArrayField(TEXT("developments"),Rows) || !Rows ||
        !Document->TryGetArrayField(TEXT("lines"),Lines) || !Lines || !Token(Key)) return false;
    for (int32 Index=0;Index<Rows->Num();++Index)
    {
        const auto& Value=(*Rows)[Index]; FString Actual;
        if (!Value || Value->Type!=EJson::Object || !Value->AsObject()->TryGetStringField(TEXT("key"),Actual)) return false;
        if (!Key.Equals(Actual,ESearchCase::CaseSensitive)) continue;
        if (Out.Marker) { Error=TEXT("A thematic development must have one exact address."); return false; }
        Out.Key=Key; Out.Ordinal=Index; Out.Marker=Value->AsObject();
    }
    if (!Out.Marker || !Out.Marker->TryGetStringField(TEXT("line_key"),Out.LineKey) || !Token(Out.LineKey)) return false;
    for (int32 Index=0;Index<Lines->Num();++Index)
    {
        const auto& Value=(*Lines)[Index]; FString Actual;
        if (!Value || Value->Type!=EJson::Object || !Value->AsObject()->TryGetStringField(TEXT("key"),Actual)) return false;
        if (!Out.LineKey.Equals(Actual,ESearchCase::CaseSensitive)) continue;
        if (Out.Line) { Error=TEXT("The recalled line has more than one address."); return false; }
        Out.LineOrdinal=Index; Out.Line=Value->AsObject();
    }
    return Out.Line.IsValid();
}

FOGEntityId ClosureId(const FOGEntityId& Document,int32 Ordinal)
{ return Stable(TEXT("noworld:development-closure:")+Document.ToString()+TEXT(":")+LexToString(Ordinal)); }

// Closing a private compositional thread never marks a player discovery as
// completed. The index is a join to the actual new edition, not authority.
bool ClosedBy(IOGWorldStore& Store,const FOGEntityId& Document,const FObject& State,
    const FPosition& Prior,int64 Tick,FOGEntityId& Successor,FString& Error)
{
    Successor={};
    bool Found=false; FObject Address; int64 ClosedTick=0;
    if (!Read(Store,ClosureId(Document,Prior.Ordinal),TEXT("narrative_development_closed"),Address,Found,Error,&ClosedTick)) return false;
    if (!Found || ClosedTick>Tick) return true;
    const auto NextId=Id(Address,TEXT("successor_id"));
    FObject Next;
    FString Schema,PreviousKey,NextKey,Reference;
    int64 Created=0; FPosition Return;
    FOGWorldEvent Publication,Change,FollowUp;
    bool Ends=false;
    if (!Address->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.narrative-development-closure.v1") ||
        Id(Address,TEXT("document_id"))!=Document || !Address->TryGetStringField(TEXT("previous_key"),PreviousKey) ||
        !PreviousKey.Equals(Prior.Key,ESearchCase::CaseSensitive) ||
        Id(Address,TEXT("previous_receipt_id"))!=Id(State,TEXT("receipt_id")) ||
        !NextId.IsValid() || NextId==Document || !Address->TryGetStringField(TEXT("successor_key"),NextKey) ||
        !Read(Store,NextId,TEXT("narrative_document"),Next,Found,Error,&Created) || !Found || Created!=ClosedTick ||
        !VerifyDocument(Store,NextId,Next,Tick,Error) || Next->GetStringField(TEXT("scope"))!=State->GetStringField(TEXT("scope")) ||
        Id(Next,TEXT("receipt_id"))!=Id(Address,TEXT("successor_receipt_id")) ||
        !Resolve(Next,NextKey,Return,Error) || !Return.Marker->TryGetBoolField(TEXT("close_previous"),Ends) || !Ends ||
        Id(Return.Marker,TEXT("previous_document_id"))!=Document ||
        !Return.Marker->TryGetStringField(TEXT("previous_key"),Reference) || !Reference.Equals(PreviousKey,ESearchCase::CaseSensitive) ||
        Id(Return.Marker,TEXT("previous_receipt_id"))!=Id(State,TEXT("receipt_id")) ||
        !HasReference(Next,TEXT("evidence_event_ids"),Id(State,TEXT("receipt_id"))) ||
        !HasReference(Next,TEXT("evidence_event_ids"),Id(Return.Marker,TEXT("change_event_id"))) ||
        !Event(Store,Id(State,TEXT("receipt_id")),Tick,Publication,Error) ||
        !Event(Store,Id(Return.Marker,TEXT("change_event_id")),Tick,Change,Error) ||
        !Event(Store,Id(Next,TEXT("receipt_id")),Tick,FollowUp,Error) ||
        !OGNarrativeCausality::Precedes(Store,Publication,Change,Error) ||
        !OGNarrativeCausality::Precedes(Store,Change,FollowUp,Error))
    { if (Error.IsEmpty()) Error=TEXT("A thematic closure lost its actual earlier premise or later document."); return false; }
    Successor=FollowUp.EventId;
    return true;
}

// Reopen the live, exact assertion or testimony taught by *this line*.
// A later correction, forgotten belief or different source is not equivalent.
bool PersonallyLearned(IOGWorldStore& Store,const FOGEntityId& Document,const FOGEntityId& Viewer,
    const FPosition& Prior,const FOGEntityId& Claim,const FOGEntityId& Presentation,int64 Tick,
    FOGWorldEvent& Disclosure,FName& Channel,FString& Error)
{
    Disclosure={}; Channel=NAME_None;
    if (!Presentation.IsValid() || !HasReference(Prior.Line,TEXT("claim_refs"),Claim)) return true;
    const FName Key=HasReference(Prior.Line,TEXT("reported_claim_refs"),Claim)?
        FName(TEXT("narrative.testimony")):FName(TEXT("narrative.assertion"));
    bool Found=false,Visible=false; FOGKnowledgeFactRecord Fact;
    if (!Store.TryReadKnowledgeFact(Viewer,Key,Claim,Found,Fact,Error)) return false;
    if (!Found || Fact.OwnerEntityId!=Viewer || Fact.SourceEntityId!=Document || Fact.SubjectEntityId!=Claim ||
        Fact.FactKey!=Key || Fact.UpdatedWorldTick>Tick) return true;
    if (!FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Fact,Tick,Visible,Error)) return false;
    if (!Visible) return true;
    FOGWorldEvent Actual; FObject Body; FString LineKey;
    if (!Event(Store,Fact.SourceEventId,Tick,Actual,Error) || !Parse(Actual.PayloadJson,Body,Error)) return false;
    if (Id(Body,TEXT("presentation_receipt_id"))==Presentation &&
        Body->TryGetStringField(TEXT("line_id"),LineKey) && LineKey.Equals(Prior.LineKey,ESearchCase::CaseSensitive))
    { Disclosure=MoveTemp(Actual); Channel=Key; }
    return true;
}

bool Match(const FObject& Marker,const FOGWorldEvent& Cause)
{
    const FValues* Watch=nullptr;
    if (!Cause.EventId.IsValid() || !Marker->TryGetArrayField(TEXT("watch"),Watch) || !Watch) return false;
    if (Marker->HasField(TEXT("watch_subject_id")) && Id(Marker,TEXT("watch_subject_id"))!=Cause.PrimaryEntity) return false;
    return Watch->ContainsByPredicate([&](const auto& Item)
    {
        FString Name;
        return Item && Item->TryGetString(Name) && Token(Name) && FName(*Name)==Cause.EventType;
    });
}

bool PrecededCause(IOGWorldStore& Store,const FOGEntityId& Earlier,int64 EarlierTick,
    const FOGWorldEvent& Cause,bool& Before,FString& Error)
{
    Before=false;
    if (!Earlier.IsValid() || !Cause.EventId.IsValid() || Earlier==Cause.EventId ||
        EarlierTick<0 || EarlierTick>Cause.WorldTick) return true;
    bool Comparable=false;
    if (!Store.WasEventAppendedBefore(Earlier,Cause.EventId,Comparable,Before,Error)) return false;
    Before=Before && Comparable; // missing/reversed evidence is not a return opportunity
    return true;
}

// A subscription only nominates an earlier passage. It neither ends it nor
// entitles the audience to see a delayed disclosure.
bool Nominate(IOGWorldStore& Store,const FOGEntityId& Entity,const FObject& State,
    const FOGEntityId& Viewer,const FOGWorldEvent& Cause,int64 Tick,bool& Relevant,FString& Error)
{
    const FValues* Markers=nullptr;
    if (Relevant || !Cause.EventId.IsValid() || Id(State,TEXT("viewer_id"))!=Viewer ||
        !State->TryGetArrayField(TEXT("developments"),Markers) || !Markers) return true;
    for (const auto& Item:*Markers)
    {
        if (!Item || Item->Type!=EJson::Object) return false;
        const auto Marker=Item->AsObject();
        if (!Marker->GetBoolField(TEXT("continues")) || !Match(Marker,Cause)) continue;
        bool Earlier=false; int64 Created=0;
        if (!OGNarrativeCausality::Created(State,Created,Error) ||
            !PrecededCause(Store,Id(State,TEXT("receipt_id")),Created,Cause,Earlier,Error)) return false;
        if (!Earlier) return true;
        FPosition Prior; FString Key; FOGEntityId Closure;
        if (!Marker->TryGetStringField(TEXT("key"),Key) || !Resolve(State,Key,Prior,Error) ||
            !ClosedBy(Store,Entity,State,Prior,Tick,Closure,Error)) return false;
        if (!Closure.IsValid()) { Relevant=true; return true; }
    }
    return true;
}

bool Project(IOGWorldStore& Store,const FOGEntityId& Document,const FObject& Row,
    const FOGWorldEvent& Cause,int64 Tick,int64 Limit,int64& Bytes,bool& Complete,TSet<FString>& Claims,FString& Error)
{
    if (!Row->HasField(TEXT("developments"))) return true;
    const auto Viewer=Id(Row,TEXT("viewer_id"));
    const auto Publication=Id(Row,TEXT("receipt_id"));
    const FValues* Markers=nullptr;
    if (!Row->TryGetArrayField(TEXT("developments"),Markers) || !Markers) return false;
    bool Before=false; int64 Created=0;
    if (!OGNarrativeCausality::Created(Row,Created,Error) ||
        !PrecededCause(Store,Publication,Created,Cause,Before,Error)) return false;
    FValues History;
    int64 Extension=32;
    for (const auto& Item:*Markers)
    {
        if (!Item || Item->Type!=EJson::Object) return false;
        const auto Marker=Item->AsObject();
        FString Key; FPosition Prior; FOGEntityId Closure;
        if (!Marker->TryGetStringField(TEXT("key"),Key) || !Resolve(Row,Key,Prior,Error) ||
            !ClosedBy(Store,Document,Row,Prior,Tick,Closure,Error)) return false;
        const auto Subtext=Id(Marker,TEXT("subtext_claim_id"));
        if (Subtext.IsValid()) Claims.Add(Subtext.ToString());
        auto Entry=MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("key"),Key);
        Entry->SetStringField(TEXT("document_id"),Document.ToString());
        Entry->SetStringField(TEXT("publication_id"),Publication.ToString());
        Entry->SetStringField(TEXT("line_key"),Prior.LineKey);
        Entry->SetStringField(TEXT("viewer_id"),Viewer.ToString());
        Entry->SetBoolField(TEXT("player_only"),Row->GetBoolField(TEXT("player_only")));
        const bool Open=Marker->GetBoolField(TEXT("continues")) && !Closure.IsValid();
        Entry->SetBoolField(TEXT("open"),Open);
        if (Closure.IsValid()) Entry->SetStringField(TEXT("closed_by_receipt"),Closure.ToString());
        const bool Trigger=Open && Before && Match(Marker,Cause);
        Entry->SetBoolField(TEXT("matched_cause"),Trigger);
        if (Trigger) Entry->SetStringField(TEXT("matched_receipt_id"),Cause.EventId.ToString());
        FOGWorldEvent Presented;
        if (!OGNarrativeLineReceipt::Find(Store,Document,Viewer,Prior.LineOrdinal,Prior.LineKey,Publication,Tick,Presented,Error)) return false;
        FValues Learned;
        if (Presented.EventId.IsValid())
        {
            Entry->SetStringField(TEXT("presentation_receipt_id"),Presented.EventId.ToString());
            bool PresentedBefore=false;
            if (!PrecededCause(Store,Presented.EventId,Presented.WorldTick,Cause,PresentedBefore,Error)) return false;
            Entry->SetBoolField(TEXT("presented_before_cause"),PresentedBefore);
            if (!Row->GetBoolField(TEXT("player_only")))
            {
                for (const auto& Ref:Prior.Line->GetArrayField(TEXT("claim_refs")))
                {
                    FString Text; FGuid Guid;
                    if (!Ref || !Ref->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
                    FName Channel; FOGWorldEvent Disclosure;
                    if (!PersonallyLearned(Store,Document,Viewer,Prior,FOGEntityId(Guid),Presented.EventId,
                        Tick,Disclosure,Channel,Error)) return false;
                    if (!Disclosure.EventId.IsValid()) continue;
                    bool PersonalBefore=Disclosure.EventId==Cause.EventId;
                    if (!PersonalBefore && !PrecededCause(Store,Disclosure.EventId,Disclosure.WorldTick,Cause,PersonalBefore,Error)) return false;
                    auto Fact=MakeShared<FJsonObject>();
                    Fact->SetStringField(TEXT("claim_id"),Text);
                    Fact->SetStringField(TEXT("receipt_id"),Disclosure.EventId.ToString());
                    Fact->SetStringField(TEXT("channel"),Channel.ToString());
                    Fact->SetBoolField(TEXT("available_by_cause"),PersonalBefore);
                    Learned.Add(MakeShared<FJsonValueObject>(Fact));
                }
            }
        }
        Entry->SetArrayField(TEXT("personal_observations"),Learned);
        const int64 Extent=FTCHARToUTF8(*Encode(Entry)).Length()+1;
        if (Extent>Limit-Bytes-Extension) { Complete=false; continue; }
        Extension+=Extent; History.Add(MakeShared<FJsonValueObject>(Entry));
    }
    if (!History.IsEmpty()) { Row->SetArrayField(TEXT("development_history"),History); Bytes+=Extension; }
    return true;
}

bool OpenInMemory(const FObject& Memory,const FOGEntityId& Document,const FOGEntityId& Publication,
    const FString& Key,FObject& Out)
{
    Out.Reset();
    const FValues* Documents=nullptr;
    if (!Memory || !Memory->TryGetArrayField(TEXT("documents"),Documents) || !Documents) return false;
    for (const auto& Value:*Documents)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        const auto State=Value->AsObject(); const FValues* History=nullptr;
        if (Id(State,TEXT("id"))!=Document || Id(State,TEXT("receipt_id"))!=Publication) continue;
        if (!State->TryGetArrayField(TEXT("development_history"),History) || !History) return false;
        for (const auto& Record:*History)
        {
            FString PreviousKey; bool Open=false;
            if (!Record || Record->Type!=EJson::Object) return false;
            const auto Row=Record->AsObject();
            if (!Row->TryGetStringField(TEXT("key"),PreviousKey) || !PreviousKey.Equals(Key,ESearchCase::CaseSensitive)) continue;
            if (Out || !Row->TryGetBoolField(TEXT("open"),Open) || !Open ||
                Id(Row,TEXT("document_id"))!=Document || Id(Row,TEXT("publication_id"))!=Publication) return false;
            Out=Row;
        }
    }
    return Out.IsValid();
}

struct FClosure
{
    FOGEntityId Address;
    FObject State;
};

bool ContinueFrom(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FObject& Memory,
    const FOGEntityId& Document,const FObject& State,
    const FPosition& Current,const FObject& Accepted,int64 Tick,TArray<FClosure>& Closures,FString& Error)
{
    const auto& Item=Current.Marker;
    FString PriorKey,Basis;
    bool Closing=false;
    const auto PriorDocument=Id(Item,TEXT("previous_document_id"));
    const auto ReceiptId=Id(Item,TEXT("previous_receipt_id"));
    const auto ChangeId=Id(Item,TEXT("change_event_id"));
    FObject PriorState,Projected;
    FPosition Prior;
    FOGEntityId Closed;
    FOGWorldEvent Publication,Change;
    bool Found=false;
    if (!PriorDocument.IsValid() || Document==PriorDocument || !ReceiptId.IsValid() || !ChangeId.IsValid() ||
        !Item->TryGetStringField(TEXT("previous_key"),PriorKey) || !Token(PriorKey) ||
        !Item->TryGetStringField(TEXT("basis"),Basis) ||
        (Basis!=TEXT("private") && Basis!=TEXT("presented") && Basis!=TEXT("personal")) ||
        !Item->TryGetBoolField(TEXT("close_previous"),Closing) ||
        !HasReference(State,TEXT("evidence_event_ids"),ReceiptId) || !HasReference(State,TEXT("evidence_event_ids"),ChangeId) ||
        !OpenInMemory(Memory,PriorDocument,ReceiptId,PriorKey,Projected) ||
        !Read(Store,PriorDocument,TEXT("narrative_document"),PriorState,Found,Error) || !Found ||
        !VerifyDocument(Store,PriorDocument,PriorState,Tick,Error) || Id(PriorState,TEXT("receipt_id"))!=ReceiptId ||
        PriorState->GetStringField(TEXT("scope"))!=State->GetStringField(TEXT("scope")) ||
        !Resolve(PriorState,PriorKey,Prior,Error) || !Prior.Marker->GetBoolField(TEXT("continues")) || !ClosedBy(Store,PriorDocument,PriorState,Prior,Tick,Closed,Error) ||
        Closed.IsValid() || !Event(Store,ReceiptId,Tick,Publication,Error) || !Event(Store,ChangeId,Tick,Change,Error) ||
        !D.ObservedEventTypes.Contains(Change.EventType) || Change.EventType.ToString().StartsWith(TEXT("intelligence.")) ||
        Change.EventType==TEXT("narrative.presentation.advanced") || Change.EventType==TEXT("narrative.authored") ||
        !OGNarrativeCausality::Precedes(Store,Publication,Change,Error))
    { if (Error.IsEmpty()) Error=TEXT("A thematic return needs an open earlier passage and a genuine subsequent change."); return false; }
    const auto Viewer=Id(State,TEXT("viewer_id"));
    const bool PlayerOnly=State->GetBoolField(TEXT("player_only"));
    const bool PriorPlayerOnly=PriorState->GetBoolField(TEXT("player_only"));
    FOGWorldEvent Presented;
    if (Basis!=TEXT("private"))
    {
        if (Viewer!=Id(PriorState,TEXT("viewer_id")) || (PriorPlayerOnly && !PlayerOnly) ||
            !OGNarrativeLineReceipt::Find(Store,PriorDocument,Viewer,Prior.LineOrdinal,Prior.LineKey,
                ReceiptId,Tick,Presented,Error) || !Presented.EventId.IsValid() ||
            Presented.EventId!=Id(Projected,TEXT("presentation_receipt_id")) ||
            !OGNarrativeCausality::Precedes(Store,Presented,Change,Error))
        { if (Error.IsEmpty()) Error=TEXT("The recalled passage was not actually shown before the cited change."); return false; }
        Accepted->SetStringField(TEXT("prior_presentation_id"),Presented.EventId.ToString());
    }
    if (Basis==TEXT("personal"))
    {
        const auto Claim=Id(Item,TEXT("personal_claim_id"));
        FOGWorldEvent Disclosure; FName Channel;
        const FValues* Personal=nullptr;
        if (PlayerOnly || PriorPlayerOnly || !Claim.IsValid() ||
            !PersonallyLearned(Store,PriorDocument,Viewer,Prior,Claim,Presented.EventId,Tick,Disclosure,Channel,Error) ||
            !Disclosure.EventId.IsValid() || !Projected->TryGetArrayField(TEXT("personal_observations"),Personal) || !Personal ||
            !Personal->ContainsByPredicate([&](const auto& Reference)
            {
                return Reference && Reference->Type==EJson::Object && Id(Reference->AsObject(),TEXT("claim_id"))==Claim &&
                    Id(Reference->AsObject(),TEXT("receipt_id"))==Disclosure.EventId;
            }) || (Disclosure.EventId!=ChangeId && !OGNarrativeCausality::Precedes(Store,Disclosure,Change,Error)))
        { if (Error.IsEmpty()) Error=TEXT("A personal return needs the same person's still-accessible observation of that precise line."); return false; }
        Accepted->SetStringField(TEXT("prior_knowledge_receipt_id"),Disclosure.EventId.ToString());
        Accepted->SetStringField(TEXT("prior_knowledge_channel"),Channel.ToString());
    }
    else if (Item->HasField(TEXT("personal_claim_id"))) return false;
    // A prior concealed premise can inform a later line, but cannot create
    // a citation, grant speaker knowledge or convert ambiguity into fact.
    const auto EarlierSubtext=Id(Prior.Marker,TEXT("subtext_claim_id"));
    Accepted->SetBoolField(TEXT("references_earlier_subtext"),HasReference(Current.Line,TEXT("claim_refs"),EarlierSubtext));
    const auto Root=Id(Prior.Marker,TEXT("arc_id"));
    if (!Root.IsValid()) return false;
    Accepted->SetStringField(TEXT("arc_id"),Root.ToString());
    if (Closing)
    {
        const auto Index=ClosureId(PriorDocument,Prior.Ordinal);
        if (Closures.ContainsByPredicate([&](const auto& Entry){return Entry.Address==Index;}))
        { Error=TEXT("An earlier development cannot be closed by two simultaneous successors."); return false; }
        auto Address=MakeShared<FJsonObject>();
        Address->SetStringField(TEXT("schema"),TEXT("noworld.narrative-development-closure.v1"));
        Address->SetStringField(TEXT("document_id"),PriorDocument.ToString());
        Address->SetStringField(TEXT("previous_key"),PriorKey);
        Address->SetStringField(TEXT("previous_receipt_id"),ReceiptId.ToString());
        Address->SetStringField(TEXT("successor_id"),Document.ToString());
        Address->SetStringField(TEXT("successor_key"),Current.Key);
        Address->SetStringField(TEXT("successor_receipt_id"),Id(State,TEXT("receipt_id")).ToString());
        Address->SetStringField(TEXT("created_tick"),LexToString(Tick));
        Closures.Add({Index,Address});
    }
    return true;
}

template<typename TResolveClaim>
bool Admit(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FObject& Memory,
    const TMap<FString,FName>& Participants,const FOGEntityId& Document,const FObject& State,
    int64 Tick,TResolveClaim&& ResolveClaim,TArray<FClosure>& Closures,FString& Error)
{
    if (!State->HasField(TEXT("developments"))) return true;
    FValues Candidates,AcceptedRows;
    if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor || !Memory ||
        !Array(State,TEXT("developments"),Candidates,Error,true) || Candidates.Num()>D.MaximumAuthorshipRecords)
    { if (Error.IsEmpty()) Error=TEXT("Private compositional intent requires an admitted author context."); return false; }
    TSet<FString> Seen;
    for (const auto& Value:Candidates)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        const auto Item=Value->AsObject();
        FString Key;
        FPosition Current;
        if (!Keys(Item,{TEXT("key"),TEXT("line_key"),TEXT("motif"),TEXT("meaning"),TEXT("movement"),TEXT("scale"),
            TEXT("register"),TEXT("rhythm"),TEXT("watch"),TEXT("watch_subject_id"),TEXT("subtext_claim_ref"),
            TEXT("previous_document_id"),TEXT("previous_key"),TEXT("previous_receipt_id"),TEXT("change_event_id"),
            TEXT("basis"),TEXT("personal_claim_id"),TEXT("close_previous"),TEXT("continues")},Error) ||
            !Item->TryGetStringField(TEXT("key"),Key) || Seen.Contains(Key) || !Resolve(State,Key,Current,Error))
        { if (Error.IsEmpty()) Error=TEXT("Each development must refer to an actual line in the original document."); return false; }
        Seen.Add(Key);
        for (const TCHAR* Field:{TEXT("motif"),TEXT("meaning"),TEXT("movement"),TEXT("scale"),TEXT("register"),TEXT("rhythm")})
        {
            FString Text;
            if (!Item->TryGetStringField(Field,Text) || Text.TrimStartAndEnd().IsEmpty())
            { Error=TEXT("A compositional development is missing an authored dimension."); return false; }
        }
        bool Continues=false;
        if (!Item->TryGetBoolField(TEXT("continues"),Continues)) return false;
        FValues Watch;
        TSet<FName> Types;
        if (!Array(Item,TEXT("watch"),Watch,Error) || (!Continues && !Watch.IsEmpty())) return false;
        for (const auto& Watched:Watch)
        {
            FString Name;
            if (!Watched || !Watched->TryGetString(Name) || !Token(Name) ||
                !D.ObservedEventTypes.Contains(FName(*Name)) || Types.Contains(FName(*Name)))
            { Error=TEXT("A return cue must refer to a real event subscription of this author."); return false; }
            Types.Add(FName(*Name));
        }
        if (Item->HasField(TEXT("watch_subject_id")) &&
            (Watch.IsEmpty() || !Participants.Contains(Id(Item,TEXT("watch_subject_id")).ToString()))) return false;
        auto Accepted=Copy(Item);
        if (Item->HasField(TEXT("subtext_claim_ref")))
        {
            FString Reference; FOGEntityId Claim; FObject Actual;
            if (!Item->TryGetStringField(TEXT("subtext_claim_ref"),Reference) || !ResolveClaim(Reference,Claim,Actual) ||
                Actual->GetStringField(TEXT("scope"))!=D.AuthorshipScope.ToString()) return false;
            for (const auto& Row:State->GetArrayField(TEXT("lines")))
                if (HasReference(Row->AsObject(),TEXT("claim_refs"),Claim))
                { Error=TEXT("A directly cited statement is not concealed subtext in the same passage."); return false; }
            Accepted->RemoveField(TEXT("subtext_claim_ref"));
            Accepted->SetStringField(TEXT("subtext_claim_id"),Claim.ToString());
        }
        if (Item->HasField(TEXT("previous_document_id")))
        {
            if (!ContinueFrom(Store,D,Memory,Document,State,Current,Accepted,Tick,Closures,Error)) return false;
        }
        else
        {
            for (const TCHAR* Field:{TEXT("previous_key"),TEXT("previous_receipt_id"),TEXT("change_event_id"),
                TEXT("basis"),TEXT("personal_claim_id"),TEXT("close_previous")})
                if (Item->HasField(Field)) return false;
            const auto Arc=Stable(TEXT("noworld:development:")+Document.ToString()+TEXT(":")+LexToString(Current.Ordinal));
            Accepted->SetStringField(TEXT("arc_id"),Arc.ToString());
        }
        AcceptedRows.Add(MakeShared<FJsonValueObject>(Accepted));
    }
    State->SetArrayField(TEXT("developments"),MoveTemp(AcceptedRows));
    return true;
}
}
