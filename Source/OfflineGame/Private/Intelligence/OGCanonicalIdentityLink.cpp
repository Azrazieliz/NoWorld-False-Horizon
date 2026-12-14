#include "Intelligence/OGCanonicalIdentityLink.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#include "JsonObjectConverter.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
bool Hex(const FString& Text)
{ if (Text.Len()!=64) return false; for (TCHAR C:Text) if (!((C>='0'&&C<='9')||(C>='a'&&C<='f'))) return false; return true; }
bool Source(const FOGIntelligenceSource& Value)
{
    FString Path=Value.ContentRelativePath; Path.ReplaceInline(TEXT("\\"),TEXT("/"));
    return !Path.IsEmpty() && FPaths::IsRelative(Path) && !Path.Contains(TEXT(":")) && !Path.Contains(TEXT("..")) &&
        !Value.Namespace.IsEmpty() && Hex(Value.Revision) && Hex(Value.Sha256);
}
FString Encode(const FObject& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Decode(const FString& Text,FObject& Object,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { if (Error.IsEmpty()) Error=TEXT("Canonical identity evidence is not an unambiguous object."); return false; } return true;
}
TSharedPtr<FJsonValue> Ordered(const TSharedPtr<FJsonValue>& Value)
{
    if (Value->Type==EJson::Object)
    {
        auto Result=MakeShared<FJsonObject>(); TArray<FString> Keys; Value->AsObject()->Values.GetKeys(Keys); Keys.Sort();
        for (const auto& Key:Keys) Result->SetField(Key,Ordered(Value->AsObject()->Values[Key])); return MakeShared<FJsonValueObject>(Result);
    }
    if (Value->Type==EJson::Array)
    { TArray<TSharedPtr<FJsonValue>> Rows; for (const auto& Row:Value->AsArray()) Rows.Add(Ordered(Row)); return MakeShared<FJsonValueArray>(Rows); }
    return Value;
}
FOGEntityId Stable(const FString& Text)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
FOGEntityId ExternalId(const FString& Namespace,const FString& Id)
{ return Stable(TEXT("noworld:canonical-identity:")+LexToString(Namespace.Len())+TEXT(":")+Namespace+TEXT(":CH:")+Id); }
FOGEntityId LocalId(const FOGContentId& Id) { return Stable(TEXT("noworld:canonical-identity-local:")+Id.ToString()); }
bool Read(IOGWorldStore& Store,const FOGEntityId& Id,FName Wanted,FObject& Out,bool& Found,FString& Error)
{
    FName Kind; FString Text; int64 Tick=0;
    if (!Store.TryReadEntity(Id,Found,Kind,Text,Tick,Error)) return false;
    if (!Found) { Out=MakeShared<FJsonObject>(); return true; }
    if (Kind!=Wanted) { Error=TEXT("A canonical identity index conflicts with an existing entity."); return false; }
    return Decode(Text,Out,Error);
}
bool DefinitionDigest(const FObject& Data,const FObject& Provenance,FString& Out,FString& Error)
{
    Data->SetObjectField(TEXT("published_provenance"),Provenance);
    auto Crypto=IPlatformCrypto::Get().CreateContext();
    if (!Crypto) { Error=TEXT("Canonical identity source hashing is unavailable."); return false; }
    auto Hash=Crypto->CreateSHA256Hasher(); FTCHARToUTF8 Bytes(*Encode(Ordered(MakeShared<FJsonValueObject>(Data))->AsObject())); uint8 Digest[32];
    if (Hash.Init()!=EPlatformCryptoResult::Success ||
        Hash.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()))!=EPlatformCryptoResult::Success ||
        Hash.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success)
    { Error=TEXT("Canonical identity source hashing failed."); return false; }
    Out=BytesToHex(Digest,32).ToLower(); return true;
}
bool Fingerprint(IOGWorldStore& Store,FOGOptionalPackageHost* Host,UOGCanonicalIdentityLinkDefinition& Definition,
    FString& Out,FObject& Provenance,FString& Error,TUniquePtr<FOGDefinitionConsumerLease>* Lease=nullptr)
{
    FString Text; FObject Data;
    if (!Definition.ValidateDefinition(Error) || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,Definition,Host,Provenance,Error,Lease) ||
        !FJsonObjectConverter::UStructToJsonObjectString(Definition.GetClass(),&Definition,Text,0,0) || !Decode(Text,Data,Error)) return false;
    return DefinitionDigest(Data,Provenance,Out,Error);
}
#include "OGCanonicalIdentityProof.inl"

}

bool UOGCanonicalIdentityLinkDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    FObject Keys;
    if (!NoWorldIdentity.IsValid() || !Source(AuthoritySource) || CanonicalCharacterId.IsEmpty() || CanonicalCharacterId.Len()>1024 ||
        !Decode(TrustedKeysJson,Keys,Error) || (!PreviousAuthorityRevision.IsEmpty() && !Hex(PreviousAuthorityRevision)) ||
        (!PreviousNoWorldIdentity.IsEmpty() && !PreviousNoWorldIdentity.IsValid()) ||
        (PreviousNoWorldIdentity.IsValid() && PreviousNoWorldIdentity==NoWorldIdentity) || MaximumHistoryRevisions<=0 || MaximumHistoryRevisions>100000)
    { Error=TEXT("A shared character link requires its exact NoWorld Identity, existing K07 identifier and trusted immutable source."); return false; }
    TSet<FString> Pins; Pins.Add(AuthoritySource.Namespace+TEXT("@")+AuthoritySource.Revision);
    for (const auto& Dependency:DependenciesSources)
    {
        const FString Key=Dependency.Namespace+TEXT("@")+Dependency.Revision;
        if (!Source(Dependency) || Pins.Contains(Key)) { Error=TEXT("A canonical identity source dependency is invalid or duplicated."); return false; }
        Pins.Add(Key);
    }
    FOGAsterionExecutionGrant Grant; Grant.Work=ExecutionWork; Grant.ReadBytes=ExecutionReadBytes;
    Grant.OutputBytes=ExecutionOutputBytes; Grant.MemoryBytes=ExecutionMemoryBytes; return Grant.Validate(Error);
}
void UOGCanonicalIdentityLinkDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); FOGDefinitionReference Identity;
    Identity.System=TEXT("character_identity"); Identity.Id=NoWorldIdentity; Out.Add(Identity);
}
bool UOGCanonicalIdentityLinkDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    const auto* Identity=Cast<UOGCharacterIdentityAsset>(Resolve(TEXT("character_identity"),NoWorldIdentity));
    if (!Identity || Identity->Identity.IdentityId!=NoWorldIdentity)
    { Error=TEXT("A shared character link must resolve its actual NoWorld Character Identity, never a Version or Manifestation."); return false; }
    return Identity->ValidateDefinition(Error);
}

void FOGCanonicalIdentityLinkService::ListCandidates(TArray<FOGContentId>& Out) const
{
    Out.Reset();
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return;
    TArray<UDataAsset*> Assets;
    Library->List(UOGCanonicalIdentityLinkDefinition::DefinitionSystem(),UOGCanonicalIdentityLinkDefinition::StaticClass(),Assets);
    Out.Reserve(Assets.Num());
    for (UDataAsset* Asset:Assets) Out.Add(CastChecked<UOGCanonicalIdentityLinkDefinition>(Asset)->DefinitionId);
    Out.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
}

bool FOGCanonicalIdentityLinkService::ListPending(TArray<FOGContentId>& Out,FString& Error) const
{
    Out.Reset(); auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<UDataAsset*> Assets; Library->List(UOGCanonicalIdentityLinkDefinition::DefinitionSystem(),UOGCanonicalIdentityLinkDefinition::StaticClass(),Assets);
    for (UDataAsset* Asset:Assets)
    {
        auto* Definition=CastChecked<UOGCanonicalIdentityLinkDefinition>(Asset); FString Current; FObject Provenance;
        if (!Fingerprint(Store,Host,*Definition,Current,Provenance,Error)) return false;
        bool Found=false; FObject State;
        if (!Read(Store,ExternalId(Definition->AuthoritySource.Namespace,Definition->CanonicalCharacterId),TEXT("canonical_identity_link"),State,Found,Error)) return false;
        FString Previous; State->TryGetStringField(TEXT("definition_fingerprint"),Previous);
        if (!Found || Previous!=Current) Out.Add(Definition->DefinitionId);
    }
    Out.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();}); return true;
}

