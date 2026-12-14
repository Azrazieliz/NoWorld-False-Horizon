#include "OGDirectedAdvancement.h"
#include "OGCharacterAdvancementInternal.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "Misc/SecureHash.h"

using namespace OGAdvancement;

namespace OGDirectedReads
{
bool Owner(IOGWorldStore& Store,const FOGEntityId& Actor,const FOGEntityId& Subject,
    int64 Tick,FOGCharacterManifestationRecord& Copy,FOGEntityId& Controlled,FString& Error)
{
    bool Found=false,Allowed=false; FOGEntityId Ruler;
    if (!IsInGameThread() || !Actor.IsValid() || !Subject.IsValid() || Tick<0 ||
        !FOGGate12LocalRulerBootstrap::TryLoad(Store,Found,Ruler,Error,&Controlled) || !Found || Ruler!=Actor ||
        Controlled!=Subject ||
        !Store.TryReadCharacterManifestation(Subject,Found,Copy,Error) || !Found || !Copy.IsLiveLifecycle() ||
        Copy.ManifestationId!=Subject || Copy.OwningRulerId!=Actor || Copy.AcquisitionWorldTick<0 ||
        Copy.IdentityId.ToString().StartsWith(TEXT("diagnostic:")) || Copy.ActiveVersionId.ToString().StartsWith(TEXT("diagnostic:")) ||
        Copy.AcquisitionWorldTick>Tick || !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error) ||
        !FOGCharacterWorldStateService(Store).CanManageIndividual(Ruler,Subject,Tick,NAME_None,Allowed,Error) || !Allowed)
    { if (Error.IsEmpty()) Error=TEXT("The local Ruler no longer controls this exact living Manifestation."); return false; }
    return true;
}

bool Applicable(const UOGCharacterAdvancementDefinition& Rule,const FOGCharacterManifestationRecord& Copy)
{
    return Rule.HasOwnerInvitation() && Rule.SubjectKinds.Contains(TEXT("character_manifestation")) &&
        (!Rule.IdentityId.IsValid() || Rule.IdentityId==Copy.IdentityId) &&
        (!Rule.VersionId.IsValid() || Rule.VersionId==Copy.ActiveVersionId) &&
        (Rule.RequiredCurrentRarity.IsNone() || Rule.RequiredCurrentRarity==Copy.CurrentRarity);
}

void Offer(const UOGCharacterAdvancementDefinition& Rule,FOGDirectedOffer& Out)
{
    Out.Id=Rule.DefinitionId; Out.Title=Rule.DirectionTitle.ToString(); Out.Outcome=Rule.DirectionOutcome.ToString();
    Out.Warning=Rule.DirectionWarning.ToString(); Out.bOncePerCause=Rule.bRepeatable;
    for (const auto& Type:Rule.AcceptedSourceEventTypes) Out.SourceTypes.AddUnique(Type);
}

bool Experience(IOGWorldStore& Store,const FOGCharacterManifestationRecord& Copy,const FOGWorldEvent& Event,
    int64 Tick,FOGDirectedExperience& Out,bool& Visible,FString& Error)
{
    Visible=false;
    if (Event.WorldTick<Copy.AcquisitionWorldTick || Event.WorldTick>Tick || !Mentions(Event,Copy.ManifestationId))
        return true;
    Out.bPersonalCombat=Event.EventType==FOGCombatPersonalExperience::EventType();
    if (Out.bPersonalCombat)
    {
        FOGEntityId Ruler; TSharedPtr<FJsonObject> Data;
        if (Event.PrimaryEntity!=Copy.ManifestationId) return true;
        if (!Read(Event.PayloadJson,Data,Error)) return false;
        if (!Id(Data,TEXT("recap_ruler_id"),Ruler,false)) return false;
        if (Ruler!=Copy.OwningRulerId) return true;
        if (!FOGCombatPersonalExperience::Verify(Store,Event,Copy.ManifestationId,Data,Error)) return false;
        const TSharedPtr<FJsonObject>* Amounts=nullptr; FString Exact;
        const auto ReadAmount=[&](const TCHAR* Key,FOGLargeNumber& Amount)
        { return (*Amounts)->TryGetStringField(Key,Exact) && FOGLargeNumber::TryParseExactString(Exact,Amount) && Amount.GetSign()>=0; };
        if (!Data->TryGetObjectField(TEXT("private_contribution"),Amounts) ||
            !ReadAmount(TEXT("direct_damage_exact"),Out.Direct) ||
            !ReadAmount(TEXT("periodic_damage_exact"),Out.Periodic) ||
            !ReadAmount(TEXT("healing_exact"),Out.Healing))
        { Error=TEXT("Personal development cannot estimate a missing private contribution."); return false; }
    }
    else if (!Event.bChronicleEligible ||
        (Event.PrimaryEntity!=Copy.ManifestationId && !Mentions(Event,Copy.OwningRulerId))) return true;
    Out.Event=Event.EventId; Out.WorldTick=Event.WorldTick; Out.Type=Event.EventType; Visible=true;
    return true;
}

