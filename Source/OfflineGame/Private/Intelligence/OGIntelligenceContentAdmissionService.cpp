#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "OGGroundedKnowledge.h"
#include "OGIdentityPerspective.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSharedWorldStateService.h"
#include "Dom/JsonObject.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#include "JsonObjectConverter.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FString Encode(const FObject& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Decode(const FString& Text,FObject& Object,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { if (Error.IsEmpty()) Error=TEXT("Semantic admission state is not an unambiguous object."); return false; }
    return true;
}
TSharedPtr<FJsonValue> Ordered(const TSharedPtr<FJsonValue>& Value)
{
    if (Value->Type==EJson::Object)
    {
        auto Result=MakeShared<FJsonObject>(); TArray<FString> Keys;
        Value->AsObject()->Values.GetKeys(Keys); Keys.Sort();
        for (const auto& Key:Keys) Result->SetField(Key,Ordered(Value->AsObject()->Values[Key]));
        return MakeShared<FJsonValueObject>(Result);
    }
    if (Value->Type==EJson::Array)
    { TArray<TSharedPtr<FJsonValue>> Rows; for (const auto& Row:Value->AsArray()) Rows.Add(Ordered(Row)); return MakeShared<FJsonValueArray>(Rows); }
    return Value;
}
FString Canonical(const FObject& Object)
{ return Encode(Ordered(MakeShared<FJsonValueObject>(Object))->AsObject()); }
FOGEntityId Stable(const FString& Text)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
FOGEntityId AdmissionId(const FOGContentId& Id)
{ return Stable(TEXT("noworld:intelligence:content:")+Id.ToString()); }
bool Digest(const FObject& Object,FString& Out,FString& Error)
{
    auto Crypto=IPlatformCrypto::Get().CreateContext();
    if (!Crypto) { Error=TEXT("Semantic source hashing is unavailable."); return false; }
    auto Hasher=Crypto->CreateSHA256Hasher(); FTCHARToUTF8 Bytes(*Canonical(Object)); uint8 Hash[32];
    if (Hasher.Init()!=EPlatformCryptoResult::Success ||
        Hasher.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()))!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Hash))!=EPlatformCryptoResult::Success)
    { Error=TEXT("Semantic source hashing failed."); return false; }
    Out=BytesToHex(Hash,32).ToLower(); return true;
}
bool Read(IOGWorldStore& Store,const FOGEntityId& Id,FObject& Out,bool& Found,FString& Error)
{
    FName Kind; FString Text; int64 Tick=0;
    if (!Store.TryReadEntity(Id,Found,Kind,Text,Tick,Error)) return false;
    if (!Found) { Out=MakeShared<FJsonObject>(); return true; }
    if (Kind!=TEXT("intelligence_content_admission"))
    { Error=TEXT("A semantic admission identity conflicts with an existing entity."); return false; }
    return Decode(Text,Out,Error);
}
bool Active(const FObject& State)
{ bool Value=false; return State->TryGetBoolField(TEXT("available"),Value) && Value; }
bool ExactTick(const FObject& State,const TCHAR* Field,int64& Out)
{
    FString Text; return State->TryGetStringField(Field,Text) && LexTryParseString(Out,*Text) && Out>=0 && LexToString(Out)==Text;
}
// The durable availability receipt and immutable revision must agree exactly
// with the current admission. A mutable JSON row cannot become discovery proof.
bool VerifiedAdmission(IOGWorldStore& Store,const FOGEntityId& Admission,const FObject& State,
    int64 Tick,FString& Error)
{
    FString ReceiptText,Revision; FGuid Guid; int64 Changed=0,First=0,Sequence=0;
    if (!State->TryGetStringField(TEXT("availability_receipt_id"),ReceiptText) ||
        !FGuid::Parse(ReceiptText,Guid) || !Guid.IsValid() ||
        !State->TryGetStringField(TEXT("semantic_revision"),Revision) || Revision.IsEmpty() ||
        !ExactTick(State,TEXT("changed_tick"),Changed) || Changed>Tick ||
        !ExactTick(State,TEXT("first_available_tick"),First) || First>Changed ||
        !ExactTick(State,TEXT("sequence"),Sequence) || Sequence<=0 ||
        FOGEntityId(Guid)!=Stable(Admission.ToString()+TEXT(":availability:")+LexToString(Sequence)))
    { Error=TEXT("Semantic admission lost its exact availability lineage."); return false; }
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(FOGEntityId(Guid),Found,Event,Error)) return false;
    FObject Actual; auto Expected=MakeShared<FJsonObject>();
    for (const auto& Pair:State->Values) if (Pair.Key!=TEXT("source")) Expected->SetField(Pair.Key,Pair.Value);
    Expected->SetBoolField(TEXT("installation_is_acquisition"),false);
    Expected->SetBoolField(TEXT("installation_is_world_presence"),false);
    if (!Found || Event.EventId!=FOGEntityId(Guid) || Event.PrimaryEntity!=Admission || Event.WorldTick!=Changed ||
        Event.EventType!=TEXT("content.semantic_available") ||
        !Decode(Event.PayloadJson,Actual,Error) || Canonical(Actual)!=Canonical(Expected))
    { if (Error.IsEmpty()) Error=TEXT("Semantic availability must retain its actual canonical receipt."); return false; }
    const FObject* Snapshot=nullptr;
    if (!State->TryGetObjectField(TEXT("source"),Snapshot))
    { Error=TEXT("Semantic admission lacks the actual source revision."); return false; }
    FString ActualRevision;
    if (!Digest(*Snapshot,ActualRevision,Error) || ActualRevision!=Revision)
    { if (Error.IsEmpty()) Error=TEXT("Semantic admission revision is inconsistent."); return false; }
    FName Kind; FString Historical; int64 HistoricalRevision=0;
    if (!Store.TryReadEntity(Stable(Admission.ToString()+TEXT(":revision:")+Revision),Found,Kind,Historical,HistoricalRevision,Error)) return false;
    // TryReadEntity returns a mutation revision, never a creation tick.
    // The verified availability receipt above supplies chronology instead.
    if (!Found || Kind!=TEXT("intelligence_content_revision") || HistoricalRevision<0 ||
        Historical!=Canonical(*Snapshot))
    { Error=TEXT("Semantic admission lost its immutable source revision."); return false; }
    return true;
}
bool Source(IOGWorldStore& Store,FOGOptionalPackageHost* Host,UOGIntelligenceContentDefinition& Descriptor,
    FObject& Out,FString& Revision,FString& Error,TUniquePtr<FOGDefinitionConsumerLease>* Lease=nullptr)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Target=Library?Cast<UOGReusableDefinition>(Library->Resolve(Descriptor.Subject.System,Descriptor.Subject.Id)):nullptr;
    if (!Target || !Descriptor.ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The semantic subject is not presently installed."); return false; }
    FObject Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,Descriptor,Host,Provenance,Error,Lease)) return false;
    FString DescriptorText,TargetText;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Descriptor.GetClass(),&Descriptor,DescriptorText,0,0) ||
        !FJsonObjectConverter::UStructToJsonObjectString(Target->GetClass(),Target,TargetText,0,0))
    { Error=TEXT("Semantic admission cannot retain the actual installed definition source."); return false; }
    FObject Meaning,Discovered,DescriptorObject,TargetObject;
    if (!Decode(Descriptor.WorldMeaningJson,Meaning,Error) || !Decode(Descriptor.DiscoveredMeaningJson,Discovered,Error) ||
        !Decode(DescriptorText,DescriptorObject,Error) || !Decode(TargetText,TargetObject,Error)) return false;
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-content-revision.v1"));
    Out->SetStringField(TEXT("descriptor_id"),Descriptor.DefinitionId.ToString());
    Out->SetStringField(TEXT("definition_system"),Descriptor.Subject.System.ToString());
    Out->SetStringField(TEXT("definition_id"),Descriptor.Subject.Id.ToString());
    Out->SetStringField(TEXT("definition_class"),Target->GetClass()->GetPathName());
    Out->SetObjectField(TEXT("definition_provenance"),Provenance);
    Out->SetObjectField(TEXT("descriptor_snapshot"),DescriptorObject);
    Out->SetObjectField(TEXT("definition_snapshot"),TargetObject);
    Out->SetObjectField(TEXT("world_meaning"),Meaning); Out->SetObjectField(TEXT("discovered_meaning"),Discovered);
    TArray<FName> Tags=Descriptor.SemanticTags; Tags.Sort([](FName A,FName B){return A.LexicalLess(B);});
    TArray<TSharedPtr<FJsonValue>> Values; for (FName Tag:Tags) Values.Add(MakeShared<FJsonValueString>(Tag.ToString()));
    Out->SetArrayField(TEXT("semantic_tags"),Values);
    return Digest(Out,Revision,Error);
}
#include "OGSemanticDiscovery.inl"
}