bool FOGCanonicalIdentityLinkService::Prepare(const FOGContentId& Id,int64 ProcessMemoryBytes,
    FOGPreparedCanonicalIdentityLink& Out,FString& Error,bool* bPending)
{
    if (bPending) *bPending=false;
    Out={}; auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGCanonicalIdentityLinkDefinition>(Library->Resolve(UOGCanonicalIdentityLinkDefinition::DefinitionSystem(),Id)):nullptr;
    if (!Definition) { Error=TEXT("The explicit canonical identity mapping source is unavailable."); return false; }
    FObject Provenance;
    if (!Fingerprint(Store,Host,*Definition,Out.DefinitionFingerprint,Provenance,Error,&Out.Consumer)) return false;
    Out.Definition.Reset(Definition); Out.ProvenanceJson=Encode(Provenance);
    auto& Invocation=Out.Invocation; Invocation.ProcessMemoryBytes=ProcessMemoryBytes;
    Invocation.InputsJson=TEXT("{}"); Invocation.TrustedKeysJson=Definition->TrustedKeysJson;
    Invocation.Grant.Work=Definition->ExecutionWork; Invocation.Grant.ReadBytes=Definition->ExecutionReadBytes;
    Invocation.Grant.OutputBytes=Definition->ExecutionOutputBytes; Invocation.Grant.MemoryBytes=Definition->ExecutionMemoryBytes;
    Invocation.MaximumHistoryRevisions=Definition->MaximumHistoryRevisions;
    FObject Prior; bool HasPrior=false;
    if (!Read(Store,ExternalId(Definition->AuthoritySource.Namespace,Definition->CanonicalCharacterId),TEXT("canonical_identity_link"),Prior,HasPrior,Error)) return false;
    FString Previous;
    if (bPending && HasPrior && Prior->TryGetStringField(TEXT("definition_fingerprint"),Previous) && Previous==Out.DefinitionFingerprint)
    { Out={}; return true; }
    if (HasPrior && Prior->TryGetStringField(TEXT("authority_revision"),Previous) && Previous!=Definition->AuthoritySource.Revision)
    {
        if (Definition->PreviousAuthorityRevision!=Previous)
        { Error=TEXT("The canonical identity revision must name its actual retained predecessor before querying a replacement."); return false; }
        Invocation.RequiredAncestorRevision=Previous;
    }
    auto Bind=[&](const FOGIntelligenceSource& Source,FOGAsterionPinnedSource& Target)
    {
        Target.Namespace=Source.Namespace; Target.Revision=Source.Revision; Target.Sha256=Source.Sha256;
        Target.Path=FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectContentDir(),Source.ContentRelativePath));
        return Out.Consumer->ValidateContentFile(Target.Path,true,Error);
    };
    if (!Bind(Definition->AuthoritySource,Invocation.Source)) return false;
    for (const auto& Source:Definition->DependenciesSources)
    { FOGAsterionPinnedSource Target; if (!Bind(Source,Target)) return false; Invocation.Dependencies.Add(Target); }
    if (bPending) *bPending=true;
    return true;
}