bool Cost(IOGWorldStore& Store,const FOGEntityId& Ruler,const UOGCharacterAdvancementDefinition& Rule,int64 Tick,
    FOGDirectedReview& Out,bool& Affordable,FString& Error)
{
    Affordable=true;
    TMap<FOGContentId,int32> Indices;
    for (const auto& Row:Rule.Costs)
    {
        if (!Indices.Contains(Row.ResourceId))
        {
            Indices.Add(Row.ResourceId,Out.Costs.Num());
            auto& Sum=Out.Costs.AddDefaulted_GetRef(); Sum.ResourceId=Row.ResourceId;
            bool Found=false;
            if (!Store.TryReadResourceBalance(Ruler,Row.ResourceId,Found,Sum.Available,Error,Tick)) return false;
            if (!Found) Sum.Available=0;
        }
        auto& Sum=Out.Costs[Indices.FindChecked(Row.ResourceId)];
        if (Row.Amount<=0 || Sum.Required>MAX_int64-Row.Amount)
        { Error=TEXT("The development resource cost is not an exact positive amount."); return false; }
        Sum.Required+=Row.Amount;
        if (Sum.Required>Sum.Available) Affordable=false;
    }
    Out.RequestedLossBps=Rule.RequestedIrreversibleLossBps;
    for (const auto& Operation:Rule.Operations)
        for (const auto& Donor:Operation.SourceFactors)
            if (Donor.DonorCompletenessCostBps>0) Out.DonorLossBps.Add(Donor.DonorCompletenessCostBps);
    return true;
}

