// The externally meaningful CH namespace and identifier are opaque. WP09
// validates its spelling, exceptions, relationships and native object ids.
// Recheck the retained point-query and immutable local receipt at every use;
// this is not a second catalog, ID allocator or claim of current K01 ability.
namespace CharacterProof
{
FString Field(const FObject& O,const TCHAR* Key)
{ FString S; if (O) O->TryGetStringField(Key,S); return S; }
FOGEntityId Id(const FObject& O,const TCHAR* Key)
{ FGuid G; return FGuid::Parse(Field(O,Key),G) && G.IsValid()?FOGEntityId(G):FOGEntityId(); }
bool Same(const FString& A,const FString& B)
{ return A.Equals(B,ESearchCase::CaseSensitive); }
bool Fail(FString& Error,const TCHAR* Reason)
{ if (Error.IsEmpty()) Error=Reason; return false; }
bool Time(const FObject& O,const TCHAR* Key,int64& Tick)
{ const FString Value=Field(O,Key); return LexTryParseString(Tick,*Value) && Tick>=0 && Value==LexToString(Tick); }
FString Canonical(const FObject& Value)
{ return Encode(Ordered(MakeShared<FJsonValueObject>(Value))->AsObject()); }

bool Query(const FObject& Reply,const FObject& Report,const FString& Namespace,const FString& Revision,
    const FString& Hash,const FString& CanonicalId,FObject& Entry,FString& Error)
{
    bool Compute=false,Edit=true,Complete=false,Write=true;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; int32 Count=0;
    if (!Reply || !Report || Namespace.IsEmpty() || CanonicalId.IsEmpty() || !Hex(Revision) || !Hex(Hash) ||
        Field(Report,TEXT("protocol"))!=TEXT("asterion.native/1") || !Same(Field(Report,TEXT("namespace")),Namespace) ||
        !Same(Field(Report,TEXT("revision")),Revision) || !Same(Field(Report,TEXT("preservedBaselineSha256")),Hash) ||
        Field(Report,TEXT("authority"))!=TEXT("Authorized") || Field(Report,TEXT("profile"))!=TEXT("K07") ||
        !Report->TryGetBoolField(TEXT("compute"),Compute) || !Compute || !Report->TryGetBoolField(TEXT("edit"),Edit) || Edit ||
        !Same(Field(Reply,TEXT("namespace")),Namespace) || !Same(Field(Reply,TEXT("revision")),Revision) ||
        Field(Reply,TEXT("canonicalAuthority"))!=TEXT("pinned-signed-K07") ||
        Field(Reply,TEXT("state"))!=TEXT("available") || !Reply->TryGetNumberField(TEXT("count"),Count) || Count!=1 ||
        !Reply->TryGetBoolField(TEXT("complete"),Complete) || !Complete ||
        !Reply->TryGetBoolField(TEXT("ownerWrite"),Write) || Write || !Reply->HasTypedField<EJson::Null>(TEXT("next")) ||
        !Reply->TryGetArrayField(TEXT("entries"),Rows) || !Rows || Rows->Num()!=1 || !(*Rows)[0] ||
        (*Rows)[0]->Type!=EJson::Object)
        return Fail(Error,TEXT("The admitted signed K07 proof is not one complete read-only canonical query at the pinned revision."));
    Entry=(*Rows)[0]->AsObject();
    const auto Lifecycle=Field(Entry,TEXT("lifecycle")),Status=Field(Entry,TEXT("associationStatus"));
    if (!Same(Field(Entry,TEXT("canonicalNamespace")),TEXT("CH")) || !Same(Field(Entry,TEXT("canonicalId")),CanonicalId) ||
        !Same(Field(Entry,TEXT("identity")),CanonicalId) || Field(Entry,TEXT("kind"))!=TEXT("character") ||
        Field(Entry,TEXT("canonicalName")).IsEmpty() || Field(Entry,TEXT("object")).IsEmpty() ||
        !Hex(Field(Entry,TEXT("entryDigest"))) || !Entry->HasTypedField<EJson::Array>(TEXT("aliases")) ||
        !Entry->HasTypedField<EJson::Array>(TEXT("relationships")) ||
        !Entry->HasTypedField<EJson::Object>(TEXT("attributes")) || !Entry->HasTypedField<EJson::Array>(TEXT("evidence")) ||
        (Lifecycle!=TEXT("active") && Lifecycle!=TEXT("retired")) ||
        (Status!=TEXT("unassociated") && Status!=TEXT("associated") && Status!=TEXT("conflicted") && Status!=TEXT("unknown")))
        return Fail(Error,TEXT("The retained canonical entry is not the requested signed CH identity and lifecycle."));
    const FObject* Character=nullptr;
    if (Entry->TryGetObjectField(TEXT("character"),Character) && Character)
    {
        const auto Ref=Field(*Character,TEXT("namespace"));
        if (Ref.IsEmpty() || Ref==Namespace || Field(*Character,TEXT("object")).IsEmpty() ||
            !Hex(Field(*Character,TEXT("revision"))))
            return Fail(Error,TEXT("A retained native Character association must identify an independent exact source."));
    }
    else if (Status==TEXT("associated") || (Entry->HasField(TEXT("character")) && !Entry->HasTypedField<EJson::Null>(TEXT("character"))))
        return Fail(Error,TEXT("An asserted K01 association is not a native Character reference."));
    return true;
}

bool HasHistory(const FString& Text,const FString& Current,const FString& Previous,FString& Error)
{
    FObject History; const TArray<TSharedPtr<FJsonValue>>* Revisions=nullptr;
    if (!Decode(Text,History,Error) || !History->TryGetArrayField(TEXT("revisions"),Revisions) || !Revisions) return false;
    bool Ancestor=false,Head=false;
    for (const auto& Row:*Revisions)
    {
        if (!Row || Row->Type!=EJson::Object) return false;
        const FString Revision=Field(Row->AsObject(),TEXT("revision"));
        if (!Hex(Revision)) return false;
        Ancestor|=Revision==Previous; Head|=Revision==Current;
    }
    return Ancestor && Head;
}

bool Open(IOGWorldStore& Store,const FOGEntityId& Mapping,const FOGEntityId& ReceiptId,
    const FString& Namespace,const FString& CanonicalId,FObject& State,FOGCanonicalIdentityResolution& Result,FString& Error)
{
    Result={}; bool Found=false; FOGWorldEvent Receipt;
    if (!ReceiptId.IsValid() || Mapping!=ExternalId(Namespace,CanonicalId) ||
        !Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error) || !Found || Receipt.EventId!=ReceiptId ||
        Receipt.EventType!=TEXT("content.canonical_identity_linked") || Receipt.PrimaryEntity!=Mapping ||
        Receipt.bChronicleEligible || !Decode(Receipt.PayloadJson,State,Error))
        return Fail(Error,TEXT("The canonical Character mapping has no matching retained private receipt."));
    const auto Fingerprint=Field(State,TEXT("definition_fingerprint"));
    int64 Tick=0,First=0;
    if (Field(State,TEXT("schema"))!=TEXT("noworld.canonical-identity-link.v1") ||
        !Same(Field(State,TEXT("canonical_namespace")),TEXT("CH")) || !Same(Field(State,TEXT("authority_namespace")),Namespace) ||
        !Same(Field(State,TEXT("canonical_id")),CanonicalId) || Id(State,TEXT("mapping_receipt_id"))!=ReceiptId ||
        !Hex(Fingerprint) || Stable(Mapping.ToString()+TEXT(":source:")+Fingerprint)!=ReceiptId ||
        !Time(State,TEXT("updated_tick"),Tick) || Receipt.WorldTick!=Tick ||
        !Time(State,TEXT("first_admitted_tick"),First) || First>Tick ||
        !State->HasTypedField<EJson::Object>(TEXT("definition_provenance")) ||
        Field(State,TEXT("mapping_definition_snapshot")).IsEmpty())
        return Fail(Error,TEXT("A historical mapping does not attest its exact namespace, revision and source."));
    FString Attested; FObject Snapshot; const FObject* Provenance=nullptr;
    if (!Decode(Field(State,TEXT("mapping_definition_snapshot")),Snapshot,Error) ||
        !State->TryGetObjectField(TEXT("definition_provenance"),Provenance) || !Provenance ||
        !DefinitionDigest(Snapshot,*Provenance,Attested,Error) || !Same(Attested,Fingerprint))
        return Fail(Error,TEXT("The immutable mapping source and provenance no longer reproduce the admitted fingerprint."));
    FObject Reply,Report,Entry; const FObject* Saved=nullptr;
    const auto Revision=Field(State,TEXT("authority_revision")),Hash=Field(State,TEXT("authority_source_sha256"));
    if (!Decode(Field(State,TEXT("native_query_json")),Reply,Error) ||
        !Decode(Field(State,TEXT("native_capabilities_json")),Report,Error) ||
        !Query(Reply,Report,Namespace,Revision,Hash,CanonicalId,Entry,Error) ||
        !State->TryGetObjectField(TEXT("canonical_entry"),Saved) || !Saved || !Same(Canonical(*Saved),Canonical(Entry)))
        return Fail(Error,TEXT("The retained CH record differs from its admitted native query."));
    Result.AuthorityNamespace=Namespace; Result.AuthorityRevision=Revision; Result.AuthoritySourceSha256=Hash;
    Result.CanonicalCharacterId=CanonicalId; Result.MappingReceiptId=ReceiptId; Result.AdmittedTick=Tick;
    Result.EntryDigest=Field(Entry,TEXT("entryDigest")); Result.CanonicalObject=Field(Entry,TEXT("object"));
    Result.CanonicalName=Field(Entry,TEXT("canonicalName")); Result.Lifecycle=Field(Entry,TEXT("lifecycle"));
    Result.AssociationStatus=Field(Entry,TEXT("associationStatus"));
    Result.NoWorldIdentity=FOGContentId(Field(State,TEXT("noworld_identity_id")));
    Result.LinkDefinitionId=FOGContentId(Field(State,TEXT("definition_id")));
    Result.PreviousMappingReceiptId=Id(State,TEXT("previous_mapping_receipt_id"));
    if (!Result.NoWorldIdentity.IsValid() || !Result.LinkDefinitionId.IsValid() ||
        !State->HasTypedField<EJson::String>(TEXT("previous_mapping_receipt_id")) ||
        (!Field(State,TEXT("previous_mapping_receipt_id")).IsEmpty() && !Result.PreviousMappingReceiptId.IsValid()) ||
        (Result.PreviousMappingReceiptId==ReceiptId) || (!Result.PreviousMappingReceiptId.IsValid() && First!=Tick))
        return Fail(Error,TEXT("The retained identity mapping has invalid local ancestry."));
    Result.RequestedNoWorldIdentity=Result.NoWorldIdentity;
    Result.RequestedMappingReceiptId=ReceiptId;
    Result.RequestedAuthorityRevision=Revision; Result.RequestedEntryDigest=Result.EntryDigest;
    const FObject* Character=nullptr;
    if (Entry->TryGetObjectField(TEXT("character"),Character) && Character)
    {
        Result.AsterionAssociationJson=Encode(*Character);
        Result.CharacterObject=Field(*Character,TEXT("object"));
        Result.CharacterAuthority=Field(*Character,TEXT("namespace"));
        Result.CharacterRevision=Field(*Character,TEXT("revision"));
    }
    return true;
}