bool FOGCanonicalIdentityLinkService::Admit(const FOGPreparedCanonicalIdentityLink& P,const FOGAsterionInvocationResult& Proof,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || Tick<0 || !P.Definition.IsValid() || !P.Consumer || !P.Consumer->ValidateResidency(Error) ||
        !Proof.bSucceeded || Proof.bCancelled)
    { if (Error.IsEmpty()) Error=TEXT("Canonical identity admission requires a real live signed-source proof and canonical transaction."); return false; }
    const auto& D=*P.Definition; FString Actual; FObject Provenance;
    if (!Fingerprint(Store,Host,*P.Definition,Actual,Provenance,Error) || Actual!=P.DefinitionFingerprint)
    { if (Error.IsEmpty()) Error=TEXT("The canonical identity mapping source changed before admission."); return false; }
    FObject Reply,Capabilities;
    if (!Decode(Proof.ReplyJson,Reply,Error) || !Decode(Proof.CapabilitiesJson,Capabilities,Error)) return false;
    const auto& Namespace=D.AuthoritySource.Namespace;
    const auto& Revision=D.AuthoritySource.Revision;
    const auto& CanonicalId=D.CanonicalCharacterId;
    FObject Entry;
    if (!CharacterProof::Same(P.Invocation.Source.Namespace,Namespace) ||
        !CharacterProof::Same(P.Invocation.Source.Revision,Revision) ||
        !CharacterProof::Same(P.Invocation.Source.Sha256,D.AuthoritySource.Sha256) ||
        !CharacterProof::Query(Reply,Capabilities,Namespace,Revision,D.AuthoritySource.Sha256,CanonicalId,Entry,Error))
        return CharacterProof::Fail(Error,TEXT("The proof does not match the live immutable Character authority."));
    const auto Mapping=ExternalId(Namespace,CanonicalId); FObject State; bool Found=false;
    if (!Read(Store,Mapping,TEXT("canonical_identity_link"),State,Found,Error)) return false;
    FString PreviousRevision,PreviousLocal,PreviousDefinition,PreviousFingerprint,PreviousReceipt;
    State->TryGetStringField(TEXT("authority_revision"),PreviousRevision); State->TryGetStringField(TEXT("noworld_identity_id"),PreviousLocal);
    State->TryGetStringField(TEXT("definition_id"),PreviousDefinition); State->TryGetStringField(TEXT("definition_fingerprint"),PreviousFingerprint);
    State->TryGetStringField(TEXT("mapping_receipt_id"),PreviousReceipt);
    if (Found)
    {
        FOGCanonicalIdentityResolution Prior; bool Matched=false;
        if (!ResolveExternal(Namespace,CanonicalId,Matched,Prior,Error) || !Matched ||
            Prior.MappingReceiptId!=CharacterProof::Id(State,TEXT("mapping_receipt_id")))
            return CharacterProof::Fail(Error,TEXT("The current Character index changed or no longer resolves its admitted source."));
        if (Prior.AdmittedTick>Tick)
            return CharacterProof::Fail(Error,TEXT("An identity mapping cannot be updated before its retained predecessor."));
        if (Prior.AuthorityRevision==Revision &&
            (Prior.EntryDigest!=CharacterProof::Field(Entry,TEXT("entryDigest")) ||
             !CharacterProof::Same(Prior.CanonicalObject,CharacterProof::Field(Entry,TEXT("object")))))
            return CharacterProof::Fail(Error,TEXT("Two different Character records claim the same exact CH revision."));
        if (PreviousFingerprint==P.DefinitionFingerprint)
            return Prior.NoWorldIdentity==D.NoWorldIdentity && Prior.LinkDefinitionId==D.DefinitionId;
    }
    if (Found && PreviousDefinition!=D.DefinitionId.ToString())
    { Error=TEXT("Two independently installed mapping definitions claim the same external character identity."); return false; }
    if (Found && PreviousRevision!=Revision && D.PreviousAuthorityRevision!=PreviousRevision)
    { Error=TEXT("A canonical authority update must explicitly preserve its actual retained predecessor revision."); return false; }
    if (Found && PreviousRevision!=Revision)
    {
        if (P.Invocation.RequiredAncestorRevision!=PreviousRevision ||
            !CharacterProof::HasHistory(Proof.SourceHistoryJson,Revision,PreviousRevision,Error))
        { Error=TEXT("The replacement authority did not prove the actual retained revision in its signed source history."); return false; }
    }
    if (Found && PreviousLocal!=D.NoWorldIdentity.ToString() && D.PreviousNoWorldIdentity.ToString()!=PreviousLocal)
    { Error=TEXT("A NoWorld Identity reference migration requires its exact existing mapped predecessor."); return false; }
    if (!Found && D.PreviousNoWorldIdentity.IsValid())
    { Error=TEXT("A reference migration cannot manufacture a missing predecessor mapping."); return false; }
    FObject Local; bool LocalFound=false;
    if (!Read(Store,LocalId(D.NoWorldIdentity),TEXT("canonical_identity_local"),Local,LocalFound,Error)) return false;
    FString Bound;
    if (LocalFound && (!Found || !Local->TryGetStringField(TEXT("mapping_id"),Bound) || Bound!=Mapping.ToString() ||
        CharacterProof::Field(Local,TEXT("identity_id"))!=D.NoWorldIdentity.ToString() ||
        !CharacterProof::Same(CharacterProof::Field(Local,TEXT("authority_namespace")),Namespace) ||
        !CharacterProof::Same(CharacterProof::Field(Local,TEXT("canonical_id")),CanonicalId)))
    { Error=TEXT("This NoWorld Character Identity already belongs to a different canonical source; automatic merging is prohibited."); return false; }
    if (LocalFound && PreviousLocal!=D.NoWorldIdentity.ToString())
    {
        FOGCanonicalIdentityResolution Historical; bool AliasFound=false;
        if (!ResolveLocal(D.NoWorldIdentity,AliasFound,Historical,Error) || !AliasFound || !Historical.bHistoricalLocalAlias)
            return CharacterProof::Fail(Error,TEXT("A restored Character alias must have its original retained ancestry."));
    }
    if (Found && PreviousLocal==D.NoWorldIdentity.ToString() && !LocalFound)
        return CharacterProof::Fail(Error,TEXT("The retained Character mapping lost its local index."));
    const auto ReceiptId=Stable(Mapping.ToString()+TEXT(":source:")+P.DefinitionFingerprint);
    State->SetStringField(TEXT("schema"),TEXT("noworld.canonical-identity-link.v1"));
    State->SetStringField(TEXT("authority_namespace"),Namespace); State->SetStringField(TEXT("authority_revision"),Revision);
    State->SetStringField(TEXT("canonical_namespace"),TEXT("CH")); State->SetStringField(TEXT("canonical_id"),CanonicalId);
    State->SetStringField(TEXT("noworld_identity_id"),D.NoWorldIdentity.ToString()); State->SetStringField(TEXT("definition_id"),D.DefinitionId.ToString());
    State->SetStringField(TEXT("definition_fingerprint"),P.DefinitionFingerprint); State->SetObjectField(TEXT("definition_provenance"),Provenance);
    State->SetObjectField(TEXT("canonical_entry"),Entry); State->SetStringField(TEXT("native_query_json"),Proof.ReplyJson);
    State->SetStringField(TEXT("native_capabilities_json"),Proof.CapabilitiesJson);
    State->SetStringField(TEXT("authority_source_sha256"),D.AuthoritySource.Sha256);
    State->RemoveField(TEXT("native_source_history_json"));
    if (!Proof.SourceHistoryJson.IsEmpty()) State->SetStringField(TEXT("native_source_history_json"),Proof.SourceHistoryJson);
    FString MappingDefinition;
    if (!FJsonObjectConverter::UStructToJsonObjectString(D.GetClass(),&D,MappingDefinition,0,0)) return false;
    State->SetStringField(TEXT("mapping_definition_snapshot"),MappingDefinition);
    State->SetStringField(TEXT("mapping_receipt_id"),ReceiptId.ToString()); State->SetStringField(TEXT("previous_mapping_receipt_id"),PreviousReceipt);
    State->SetStringField(TEXT("updated_tick"),LexToString(Tick));
    if (!Found) State->SetStringField(TEXT("first_admitted_tick"),LexToString(Tick));
    Local->SetStringField(TEXT("schema"),TEXT("noworld.canonical-identity-local.v1"));
    Local->SetStringField(TEXT("identity_id"),D.NoWorldIdentity.ToString()); Local->SetStringField(TEXT("mapping_id"),Mapping.ToString());
    Local->SetStringField(TEXT("mapping_receipt_id"),ReceiptId.ToString());
    Local->SetStringField(TEXT("authority_namespace"),Namespace); Local->SetStringField(TEXT("canonical_id"),CanonicalId);
    FOGWorldEvent Event; Event.EventId=ReceiptId; Event.EventType=TEXT("content.canonical_identity_linked"); Event.PrimaryEntity=Mapping;
    Event.WorldTick=Tick; Event.PayloadJson=Encode(State); Event.bChronicleEligible=false;
    // Historical local index entries remain aliases. No Manifestation, Version,
    // progression, biography, ownership or original individual record changes.
    return Store.UpsertEntity(Mapping,TEXT("canonical_identity_link"),Tick,Encode(State),Error) &&
        Store.UpsertEntity(LocalId(D.NoWorldIdentity),TEXT("canonical_identity_local"),Tick,Encode(Local),Error) && Store.AppendWorldEvent(Event,Error);
}