bool Witness(IOGWorldStore& Store,const FOGCharacterManifestationRecord& Copy,const FOGEntityId& Controlled,
    const FOGWorldEvent& Source,const FOGEntityId& Root,const FOGStoredCombatVitality& Vitality,
    const TSharedPtr<FJsonObject>& Evidence,const FOGCharacterAdvancementQualification& Qualification,
    int64 Revision,int64 Tick,FOGDirectedReview& Review,FString& Error)
{
    TSharedPtr<FJsonObject> Qualified; FString At;
    if (!Read(Qualification.EvidenceJson,Qualified,Error) ||
        !Qualified->TryGetStringField(TEXT("world_tick"),At) || At!=LexToString(Tick)) return false;
    // An ordinary world-clock pump is not a different decision. Every
    // chronology-sensitive predicate is rerun at command time; genuine source,
    // practice, custody and cost observations remain part of this binding.
    Qualified->RemoveField(TEXT("world_tick"));
    Evidence->SetObjectField(TEXT("qualified"),Qualified);
    Evidence->SetObjectField(TEXT("request"),SerializeRequest(Review.Request));
    Evidence->SetStringField(TEXT("request_id"),Review.Request.RequestId.ToString());
    Evidence->SetStringField(TEXT("root_event"),Root.ToString());
    Evidence->SetStringField(TEXT("source_type"),Source.EventType.ToString());
    Evidence->SetStringField(TEXT("source_payload"),Source.PayloadJson);
    PutInteger(Evidence,TEXT("source_tick"),Source.WorldTick);
    Evidence->SetStringField(TEXT("controlled"),Controlled.ToString());
    Evidence->SetStringField(TEXT("identity"),Copy.IdentityId.ToString());
    Evidence->SetStringField(TEXT("version"),Copy.ActiveVersionId.ToString());
    Evidence->SetStringField(TEXT("build_label"),Copy.BuildLabel);
    Evidence->SetStringField(TEXT("rarity"),Copy.CurrentRarity.ToString());
    PutInteger(Evidence,TEXT("level"),Copy.Level);
    PutInteger(Evidence,TEXT("acquired"),Copy.AcquisitionWorldTick);
    Evidence->SetStringField(TEXT("vitality"),Vitality.ReceiptId.ToString());
    Evidence->SetStringField(TEXT("life"),Vitality.LifeId.ToString());
    Evidence->SetBoolField(TEXT("reserved"),Review.bInBattle);
    PutInteger(Evidence,TEXT("library_revision"),Revision);
    Evidence->SetStringField(TEXT("title"),Review.Offer.Title);
    Evidence->SetStringField(TEXT("outcome"),Review.Offer.Outcome);
    Evidence->SetStringField(TEXT("warning"),Review.Offer.Warning);
    bool Found=false; FName Kind; FString Json; int64 BodyRevision=0;
    if (!Store.TryReadEntity(Copy.ManifestationId,Found,Kind,Json,BodyRevision,Error) ||
        !Found || Kind!=TEXT("character_manifestation")) return false;
    PutInteger(Evidence,TEXT("body_revision"),BodyRevision);
    auto Prices=MakeShared<FJsonObject>();
    for (const auto& Price:Review.Costs) PutInteger(Prices,*Price.ResourceId.ToString(),Price.Required);
    Evidence->SetObjectField(TEXT("costs"),Prices);
    const FString Encoded=Write(Evidence);
    if (Encoded.IsEmpty()) return false;
    const FTCHARToUTF8 Bytes(*Encoded); uint8 Digest[20];
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
    Review.Witness=BytesToHex(Digest,20).ToLower();
    return true;
}
}

bool FOGDirectedAdvancement::ListOffers(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Copy,
    int64 Tick,TArray<FOGDirectedOffer>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    FOGCharacterManifestationRecord Current; FOGEntityId Controlled; auto* Library=UOGDefinitionLibrary::Get();
    if (!Library || !OGDirectedReads::Owner(Store,Owner,Copy,Tick,Current,Controlled,Error)) return false;
    const auto Revision=Library->GetRevision();
    TArray<UDataAsset*> Assets;
    Library->List(UOGCharacterAdvancementDefinition::SystemId(),UOGCharacterAdvancementDefinition::StaticClass(),Assets);
    TArray<FOGDirectedOffer> Rows;
    for (auto* Asset:Assets)
    {
        const auto* Rule=Cast<UOGCharacterAdvancementDefinition>(Asset);
        if (!Rule || !OGDirectedReads::Applicable(*Rule,Current)) continue;
        if (!Rule->ValidateDefinition(Error)) return false;
        OGDirectedReads::Offer(*Rule,Rows.AddDefaulted_GetRef());
    }
    Rows.Sort([](const auto& A,const auto& B){return A.Title!=B.Title?A.Title<B.Title:A.Id.ToString()<B.Id.ToString();});
    if (UOGDefinitionLibrary::Get()!=Library || Revision!=Library->GetRevision()) return false;
    Out=MoveTemp(Rows); return true;
}

bool FOGDirectedAdvancement::ReadExperiencePage(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Copy,
    const FOGContentId& RuleId,FName Type,int64 Tick,const FOGWorldEventCursor& Before,int32 Limit,
    TArray<FOGDirectedExperience>& Out,FOGWorldEventCursor& Next,FString& Error)
{
    Out.Reset(); Next={}; Error.Reset();
    FOGCharacterManifestationRecord Current; FOGEntityId Controlled;
    if (Limit<=0 || !OGDirectedReads::Owner(Store,Owner,Copy,Tick,Current,Controlled,Error)) return false;
    const auto* Rule=OGAdvancement::Definition(RuleId,Error);
    if (!Rule || !OGDirectedReads::Applicable(*Rule,Current) || !Rule->AcceptedSourceEventTypes.Contains(Type)) return false;
    TArray<FOGWorldEvent> Page;
    if (!Store.ListWorldEventsPage(Copy,Type,Type!=FOGCombatPersonalExperience::EventType(),Limit,Before,Page,Next,Error)) return false;
    for (const auto& Event:Page)
    {
        FOGDirectedExperience Row; bool Visible=false;
        if (Event.EventType!=Type || !OGDirectedReads::Experience(Store,Current,Event,Tick,Row,Visible,Error)) return false;
        if (Visible) Out.Add(MoveTemp(Row));
    }
    if (Next.EventId.IsValid() && Next.EventId==Before.EventId)
    { Error=TEXT("The personal history cursor did not advance."); return false; }
    return true;
}