bool FOGIntelligenceContentAdmissionService::Reconcile(int64 Tick,int32 MaximumEntries,FOGEntityId& Cursor,bool& bMore,FString& Error)
{
    bMore=false;
    if (!Store.IsWriteTransactionActive() || Tick<0 || MaximumEntries<=0)
    { Error=TEXT("Semantic admission requires canonical transaction ownership and bounded work."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<UDataAsset*> Assets;
    Library->List(UOGIntelligenceContentDefinition::DefinitionSystem(),UOGIntelligenceContentDefinition::StaticClass(),Assets);
    // Merge the installed catalogue with only the next historical window.
    // Using an offset would skip withdrawals when new rows precede the cursor.
    const int32 Limit=MaximumEntries<MAX_int32?MaximumEntries+1:MaximumEntries;
    FOGEntityId After; TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKindPage(TEXT("intelligence_content_admission"),Cursor,Limit,Ids,After,Error)) return false;
    if (After.IsValid() && (Ids.IsEmpty() || After!=Ids.Last() ||
        (Cursor.IsValid() && !(Cursor.ToString()<After.ToString()))))
    { Error=TEXT("The semantic catalogue lost its historical continuation."); return false; }
    TSet<FOGEntityId> Registered;
    for (const auto& Id:Ids) Registered.Add(Id);
    TMap<FOGEntityId,UOGIntelligenceContentDefinition*> Current;
    for (UDataAsset* Asset:Assets)
    {
        auto* Definition=CastChecked<UOGIntelligenceContentDefinition>(Asset);
        const auto Id=AdmissionId(Definition->DefinitionId);
        if (Cursor.IsValid() && !(Cursor.ToString()<Id.ToString())) continue;
        if (After.IsValid() && After.ToString()<Id.ToString()) continue;
        if (Current.Contains(Id)) { Error=TEXT("Two semantic definitions share an admission identity."); return false; }
        Current.Add(Id,Definition);
        if (!Registered.Contains(Id)) Ids.Add(Id);
    }
    Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    const int32 End=FMath::Min(MaximumEntries,Ids.Num());
    for (int32 Index=0;Index<End;++Index)
    {
        const auto Id=Ids[Index]; FObject State; bool Found=false;
        if (!Read(Store,Id,State,Found,Error)) return false;
        const bool WasAvailable=Active(State); auto* const* Installed=Current.Find(Id);
        FObject Snapshot; FString Revision;
        if (Installed && !Source(Store,Host,**Installed,Snapshot,Revision,Error)) return false;
        FString PreviousRevision; State->TryGetStringField(TEXT("semantic_revision"),PreviousRevision);
        if (WasAvailable && !VerifiedAdmission(Store,Id,State,Tick,Error)) return false;
        if ((!Installed && !WasAvailable) || (Installed && WasAvailable && PreviousRevision==Revision)) continue;
        int64 Sequence=0;
        if (Found && !ExactTick(State,TEXT("sequence"),Sequence))
        { Error=TEXT("Semantic admission transition history is malformed."); return false; }
        if (Sequence==MAX_int64) { Error=TEXT("Semantic admission transition history is exhausted."); return false; }
        ++Sequence;
        State->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-content-admission.v1"));
        State->SetStringField(TEXT("admission_id"),Id.ToString());
        State->SetStringField(TEXT("sequence"),LexToString(Sequence));
        State->SetStringField(TEXT("changed_tick"),LexToString(Tick));
        State->SetBoolField(TEXT("available"),Installed!=nullptr);
        if (!Found) State->SetStringField(TEXT("first_available_tick"),LexToString(Tick));
        const auto ReceiptId=Stable(Id.ToString()+TEXT(":availability:")+LexToString(Sequence));
        State->SetStringField(TEXT("availability_receipt_id"),ReceiptId.ToString());
        if (Installed)
        {
            State->SetStringField(TEXT("descriptor_id"),(*Installed)->DefinitionId.ToString());
            State->SetStringField(TEXT("definition_system"),(*Installed)->Subject.System.ToString());
            State->SetStringField(TEXT("definition_id"),(*Installed)->Subject.Id.ToString());
            State->SetStringField(TEXT("semantic_revision"),Revision);
            State->SetObjectField(TEXT("source"),Snapshot);
            if (!PreviousRevision.IsEmpty() && PreviousRevision!=Revision) State->SetStringField(TEXT("previous_revision"),PreviousRevision);
            const auto HistoricalId=Stable(Id.ToString()+TEXT(":revision:")+Revision);
            bool Exists=false; FName Kind; FString Historical; int64 HistoricalRevision=0;
            if (!Store.TryReadEntity(HistoricalId,Exists,Kind,Historical,HistoricalRevision,Error)) return false;
            if (Exists && (Kind!=TEXT("intelligence_content_revision") || Historical!=Canonical(Snapshot)))
            { Error=TEXT("An immutable semantic source revision conflicts with its retained history."); return false; }
            if (!Exists && !Store.UpsertEntity(HistoricalId,TEXT("intelligence_content_revision"),Tick,Canonical(Snapshot),Error)) return false;
        }
        FOGWorldEvent Event; Event.EventId=ReceiptId; Event.PrimaryEntity=Id; Event.WorldTick=Tick;
        Event.EventType=Installed?FName(TEXT("content.semantic_available")):FName(TEXT("content.semantic_withdrawn"));
        Event.bChronicleEligible=false;
        // The receipt states exactly what happened: source availability. It
        // contains no generated person, place, acquisition or past occurrence.
        auto Receipt=MakeShared<FJsonObject>();
        for (const auto& Pair:State->Values) if (Pair.Key!=TEXT("source")) Receipt->SetField(Pair.Key,Pair.Value);
        Receipt->SetBoolField(TEXT("installation_is_acquisition"),false);
        Receipt->SetBoolField(TEXT("installation_is_world_presence"),false);
        Event.PayloadJson=Encode(Receipt);
        if (!Store.UpsertEntity(Id,TEXT("intelligence_content_admission"),Tick,Encode(State),Error) ||
            !Store.AppendWorldEvent(Event,Error)) return false;
    }
    if (End>0) Cursor=Ids[End-1];
    bMore=End<Ids.Num() || After.IsValid();
    return true;
}

bool FOGIntelligenceContentAdmissionService::Project(const FOGEntityId& Perspective,bool bWorldAuthor,
    const TArray<FName>& Systems,int64 Tick,int32 MaximumEntries,TArray<TSharedPtr<FJsonValue>>& Out,
    bool& bComplete,FString& Error,TArray<TUniquePtr<FOGDefinitionConsumerLease>>* RetainedConsumers,
    const FOGEntityId& OnlyAdmission,int32 AdditionalDiscoveryEvidence,const TArray<FName>* AuthorSystems) const
{
    Out.Reset(); bComplete=true; if (RetainedConsumers) RetainedConsumers->Reset();
    if (Systems.IsEmpty()) return true;
    if (MaximumEntries<=0 || Tick<0 || AdditionalDiscoveryEvidence<0 || (!bWorldAuthor && !Perspective.IsValid()))
    { Error=TEXT("Semantic projection requires an actual perspective and a valid work allowance."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    const auto& Grant=AuthorSystems?*AuthorSystems:Systems;
    FOGIdentityPerspective Identities(Store,Host,Tick);
    FOGEntityId Cursor;
    do
    {
        FOGEntityId Next; TArray<FOGEntityId> Ids;
        if (OnlyAdmission.IsValid()) Ids.Add(OnlyAdmission);
        else if (!Store.ListEntityIdsByKindPage(TEXT("intelligence_content_admission"),Cursor,128,Ids,Next,Error)) return false;
        if (Next.IsValid() && (Ids.IsEmpty() || Next!=Ids.Last() || (Cursor.IsValid() && !(Cursor.ToString()<Next.ToString()))))
        { Error=TEXT("The semantic admission cursor failed to advance."); return false; }
        TArray<FSemanticCandidate> Candidates;
        for (const auto& Id:Ids)
        {
            FObject State; bool Found=false; int64 Changed=0;
            if (!Read(Store,Id,State,Found,Error)) return false;
            if (!Found || !Active(State) || !ExactTick(State,TEXT("changed_tick"),Changed) || Changed>Tick) continue;
            FString System,DefinitionId,DescriptorId,Revision;
            if (!State->TryGetStringField(TEXT("definition_system"),System) ||
                !Systems.ContainsByPredicate([&](FName Name){return Name.ToString().Equals(System,ESearchCase::CaseSensitive);})) continue;
            if (!State->TryGetStringField(TEXT("definition_id"),DefinitionId) || !State->TryGetStringField(TEXT("descriptor_id"),DescriptorId) ||
                !State->TryGetStringField(TEXT("semantic_revision"),Revision) || AdmissionId(FOGContentId(DescriptorId))!=Id)
            { Error=TEXT("Semantic admission lost its exact source identity."); return false; }
            auto* Descriptor=Cast<UOGIntelligenceContentDefinition>(Library->Resolve(
                UOGIntelligenceContentDefinition::DefinitionSystem(),FOGContentId(DescriptorId)));
            if (!Descriptor || !Descriptor->DefinitionId.ToString().Equals(DescriptorId,ESearchCase::CaseSensitive) ||
                !Descriptor->Subject.System.ToString().Equals(System,ESearchCase::CaseSensitive) ||
                !Descriptor->Subject.Id.ToString().Equals(DefinitionId,ESearchCase::CaseSensitive))
            {
                if (bWorldAuthor) bComplete=false;
                continue;
            }
            if (!VerifiedAdmission(Store,Id,State,Tick,Error)) return false;
            FSemanticCandidate Candidate;
            Candidate.Id=Id; Candidate.Descriptor=Descriptor; Candidate.Revision=Revision;
            Candidate.AvailabilityReceipt=State->GetStringField(TEXT("availability_receipt_id"));
            Candidate.FirstTick=State->GetStringField(TEXT("first_available_tick"));
            Candidates.Add(MoveTemp(Candidate));
        }
        if (!bWorldAuthor && !SemanticDiscovery(Store,Perspective,Tick,Candidates,AdditionalDiscoveryEvidence,Error)) return false;
        for (auto& Candidate:Candidates)
        {
            if (!bWorldAuthor && Candidate.Evidence.IsEmpty()) continue;
            if (Out.Num()>=MaximumEntries) { bComplete=false; return true; }
            auto* Descriptor=Candidate.Descriptor;
            FObject Snapshot; FString Actual; TUniquePtr<FOGDefinitionConsumerLease> Consumer;
            if (!Source(Store,Host,*Descriptor,Snapshot,Actual,Error,&Consumer)) return false;
            if (!Actual.Equals(Candidate.Revision,ESearchCase::CaseSensitive)) { bComplete=false; continue; }
            auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("admission_id"),Candidate.Id.ToString());
            Entry->SetStringField(TEXT("definition_system"),Descriptor->Subject.System.ToString());
            Entry->SetStringField(TEXT("definition_id"),Descriptor->Subject.Id.ToString());
            Entry->SetStringField(TEXT("semantic_revision"),Candidate.Revision);
            Entry->SetStringField(TEXT("perspective"),bWorldAuthor?TEXT("world_availability"):TEXT("individual_belief"));
            Entry->SetObjectField(TEXT("meaning"),Snapshot->GetObjectField(bWorldAuthor?TEXT("world_meaning"):TEXT("discovered_meaning")));
            Entry->SetArrayField(TEXT("semantic_tags"),bWorldAuthor?Snapshot->GetArrayField(TEXT("semantic_tags")):TArray<TSharedPtr<FJsonValue>>{});
            if (bWorldAuthor)
            {
                Entry->SetStringField(TEXT("availability_receipt_id"),Candidate.AvailabilityReceipt);
                Entry->SetStringField(TEXT("first_available_tick"),Candidate.FirstTick);
                Entry->SetObjectField(TEXT("definition_provenance"),Snapshot->GetObjectField(TEXT("definition_provenance")));
                // Raw original-source references are private validation data.
                // A cause can nominate its own installed subject; it cannot
                // expand a role's rights to read other Character systems.
                const auto Meaning=Entry->GetObjectField(TEXT("meaning"));
                OGCharacterLineage::FDesign Design;
                if (!OGCharacterLineage::Read(Meaning,Descriptor->Subject,Design,Error)) return false;
                Meaning->RemoveField(TEXT("character_lineage"));
                if (Grant.Contains(TEXT("character_identity")) && Grant.Contains(Descriptor->Subject.System))
                {
                    if (!Identities.ForDefinition(Descriptor->Subject.System,Descriptor->Subject.Id,Entry,Error)) return false;
                    if (Design.IsDeclared() && (!Design.Reference.Id.IsValid() || Grant.Contains(Design.Reference.System)) &&
                        !Identities.ForDesign(Descriptor->Subject,Design,Entry,Error)) return false;
                }
            }
            else
            {
                Entry->SetArrayField(TEXT("discovery_evidence"),Candidate.Evidence);
                Entry->SetBoolField(TEXT("discovery_evidence_complete"),Candidate.bEvidenceComplete);
                bComplete&=Candidate.bEvidenceComplete;
            }
            Out.Add(MakeShared<FJsonValueObject>(Entry));
            if (RetainedConsumers) RetainedConsumers->Add(MoveTemp(Consumer));
        }
        Cursor=Next;
    } while (Cursor.IsValid());
    return true;
}

bool FOGIntelligenceContentAdmissionService::DiscoverObserved(const FOGContentId& DescriptorId,
    const FString& System,const FString& ObservedId,FName FactKey,const FOGEntityId& ObservedReceipt,
    int64 Tick,FObject& Value,FString& Error) const
{
    Value.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Descriptor=Library?Cast<UOGIntelligenceContentDefinition>(
        Library->Resolve(UOGIntelligenceContentDefinition::DefinitionSystem(),DescriptorId)):nullptr;
    if (!Descriptor || Descriptor->DefinitionId!=DescriptorId || FactKey.IsNone() ||
        !Descriptor->DiscoveryFactKeys.Contains(FactKey) ||
        !Descriptor->Subject.System.ToString().Equals(System,ESearchCase::CaseSensitive) ||
        !Descriptor->Subject.Id.ToString().Equals(ObservedId,ESearchCase::CaseSensitive)) return true;
    const auto Admission=AdmissionId(DescriptorId);
    bool Found=false; FObject State; int64 Changed=0;
    if (!Read(Store,Admission,State,Found,Error)) return false;
    if (!Found || !Active(State)) return true;
    FOGWorldEvent Observation;
    if (!Store.TryReadWorldEvent(ObservedReceipt,Found,Observation,Error)) return false;
    if (!Found || Observation.EventId!=ObservedReceipt || Observation.WorldTick<0 || Observation.WorldTick>Tick ||
        !ExactTick(State,TEXT("changed_tick"),Changed) || Observation.WorldTick<Changed) return true;
    if (!VerifiedAdmission(Store,Admission,State,Tick,Error)) return false;
    FGuid Guid; bool Comparable=false,Before=false;
    if (!FGuid::Parse(State->GetStringField(TEXT("availability_receipt_id")),Guid) || !Guid.IsValid()) return false;
    // A later installation cannot turn an old observation into discovery,
    // even when a paused World gives both receipts the very same tick.
    if (!Store.WasEventAppendedBefore(FOGEntityId(Guid),ObservedReceipt,Comparable,Before,Error)) return false;
    if (!Comparable || !Before) return true;
    FString Revision; FObject Snapshot;
    if (!Source(Store,Host,*Descriptor,Snapshot,Revision,Error)) return false;
    if (!State->GetStringField(TEXT("semantic_revision")).Equals(Revision,ESearchCase::CaseSensitive) ||
        !State->GetStringField(TEXT("descriptor_id")).Equals(DescriptorId.ToString(),ESearchCase::CaseSensitive) ||
        !State->GetStringField(TEXT("definition_system")).Equals(System,ESearchCase::CaseSensitive) ||
        !State->GetStringField(TEXT("definition_id")).Equals(ObservedId,ESearchCase::CaseSensitive)) return true;
    Value=MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("schema"),TEXT("noworld.subjective-semantic-discovery.v1"));
    Value->SetStringField(TEXT("definition_system"),System);
    Value->SetStringField(TEXT("definition_id"),ObservedId);
    Value->SetStringField(TEXT("semantic_revision"),Revision);
    return true;
}

bool FOGIntelligenceContentAdmissionService::ResolveOperand(const FOGEntityId& Admission,const FString& ExpectedRevision,
    bool bProspectiveIntroduction,const FOGStrategicRuleContext& Context,FOGContentId& Out,FString& Error) const
{
    Out=FOGContentId(); FObject State; bool Found=false; int64 Changed=0;
    if (!Read(Store,Admission,State,Found,Error)) return false;
    FString Revision,DescriptorId;
    if (!Found || !Active(State) || !ExactTick(State,TEXT("changed_tick"),Changed) || Changed>Context.WorldTick ||
        !State->TryGetStringField(TEXT("semantic_revision"),Revision) || Revision!=ExpectedRevision ||
        !State->TryGetStringField(TEXT("descriptor_id"),DescriptorId))
    { Error=TEXT("A selected content operand is no longer admitted at its exact semantic revision."); return false; }
    if (!VerifiedAdmission(Store,Admission,State,Context.WorldTick,Error)) return false;
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Descriptor=Library?Cast<UOGIntelligenceContentDefinition>(Library->Resolve(UOGIntelligenceContentDefinition::DefinitionSystem(),FOGContentId(DescriptorId))):nullptr;
    FObject Snapshot; FString Actual;
    if (!Descriptor || !Source(Store,Host,*Descriptor,Snapshot,Actual,Error) || Actual!=Revision)
    { if (Error.IsEmpty()) Error=TEXT("A selected content operand changed source while its plan was pending."); return false; }
    if (bProspectiveIntroduction)
    {
        bool Allowed=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Descriptor->ProspectiveRequirementsJson,Context,Allowed,Error)) return false;
        if (!Allowed) { Error=TEXT("The selected content cannot be introduced into the actual current circumstances."); return false; }
    }
    Out=Descriptor->Subject.Id; return true;
}