bool FOGCanonicalIdentityLinkService::ResolveExternal(const FString& Namespace,const FString& CanonicalId,
    bool& Found,FOGCanonicalIdentityResolution& Out,FString& Error) const
{
    Found=false; Out={}; FObject State; bool Exists=false;
    if (Namespace.IsEmpty() || CanonicalId.IsEmpty()) return true;
    const auto Mapping=ExternalId(Namespace,CanonicalId);
    if (!Read(Store,Mapping,TEXT("canonical_identity_link"),State,Exists,Error)) return false;
    if (!Exists) return true;
    FOGCanonicalIdentityResolution Current;
    if (!CharacterProof::Head(Store,State,Namespace,CanonicalId,Current,Error)) return false;
    FObject Index;
    if (!Read(Store,LocalId(Current.NoWorldIdentity),TEXT("canonical_identity_local"),Index,Exists,Error)) return false;
    if (!Exists || CharacterProof::Field(Index,TEXT("schema"))!=TEXT("noworld.canonical-identity-local.v1") ||
        CharacterProof::Field(Index,TEXT("identity_id"))!=Current.NoWorldIdentity.ToString() ||
        CharacterProof::Id(Index,TEXT("mapping_id"))!=Mapping ||
        !CharacterProof::Same(CharacterProof::Field(Index,TEXT("authority_namespace")),Namespace) ||
        !CharacterProof::Same(CharacterProof::Field(Index,TEXT("canonical_id")),CanonicalId) ||
        (Index->HasField(TEXT("mapping_receipt_id")) &&
            CharacterProof::Id(Index,TEXT("mapping_receipt_id"))!=Current.MappingReceiptId))
        return CharacterProof::Fail(Error,TEXT("The current CH identity no longer has its exact matching local index."));
    Found=true; Out=MoveTemp(Current); return true;
}