bool FOGDirectedAdvancement::Review(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGCharacterAdvancementRequest& Request,int64 Tick,FOGDirectedReview& Out,FString& Error)
{
    Error.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    FOGCharacterManifestationRecord Copy; FOGEntityId Controlled;
    if (!Library || !Request.RequestId.IsValid() ||
        !OGDirectedReads::Owner(Store,Request.ActorId,Request.SubjectId,Tick,Copy,Controlled,Error)) return false;
    const auto Revision=Library->GetRevision();
    auto* Rule=Definition(Request.DefinitionId,Error);
    if (!Rule || !OGDirectedReads::Applicable(*Rule,Copy)) return false;
    bool Found=false; FOGWorldEvent Prior;
    if (!Store.TryReadWorldEvent(Request.RequestId,Found,Prior,Error) || Found)
    { if (Error.IsEmpty()) Error=TEXT("That development request has a previous outcome."); return false; }
    FOGWorldEvent Source; TSharedPtr<FJsonObject> Payload,Provenance;
    FOGEntityId Root,Marker; bool Visible=false,Already=false;
    FOGDirectedReview Current; Current.Request=Request;
    if (!ReadSource(Store,Request,Tick,Source,Payload,Error) || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType) ||
        !OGDirectedReads::Experience(Store,Copy,Source,Tick,Current.Experience,Visible,Error) || !Visible ||
        !RootCause(Store,Source,Tick,Root,Error) ||
        !MarkerAlreadyApplied(Store,*Rule,Request.SubjectId,Root,Already,Marker,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    OGDirectedReads::Offer(*Rule,Current.Offer);
    const auto Finish=[&](FOGDirectedReview::EStatus Result)
    {
        if (Library!=UOGDefinitionLibrary::Get() || Library->GetRevision()!=Revision)
        { Error=TEXT("The installed sources changed while reviewing this development."); return false; }
        Current.Status=Result; Out=MoveTemp(Current); return true;
    };
    using E=FOGDirectedReview::EStatus;
    if (Already) return Finish(E::AlreadyApplied);
    auto Evidence=MakeShared<FJsonObject>();
    Evidence->SetObjectField(TEXT("source_provenance"),Provenance);
    bool Affordable=false,Complete=false;
    if (!OGDirectedReads::Cost(Store,Request.ActorId,*Rule,Tick,Current,Affordable,Error) ||
        !CollectInputs(Store,*Rule,Request,Tick,Current.Roles,Complete,*Evidence,Error)) return false;
    if (!Complete) return Finish(E::Inputs);
    if (!Affordable) return Finish(E::Cost);
    FOGCharacterAdvancementQualification Qualification;
    if (!FOGCharacterAdvancementService(Store,Host).Qualify(Request,Tick,Qualification,Error)) return false;
    if (!Qualification.bQualified) return Finish(E::Requirements);
    // No preview invokes any mutation/staging callback. Bind the actual
    // participant reservation; the real operation additionally requires the
    // current settled receiver and live mutation boundary inside its savepoint.
    FOGCombatVitalityService Health(Store); FOGStoredCombatVitality Saved;
    bool Outside=false;
    if (!Health.Read(Request.SubjectId,Found,Saved,Error) ||
        !Health.IsOutsideCommittedEncounter(Request.SubjectId,Outside,Error)) return false;
    Current.bInBattle=!Outside;
    if (!Outside && !SupportsLiveDevelopment(*Rule) && !IsSkillOnlyAdvancement(*Rule)) return Finish(E::Encounter);
    if (!OGDirectedReads::Witness(Store,Copy,Controlled,Source,Root,Saved,Evidence,Qualification,Revision,Tick,Current,Error))
        return false;
    return Finish(E::Ready);
}

FString FOGDirectedAdvancement::CommandPayload(const FOGDirectedReview& Review)
{
    if (Review.Status!=FOGDirectedReview::EStatus::Ready || Review.Witness.IsEmpty()) return {};
    auto Value=SerializeRequest(Review.Request);
    Value->SetStringField(TEXT("advancement_review_witness"),Review.Witness);
    return Write(Value);
}

bool FOGDirectedAdvancement::CheckCommand(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGCharacterAdvancementRequest& Request,int64 Tick,const FString& Raw,
    const TSharedPtr<FJsonObject>& Payload,bool& Reviewed,FString& Error)
{
    const auto* Rule=Definition(Request.DefinitionId,Error);
    if (!Rule) return false;
    Reviewed=Rule->HasOwnerInvitation() || Payload->HasField(TEXT("advancement_review_witness"));
    if (!Reviewed) return true;
    FOGDirectedReview Current; FString WitnessText;
    if (!Rule->HasOwnerInvitation() || !UOGDefinitionLibrary::ValidateUnambiguousJson(Raw,Error) ||
        !Payload->TryGetStringField(TEXT("advancement_review_witness"),WitnessText) || WitnessText.IsEmpty() ||
        !Review(Store,Host,Request,Tick,Current,Error) || Current.Status!=FOGDirectedReview::EStatus::Ready ||
        Current.Witness!=WitnessText || CommandPayload(Current)!=Raw)
    { if (Error.IsEmpty()) Error=TEXT("The individual's development changed since review."); return false; }
    return true;
}

bool FOGDirectedAdvancement::ReadOutcome(IOGWorldStore& Store,const FOGDirectedReview& Review,
    const FOGEntityId& CommandReceipt,int64 Tick,FString& Error)
{
    const auto& R=Review.Request;
    FOGWorldEvent Command,Applied; bool Found=false,DidApply=false;
    TSharedPtr<FJsonObject> Result,Detail;
    const TSharedPtr<FJsonObject>* Intent=nullptr; const TSharedPtr<FJsonObject>* Recorded=nullptr;
    FString Raw,Operation; FOGEntityId Action,Subject;
    if (!CommandReceipt.IsValid() || Review.Witness.IsEmpty() ||
        !Store.TryReadWorldEvent(CommandReceipt,Found,Command,Error) || !Found ||
        Command.EventType!=TEXT("world.strategic_command_applied") || Command.PrimaryEntity!=R.ActorId ||
        Command.WorldTick<Review.Experience.WorldTick || Command.WorldTick>Tick ||
        !Command.RelatedEntities.Contains(R.SourceEventId) || !Command.RelatedEntities.Contains(R.RequestId) ||
        !Read(Command.PayloadJson,Result,Error) || !Result->TryGetBoolField(TEXT("development_applied"),DidApply) ||
        !DidApply || !Result->TryGetObjectField(TEXT("intent"),Intent) ||
        !Id(*Intent,TEXT("request_id"),Action) || Action!=R.RequestId ||
        !Id(*Intent,TEXT("subject_id"),Subject) || Subject!=R.SubjectId ||
        !(*Intent)->TryGetStringField(TEXT("operation"),Operation) || FName(*Operation)!=TEXT("reviewed_advancement") ||
        !(*Intent)->TryGetStringField(TEXT("payload_json"),Raw) || Raw!=CommandPayload(Review) ||
        !Store.TryReadWorldEvent(R.RequestId,Found,Applied,Error) || !Found ||
        Applied.EventType!=TEXT("character.advancement_applied") || Applied.PrimaryEntity!=R.SubjectId ||
        Applied.WorldTick!=Command.WorldTick || !Applied.RelatedEntities.Contains(R.SourceEventId) ||
        !Applied.RelatedEntities.Contains(R.ActorId) || !Read(Applied.PayloadJson,Detail,Error) ||
        !Detail->TryGetObjectField(TEXT("request"),Recorded) || Write(*Recorded)!=Write(SerializeRequest(R)))
    { if (Error.IsEmpty()) Error=TEXT("Unable to confirm both the command and the individual development."); return false; }
    return true;
}