bool Head(IOGWorldStore& Store,const FObject& Current,const FString& Namespace,const FString& CanonicalId,
    FOGCanonicalIdentityResolution& Out,FString& Error)
{
    FObject Saved;
    if (!Open(Store,ExternalId(Namespace,CanonicalId),Id(Current,TEXT("mapping_receipt_id")),Namespace,CanonicalId,Saved,Out,Error) ||
        !Same(Canonical(Current),Canonical(Saved)))
    { Out={}; return Fail(Error,TEXT("The canonical identity index does not match its immutable receipt.")); }
    return true;
}

bool Previous(IOGWorldStore& Store,const FObject& Current,const FOGCanonicalIdentityResolution& Head,
    FObject& PreviousState,FOGCanonicalIdentityResolution& Older,FString& Error)
{
    if (!Open(Store,ExternalId(Head.AuthorityNamespace,Head.CanonicalCharacterId),Head.PreviousMappingReceiptId,
            Head.AuthorityNamespace,Head.CanonicalCharacterId,PreviousState,Older,Error)) return false;
    if (Older.LinkDefinitionId!=Head.LinkDefinitionId || Older.AdmittedTick>Head.AdmittedTick ||
        Field(Current,TEXT("first_admitted_tick"))!=Field(PreviousState,TEXT("first_admitted_tick")) ||
        (Older.AuthorityRevision!=Head.AuthorityRevision &&
            !HasHistory(Field(Current,TEXT("native_source_history_json")),Head.AuthorityRevision,Older.AuthorityRevision,Error)) ||
        (Older.AuthorityRevision==Head.AuthorityRevision && (Older.EntryDigest!=Head.EntryDigest ||
            Older.CanonicalObject!=Head.CanonicalObject)))
        return Fail(Error,TEXT("The local migration lacks its retained identity owner or signed source ancestry."));
    return true;
}
}