bool FOGCanonicalIdentityLinkService::ResolveAtReceipt(const FString& Namespace,const FString& CanonicalId,
    const FString& Revision,const FOGEntityId& ReceiptId,bool& Found,FOGCanonicalIdentityResolution& Out,FString& Error) const
{
    Found=false; Out={};
    if (Namespace.IsEmpty() || CanonicalId.IsEmpty() || !Hex(Revision) || !ReceiptId.IsValid()) return true;
    FOGCanonicalIdentityResolution Current;
    bool Exists=false;
    if (!ResolveExternal(Namespace,CanonicalId,Exists,Current,Error)) return false;
    if (!Exists) return true;
    if (Current.MappingReceiptId==ReceiptId)
    {
        if (Current.AuthorityRevision==Revision) { Found=true; Out=MoveTemp(Current); }
        return true;
    }
    // A standalone receipt does not establish that it belongs to this
    // succession. Walk exact predecessor links, never timestamps or names.
    const auto Mapping=ExternalId(Namespace,CanonicalId);
    FObject State;
    if (!Read(Store,Mapping,TEXT("canonical_identity_link"),State,Exists,Error) || !Exists ||
        CharacterProof::Id(State,TEXT("mapping_receipt_id"))!=Current.MappingReceiptId)
        return CharacterProof::Fail(Error,TEXT("A canonical identity head changed while reopening its historical record."));
    TSet<FOGEntityId> Seen;
    while (Current.PreviousMappingReceiptId.IsValid())
    {
        if (Seen.Contains(Current.MappingReceiptId))
            return CharacterProof::Fail(Error,TEXT("The canonical Character receipt history contains a cycle."));
        Seen.Add(Current.MappingReceiptId);
        FObject Before; FOGCanonicalIdentityResolution Prior;
        if (!CharacterProof::Previous(Store,State,Current,Before,Prior,Error)) return false;
        if (Prior.MappingReceiptId==ReceiptId)
        {
            if (Prior.AuthorityRevision==Revision)
            { Prior.bHistoricalAuthority=true; Out=MoveTemp(Prior); Found=true; }
            return true;
        }
        State=MoveTemp(Before); Current=MoveTemp(Prior);
    }
    return true;
}

