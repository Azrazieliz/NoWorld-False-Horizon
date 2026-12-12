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
bool Fingerprint(IOGWorldStore& Store,FOGOptionalPackageHost* Host,UOGCanonicalIdentityLinkDefinition& Definition,
    FString& Out,FObject& Provenance,FString& Error,TUniquePtr<FOGDefinitionConsumerLease>* Lease=nullptr)
{
    FString Text; FObject Data;
    if (!Definition.ValidateDefinition(Error) || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,Definition,Host,Provenance,Error,Lease) ||
        !FJsonObjectConverter::UStructToJsonObjectString(Definition.GetClass(),&Definition,Text,0,0) || !Decode(Text,Data,Error)) return false;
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
bool Resolution(const FObject& State,FOGCanonicalIdentityResolution& Out,FString& Error)
{
    Out={}; FString Local,Receipt; FGuid Guid;
    if (!State->TryGetStringField(TEXT("authority_namespace"),Out.AuthorityNamespace) ||
        !State->TryGetStringField(TEXT("authority_revision"),Out.AuthorityRevision) ||
        !State->TryGetStringField(TEXT("canonical_id"),Out.CanonicalCharacterId) ||
        !State->TryGetStringField(TEXT("noworld_identity_id"),Local) ||
        !State->TryGetStringField(TEXT("mapping_receipt_id"),Receipt) || !FGuid::Parse(Receipt,Guid))
    { Error=TEXT("A retained canonical identity mapping is incomplete."); return false; }
    Out.NoWorldIdentity=FOGContentId(Local); Out.MappingReceiptId=FOGEntityId(Guid);
    const FObject* Entry=nullptr;
    if (!State->TryGetObjectField(TEXT("canonical_entry"),Entry)) return false;
    (*Entry)->TryGetStringField(TEXT("lifecycle"),Out.Lifecycle);
    const FObject* Character=nullptr;
    if ((*Entry)->TryGetObjectField(TEXT("character"),Character)) Out.AsterionAssociationJson=Encode(*Character);
    return true;
}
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
    FString Namespace,Revision,Authority,Profile; bool Complete=false,OwnerWrite=true;
    const TArray<TSharedPtr<FJsonValue>>* Entries=nullptr;
    if (!Reply->TryGetStringField(TEXT("namespace"),Namespace) || Namespace!=D.AuthoritySource.Namespace ||
        !Reply->TryGetStringField(TEXT("revision"),Revision) || Revision!=D.AuthoritySource.Revision ||
        !Reply->TryGetStringField(TEXT("canonicalAuthority"),Authority) || Authority!=TEXT("pinned-signed-K07") ||
        !Reply->TryGetBoolField(TEXT("complete"),Complete) || !Complete || !Reply->TryGetBoolField(TEXT("ownerWrite"),OwnerWrite) || OwnerWrite ||
        !Capabilities->TryGetStringField(TEXT("profile"),Profile) || Profile!=TEXT("K07") ||
        !Reply->TryGetArrayField(TEXT("entries"),Entries) || Entries->Num()!=1 || (*Entries)[0]->Type!=EJson::Object)
    { Error=TEXT("The external authority did not prove exactly one existing canonical Character identity."); return false; }
    const auto Entry=(*Entries)[0]->AsObject(); FString CanonicalNamespace,CanonicalId,Identity,Kind,Digest,Lifecycle;
    if (!Entry->TryGetStringField(TEXT("canonicalNamespace"),CanonicalNamespace) || CanonicalNamespace!=TEXT("CH") ||
        !Entry->TryGetStringField(TEXT("canonicalId"),CanonicalId) || CanonicalId!=D.CanonicalCharacterId ||
        !Entry->TryGetStringField(TEXT("identity"),Identity) || Identity!=CanonicalId ||
        !Entry->TryGetStringField(TEXT("kind"),Kind) || Kind!=TEXT("character") ||
        !Entry->TryGetStringField(TEXT("entryDigest"),Digest) || !Hex(Digest) ||
        !Entry->TryGetStringField(TEXT("lifecycle"),Lifecycle) || (Lifecycle!=TEXT("active") && Lifecycle!=TEXT("retired")) ||
        !Entry->HasTypedField<EJson::Array>(TEXT("aliases")))
    { Error=TEXT("The signed K07 result does not preserve the requested CH identity and exact record digest."); return false; }
    const auto Mapping=ExternalId(Namespace,CanonicalId); FObject State; bool Found=false;
    if (!Read(Store,Mapping,TEXT("canonical_identity_link"),State,Found,Error)) return false;
    FString PreviousRevision,PreviousLocal,PreviousDefinition,PreviousFingerprint,PreviousReceipt;
    State->TryGetStringField(TEXT("authority_revision"),PreviousRevision); State->TryGetStringField(TEXT("noworld_identity_id"),PreviousLocal);
    State->TryGetStringField(TEXT("definition_id"),PreviousDefinition); State->TryGetStringField(TEXT("definition_fingerprint"),PreviousFingerprint);
    State->TryGetStringField(TEXT("mapping_receipt_id"),PreviousReceipt);
    if (Found && PreviousFingerprint==P.DefinitionFingerprint) return true;
    if (Found && PreviousDefinition!=D.DefinitionId.ToString())
    { Error=TEXT("Two independently installed mapping definitions claim the same external character identity."); return false; }
    if (Found && PreviousRevision!=Revision && D.PreviousAuthorityRevision!=PreviousRevision)
    { Error=TEXT("A canonical authority update must explicitly preserve its actual retained predecessor revision."); return false; }
    if (Found && PreviousRevision!=Revision)
    {
        FObject History; const TArray<TSharedPtr<FJsonValue>>* Revisions=nullptr;
        if (P.Invocation.RequiredAncestorRevision!=PreviousRevision || !Decode(Proof.SourceHistoryJson,History,Error) ||
            !History->TryGetArrayField(TEXT("revisions"),Revisions) || !Revisions->ContainsByPredicate([&](const auto& Value)
                { FString Revision; return Value && Value->Type==EJson::Object && Value->AsObject()->TryGetStringField(TEXT("revision"),Revision) && Revision==PreviousRevision; }))
        { Error=TEXT("The replacement authority did not prove the actual retained revision in its signed source history."); return false; }
    }
    if (Found && PreviousLocal!=D.NoWorldIdentity.ToString() && D.PreviousNoWorldIdentity.ToString()!=PreviousLocal)
    { Error=TEXT("A NoWorld Identity reference migration requires its exact existing mapped predecessor."); return false; }
    if (!Found && D.PreviousNoWorldIdentity.IsValid())
    { Error=TEXT("A reference migration cannot manufacture a missing predecessor mapping."); return false; }
    FObject Local; bool LocalFound=false;
    if (!Read(Store,LocalId(D.NoWorldIdentity),TEXT("canonical_identity_local"),Local,LocalFound,Error)) return false;
    FString Bound;
    if (LocalFound && (!Local->TryGetStringField(TEXT("mapping_id"),Bound) || Bound!=Mapping.ToString()))
    { Error=TEXT("This NoWorld Character Identity already belongs to a different canonical source; automatic merging is prohibited."); return false; }
    const auto ReceiptId=Stable(Mapping.ToString()+TEXT(":source:")+P.DefinitionFingerprint);
    State->SetStringField(TEXT("schema"),TEXT("noworld.canonical-identity-link.v1"));
    State->SetStringField(TEXT("authority_namespace"),Namespace); State->SetStringField(TEXT("authority_revision"),Revision);
    State->SetStringField(TEXT("canonical_namespace"),TEXT("CH")); State->SetStringField(TEXT("canonical_id"),CanonicalId);
    State->SetStringField(TEXT("noworld_identity_id"),D.NoWorldIdentity.ToString()); State->SetStringField(TEXT("definition_id"),D.DefinitionId.ToString());
    State->SetStringField(TEXT("definition_fingerprint"),P.DefinitionFingerprint); State->SetObjectField(TEXT("definition_provenance"),Provenance);
    State->SetObjectField(TEXT("canonical_entry"),Entry); State->SetStringField(TEXT("native_query_json"),Proof.ReplyJson);
    State->SetStringField(TEXT("native_capabilities_json"),Proof.CapabilitiesJson);
    State->SetStringField(TEXT("authority_source_sha256"),D.AuthoritySource.Sha256);
    if (!Proof.SourceHistoryJson.IsEmpty()) State->SetStringField(TEXT("native_source_history_json"),Proof.SourceHistoryJson);
    FString MappingDefinition;
    if (!FJsonObjectConverter::UStructToJsonObjectString(D.GetClass(),&D,MappingDefinition,0,0)) return false;
    State->SetStringField(TEXT("mapping_definition_snapshot"),MappingDefinition);
    State->SetStringField(TEXT("mapping_receipt_id"),ReceiptId.ToString()); State->SetStringField(TEXT("previous_mapping_receipt_id"),PreviousReceipt);
    State->SetStringField(TEXT("updated_tick"),LexToString(Tick));
    if (!Found) State->SetStringField(TEXT("first_admitted_tick"),LexToString(Tick));
    Local->SetStringField(TEXT("schema"),TEXT("noworld.canonical-identity-local.v1"));
    Local->SetStringField(TEXT("identity_id"),D.NoWorldIdentity.ToString()); Local->SetStringField(TEXT("mapping_id"),Mapping.ToString());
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
    Out={}; FObject State;
    if (!Read(Store,ExternalId(Namespace,CanonicalId),TEXT("canonical_identity_link"),State,Found,Error)) return false;
    return !Found || Resolution(State,Out,Error);
}
bool FOGCanonicalIdentityLinkService::ResolveLocal(const FOGContentId& Identity,bool& Found,FOGCanonicalIdentityResolution& Out,FString& Error) const
{
    Out={}; FObject Index;
    if (!Read(Store,LocalId(Identity),TEXT("canonical_identity_local"),Index,Found,Error)) return false;
    if (!Found) return true;
    FString Namespace,CanonicalId;
    if (!Index->TryGetStringField(TEXT("authority_namespace"),Namespace) || !Index->TryGetStringField(TEXT("canonical_id"),CanonicalId)) return false;
    if (!ResolveExternal(Namespace,CanonicalId,Found,Out,Error)) return false;
    if (!Found) { Error=TEXT("A historical local identity alias lost its actual external mapping."); return false; }
    Out.RequestedNoWorldIdentity=Identity; Out.bHistoricalLocalAlias=Identity!=Out.NoWorldIdentity; return true;
}
bool FOGCanonicalIdentityLinkService::ResolveManifestation(const FOGEntityId& Id,bool& Found,FOGCanonicalIdentityResolution& Out,FString& Error) const
{
    FOGCharacterManifestationRecord Manifestation; Out={};
    if (!Store.TryReadCharacterManifestation(Id,Found,Manifestation,Error)) return false;
    if (!Found) return true;
    return ResolveLocal(Manifestation.IdentityId,Found,Out,Error);
}
bool FOGCanonicalIdentityLinkService::FindExactAlias(const FString& Namespace,const FString& Text,const FString& Locale,const FString& Scope,
    TArray<FOGCanonicalIdentityResolution>& Out,FString& Error) const
{
    Out.Reset(); TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKind(TEXT("canonical_identity_link"),Ids,Error)) return false;
    Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Ids)
    {
        FObject State; bool Found=false; FString Authority;
        if (!Read(Store,Id,TEXT("canonical_identity_link"),State,Found,Error)) return false;
        if (!Found || !State->TryGetStringField(TEXT("authority_namespace"),Authority) || Authority!=Namespace) continue;
        const FObject* Entry=nullptr;
        if (!State->TryGetObjectField(TEXT("canonical_entry"),Entry)) return false;
        FString DefaultLocale=TEXT("und"),DefaultScope,Name;
        (*Entry)->TryGetStringField(TEXT("locale"),DefaultLocale); (*Entry)->TryGetStringField(TEXT("scope"),DefaultScope);
        bool Match=(*Entry)->TryGetStringField(TEXT("canonicalName"),Name) && Name==Text && DefaultLocale==Locale && DefaultScope==Scope;
        const TArray<TSharedPtr<FJsonValue>>* Aliases=nullptr;
        if ((*Entry)->TryGetArrayField(TEXT("aliases"),Aliases)) for (const auto& Alias:*Aliases)
        {
            FString AliasText,AliasLocale=DefaultLocale,AliasScope=DefaultScope;
            if (Alias->Type==EJson::String) AliasText=Alias->AsString();
            else if (Alias->Type==EJson::Object)
            { const auto A=Alias->AsObject(); A->TryGetStringField(TEXT("text"),AliasText); A->TryGetStringField(TEXT("locale"),AliasLocale); A->TryGetStringField(TEXT("scope"),AliasScope); }
            if (AliasText==Text && AliasLocale==Locale && AliasScope==Scope) Match=true;
        }
        if (Match) { FOGCanonicalIdentityResolution Result; if (!Resolution(State,Result,Error)) return false; Out.Add(MoveTemp(Result)); }
    }
    return true;
}