bool FOGCanonicalIdentityLinkService::ResolveLocal(const FOGContentId& Identity,bool& Found,
    FOGCanonicalIdentityResolution& Out,FString& Error) const
{
    Found=false; Out={}; FObject Index; bool Exists=false;
    if (!Identity.IsValid()) return true;
    if (!Read(Store,LocalId(Identity),TEXT("canonical_identity_local"),Index,Exists,Error)) return false;
    if (!Exists) return true;
    const FString Namespace=CharacterProof::Field(Index,TEXT("authority_namespace"));
    const FString CanonicalId=CharacterProof::Field(Index,TEXT("canonical_id"));
    const auto Mapping=ExternalId(Namespace,CanonicalId);
    if (CharacterProof::Field(Index,TEXT("schema"))!=TEXT("noworld.canonical-identity-local.v1") ||
        CharacterProof::Field(Index,TEXT("identity_id"))!=Identity.ToString() ||
        CharacterProof::Id(Index,TEXT("mapping_id"))!=Mapping)
        return CharacterProof::Fail(Error,TEXT("This local identity index belongs to a different authority or identity."));
    FOGCanonicalIdentityResolution Head;
    if (!ResolveExternal(Namespace,CanonicalId,Exists,Head,Error)) return false;
    if (!Exists) return CharacterProof::Fail(Error,TEXT("A historical identity alias lost its actual external mapping."));
    if (Identity!=Head.NoWorldIdentity)
    {
        FObject State;
        if (!Read(Store,Mapping,TEXT("canonical_identity_link"),State,Exists,Error) || !Exists ||
            CharacterProof::Id(State,TEXT("mapping_receipt_id"))!=Head.MappingReceiptId)
            return CharacterProof::Fail(Error,TEXT("The current identity mapping changed during historical alias resolution."));
        auto Current=Head;
        TSet<FOGEntityId> Seen;
        while (Current.NoWorldIdentity!=Identity)
        {
            if (!Current.PreviousMappingReceiptId.IsValid() || Seen.Contains(Current.MappingReceiptId))
                return CharacterProof::Fail(Error,TEXT("The requested local alias is not a retained predecessor of this CH identity."));
            Seen.Add(Current.MappingReceiptId);
            FObject Before; FOGCanonicalIdentityResolution Older;
            if (!CharacterProof::Previous(Store,State,Current,Before,Older,Error)) return false;
            State=MoveTemp(Before); Current=MoveTemp(Older);
        }
        if (Index->HasField(TEXT("mapping_receipt_id")) &&
            CharacterProof::Id(Index,TEXT("mapping_receipt_id"))!=Current.MappingReceiptId)
            return CharacterProof::Fail(Error,TEXT("The retained local alias points at a different historical mapping."));
        Head.RequestedNoWorldIdentity=Identity; Head.bHistoricalLocalAlias=true;
        Head.RequestedMappingReceiptId=Current.MappingReceiptId;
        Head.RequestedEntryDigest=Current.EntryDigest; Head.RequestedAuthorityRevision=Current.AuthorityRevision;
    }
    Found=true; Out=MoveTemp(Head); return true;
}

bool FOGCanonicalIdentityLinkService::ResolveManifestation(const FOGEntityId& Id,bool& Found,
    FOGCanonicalIdentityResolution& Out,FString& Error) const
{
    Found=false; Out={}; FOGCharacterManifestationRecord Copy; bool Exists=false;
    if (!Store.TryReadCharacterManifestation(Id,Exists,Copy,Error)) return false;
    if (!Exists) return true;
    if (Copy.ManifestationId!=Id || !Copy.OwningRulerId.IsValid() || !Copy.IdentityId.IsValid() ||
        !Copy.ActiveVersionId.IsValid() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionOrdinal<0)
        return CharacterProof::Fail(Error,TEXT("A Manifestation cannot be identified without its own acquisition and Version."));
    if (!ResolveLocal(Copy.IdentityId,Exists,Out,Error)) return false;
    if (!Exists) return true;
    Out.ManifestationId=Id; Out.ActiveVersionId=Copy.ActiveVersionId;
    Out.OwningRulerId=Copy.OwningRulerId; Out.OriginPullEventId=Copy.OriginPullEventId;
    Out.AcquisitionOrdinal=Copy.AcquisitionOrdinal; Out.AcquisitionWorldTick=Copy.AcquisitionWorldTick;
    Found=true; return true;
}

bool FOGCanonicalIdentityLinkService::FindExactAlias(const FString& Namespace,const FString& Text,const FString& Locale,
    const FString& Scope,TArray<FOGCanonicalIdentityResolution>& Out,FString& Error) const
{
    Out.Reset();
    if (Namespace.IsEmpty() || Text.IsEmpty() || Locale.IsEmpty()) return true;
    const bool InTransaction=Store.IsWriteTransactionActive();
    const auto Stamp=[&](FOGCanonicalReadStamp& Result)
    { return InTransaction?Store.TryGetActiveTransactionReadStamp(Result):Store.TryGetCanonicalReadStamp(Result); };
    FOGCanonicalReadStamp Before,After;
    if (!Stamp(Before)) return CharacterProof::Fail(Error,TEXT("The Character alias snapshot is not available."));
    FOGEntityId Cursor; TArray<FOGCanonicalIdentityResolution> Results;
    for (;;)
    {
        TArray<FOGEntityId> Page; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(TEXT("canonical_identity_link"),Cursor,128,Page,Next,Error)) return false;
        for (const auto& Key:Page)
        {
            FObject State; bool Found=false;
            if (!Read(Store,Key,TEXT("canonical_identity_link"),State,Found,Error)) return false;
            if (!Found || !CharacterProof::Same(CharacterProof::Field(State,TEXT("authority_namespace")),Namespace)) continue;
            const auto CanonicalId=CharacterProof::Field(State,TEXT("canonical_id"));
            const FObject* Entry=nullptr;
            if (Key!=ExternalId(Namespace,CanonicalId) || !State->TryGetObjectField(TEXT("canonical_entry"),Entry) || !Entry)
                return CharacterProof::Fail(Error,TEXT("A canonical Character alias is detached from its exact external identity."));
            FString DefaultLocale=TEXT("und"),DefaultScope;
            (*Entry)->TryGetStringField(TEXT("locale"),DefaultLocale); (*Entry)->TryGetStringField(TEXT("scope"),DefaultScope);
            const auto Matches=[&](const FString& Name,const FString& Language,const FString& Qualifier)
            {
                return CharacterProof::Same(Name,Text) && CharacterProof::Same(Language,Locale) &&
                    CharacterProof::Same(Qualifier,Scope);
            };
            bool Match=Matches(CharacterProof::Field(*Entry,TEXT("canonicalName")),DefaultLocale,DefaultScope);
            const TArray<TSharedPtr<FJsonValue>>* Aliases=nullptr;
            if (!(*Entry)->TryGetArrayField(TEXT("aliases"),Aliases) || !Aliases) return false;
            for (const auto& Alias:*Aliases)
            {
                if (!Alias) return false;
                FString AliasText,AliasLocale=DefaultLocale,AliasScope=DefaultScope;
                if (Alias->Type==EJson::String) AliasText=Alias->AsString();
                else if (Alias->Type==EJson::Object)
                {
                    const auto A=Alias->AsObject();
                    if (!A->TryGetStringField(TEXT("text"),AliasText) || !A->TryGetStringField(TEXT("locale"),AliasLocale) ||
                        !A->TryGetStringField(TEXT("scope"),AliasScope)) return false;
                }
                else return false;
                if (Matches(AliasText,AliasLocale,AliasScope)) Match=true;
            }
            if (!Match) continue;
            FOGCanonicalIdentityResolution Result;
            if (!ResolveExternal(Namespace,CanonicalId,Found,Result,Error) || !Found ||
                Result.MappingReceiptId!=CharacterProof::Id(State,TEXT("mapping_receipt_id"))) return false;
            Results.Add(MoveTemp(Result));
        }
        if (!Next.IsValid()) break;
        if (Page.IsEmpty() || Next!=Page.Last() || (Cursor.IsValid() && Next.ToString()<=Cursor.ToString()))
            return CharacterProof::Fail(Error,TEXT("The canonical Character alias page did not advance."));
        Cursor=Next;
    }
    if (!Stamp(After) || Before!=After)
        return CharacterProof::Fail(Error,TEXT("Canonical Character aliases changed while resolving the exact name."));
    Out=MoveTemp(Results); return true;
}
