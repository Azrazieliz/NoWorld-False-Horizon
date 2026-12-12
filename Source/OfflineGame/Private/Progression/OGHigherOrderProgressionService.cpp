#include "Progression/OGHigherOrderProgressionService.h"
#include "Combat/OGCombatVitalityService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGCharacterAdvancementDefinition.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FString& NormalizeHigherOrderJson(const FString& Value)
{
    static const FString EmptyObject(TEXT("{}"));
    return Value.IsEmpty()?EmptyObject:Value;
}

bool AppendHigherOrderHistory(IOGWorldStore& Store,const FOGEntityId& Entity,FName Type,
    int64 UnlockedTick,int64 Tick,const FOGContentId& Grade,const FOGContentId& PreviousProfile,
    const FOGContentId& Profile,const FString& Evolution,const FString& Provenance,FString& Error,
    const FOGEntityId& Cause=FOGEntityId())
{
    const auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("unlocked_world_tick_exact"),LexToString(UnlockedTick));
    if (Grade.IsValid()) Payload->SetStringField(TEXT("grade"),Grade.ToString());
    Payload->SetStringField(TEXT("previous_expression_profile"),PreviousProfile.ToString());
    Payload->SetStringField(TEXT("expression_profile"),Profile.ToString());
    Payload->SetStringField(TEXT("evolution_state_json"),NormalizeHigherOrderJson(Evolution));
    if (!Provenance.IsEmpty())
        Payload->SetStringField(TEXT("provenance_state_json"),Provenance);
    FOGWorldEvent Event;
    Event.EventId=FOGEntityId::NewId(); Event.EventType=Type;
    Event.PrimaryEntity=Entity; Event.WorldTick=Tick; Event.bChronicleEligible=true;
    if (Cause.IsValid())
    {
        Payload->SetStringField(TEXT("source_event_id"),Cause.ToString());
        Event.RelatedEntities.Add(Cause);
    }
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot serialize canonical higher-order history."); return false; }
    return Store.AppendWorldEvent(Event,Error);
}
// AF.2 / AG.1 / AF.3: direct grades from immutable Origin Rarity, not
// sequential levels. These IDs extend the established core grade namespace.
struct FOriginGradeBand { FName Rarity; const TCHAR* Fantasm; const TCHAR* Transcendence; };
const FOriginGradeBand OriginGradeBands[]={
    {TEXT("R"),TEXT("core:world_fantasm.world_projection"),TEXT("core:transcendence.ascendant")},
    {TEXT("SR"),TEXT("core:world_fantasm.world_projection"),TEXT("core:transcendence.ascendant")},
    {TEXT("SSR"),TEXT("core:world_fantasm.world_alteration"),TEXT("core:transcendence.unbound")},
    {TEXT("UR"),TEXT("core:world_fantasm.world_materialization"),TEXT("core:transcendence.exalted")},
    {TEXT("LR"),TEXT("core:world_fantasm.world_manifestation"),TEXT("core:transcendence.transcendent")},
    {TEXT("MR"),TEXT("core:world_fantasm.world_negation"),TEXT("core:transcendence.absolute")}
};

// Retain the actual published Identity (including its optional-package
// closure) before beginning the World Store write transaction. Revalidate
// the owned copy's identity inside that transaction before using its grade.
}
bool FOGHigherOrderProgressionService::PrepareGradeAuthority(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& Entity,const FOGContentId& Grade,bool bFantasm,
    bool& HasCopy,FOGContentId& Identity,TUniquePtr<FOGDefinitionConsumerLease>& Lease,FString& Error)
{
    HasCopy=false; Identity=FOGContentId(); Lease.Reset();
    FOGCharacterManifestationRecord Copy;
    if (!Entity.IsValid() || !Grade.IsValid())
    { Error=TEXT("Higher-order grade requires an exact entity and grade ID."); return false; }
    if (!Store.TryReadCharacterManifestation(Entity,HasCopy,Copy,Error)) return false;
    if (!HasCopy)
    {
        if (!bFantasm)
            for (const auto& Band:OriginGradeBands)
                if (Grade==FOGContentId(Band.Transcendence)) return true;
        Error=TEXT("World Fantasm requires a Manifestation; Transcendence requires a known grade.");
        return false;
    }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Source=Library?Cast<UOGCharacterIdentityAsset>(Library->Resolve(TEXT("character_identity"),Copy.IdentityId)):nullptr;
    if (!Source || Source->DefinitionId!=Copy.IdentityId || Source->Identity.IdentityId!=Copy.IdentityId)
    { Error=TEXT("Collectible higher-order grade requires its published immutable Character Identity."); return false; }
    if (!Source->ValidateDefinition(Error)) return false;
    Lease=Library->AcquireConsumerInternal(TEXT("character_identity"),Copy.IdentityId,Source,Host,Error,false,Store.IsWriteTransactionActive());
    if (!Lease) return false;
    for (const auto& Band:OriginGradeBands)
        if (Band.Rarity==Source->Identity.OriginRarity)
        {
            if (Grade!=FOGContentId(bFantasm?Band.Fantasm:Band.Transcendence))
            { Error=TEXT("Requested higher-order grade conflicts with the immutable Origin Rarity."); return false; }
            Identity=Copy.IdentityId;
            return true;
        }
    Error=TEXT("Published Origin Rarity has no established higher-order grade.");
    return false;
}
namespace
{
bool ResolvedQualification(IOGWorldStore& Store,const FOGEntityId& Entity,int64 Tick,
    const FString& Provenance,EOGCharacterAdvancementOperation Kind,const FOGContentId& Result,
    const FOGContentId& Expression,const FString* Snapshot,FString& Error)
{
    TSharedPtr<FJsonObject> Source;
    FString Id;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Provenance),Source) || !Source ||
        !Source->TryGetStringField(TEXT("qualification_receipt_id"),Id))
    { Error=TEXT("Higher-order progression requires the actual resolved qualification receipt, not a caller's asserted proof."); return false; }
    FOGEntityId Qualification; FOGWorldEvent Event; bool Found=false;
    if (!FGuid::Parse(Id,Qualification.Value) || !Qualification.IsValid() ||
        !Store.TryReadWorldEvent(Qualification,Found,Event,Error)) return false;
    TSharedPtr<FJsonObject> Payload; FString Definition;
    const TSharedPtr<FJsonObject>* Evidence=nullptr;
    if (!Found || Event.EventType!=TEXT("character.advancement_qualified") || Event.PrimaryEntity!=Entity || Event.WorldTick!=Tick ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("definition_id"),Definition) || !Payload->TryGetObjectField(TEXT("qualification"),Evidence))
    { Error=TEXT("The retained qualification does not resolve this individual's higher-order commitment."); return false; }
    if (Snapshot)
    {
        TSharedPtr<FJsonObject> Requested;
        FString Actual,Expected;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(*Snapshot),Requested) || !Requested ||
            !FJsonSerializer::Serialize((*Evidence).ToSharedRef(),TJsonWriterFactory<>::Create(&Actual)) ||
            !FJsonSerializer::Serialize(Requested.ToSharedRef(),TJsonWriterFactory<>::Create(&Expected)) || Actual!=Expected)
        { Error=TEXT("Transcendence cannot replace the actual immutable qualification snapshot."); return false; }
    }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGCharacterAdvancementDefinition>(Library->Resolve(UOGCharacterAdvancementDefinition::SystemId(),FOGContentId(Definition))):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The qualified higher-order source rule is not installed."); return false; }
    if (!Rule->Operations.ContainsByPredicate([&](const auto& Op)
        { return Op.Kind==Kind && (Result.IsEmpty() || Op.Id==Result) &&
            (Expression.IsEmpty() || Op.NativeDefinition.Id==Expression); }))
    { Error=TEXT("The actual qualification did not authorize this higher-order result."); return false; }
    return true;
}
bool ReconfirmGradeIdentity(bool PreparedCopy,const FOGContentId& Identity,
    bool HasCopy,const FOGCharacterManifestationRecord& Copy,FString& Error)
{
    if (PreparedCopy!=HasCopy || (HasCopy && Copy.IdentityId!=Identity))
    { Error=TEXT("Canonical Manifestation identity changed before higher-order commitment."); return false; }
    return true;
}
bool IsCanonicalProtagonist(IOGWorldStore& Store,const FOGEntityId& Entity,FString& Error)
{
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Entity,Found,Kind,State,Revision,Error)) return false;
    if (Found && Kind==TEXT("protagonist")) return true;
    if (Found && Kind==TEXT("ruler"))
    {
        bool Bound=false; FOGEntityId Local;
        if (!FOGGate12LocalRulerBootstrap::TryLoad(Store,Bound,Local,Error)) return false;
        if (Bound && Local==Entity) return true;
    }
    Error=TEXT("Intrinsic personal World Manifestation belongs to the canonical protagonist, not another entity.");
    return false;
}

// Direct MR draws are dated by canonical copy acquisition. For continuing
// copies, only an exact retained development/Grand promotion can refute
// earlier Current MR. Do not invent dates for old records without proof.
bool CheckAuthoredMRChronology(IOGWorldStore& Store, const FOGCharacterManifestationRecord& Copy,
    int64 Tick, FString& Error)
{
    const FName Grand(TEXT("character.grand_convergence"));
    const FName Types[]={FName(TEXT("character.development_applied")),Grand};
    for (const FName Type:Types)
    {
        if (Type==Grand && Copy.LifecycleState!=TEXT("grand")) continue;
        FOGWorldEventCursor Before;
        for (;;)
        {
            TArray<FOGWorldEvent> Events;
            FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(Copy.ManifestationId,Type,false,128,Before,Events,Next,Error)) return false;
            bool ReachedTick=false;
            for (const FOGWorldEvent& Event : Events)
            {
                if (Event.WorldTick <= Tick) { ReachedTick=true; break; }
                if (Event.PrimaryEntity != Copy.ManifestationId) continue;
                TSharedPtr<FJsonObject> Payload;
                FString Owner, Previous, Result;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload ||
                    !Payload->TryGetStringField(TEXT("ruler_id"),Owner) || Owner!=Copy.OwningRulerId.ToString() ||
                    !Payload->TryGetStringField(TEXT("previous_rarity"),Previous) || Previous.IsEmpty() ||
                    FName(*Previous)==TEXT("MR") ||
                    !Payload->TryGetStringField(TEXT("result_rarity"),Result) || FName(*Result)!=TEXT("MR"))
                    continue;

                if (Type==Grand)
                {
                    FString Root,Rule;
                    FGuid RootId;
                    if (!Payload->TryGetStringField(TEXT("convergence_id"),Root) ||
                        !FGuid::Parse(Root,RootId) || !RootId.IsValid() ||
                        !Payload->TryGetStringField(TEXT("rule"),Rule) || !FOGContentId(Rule).IsValid() ||
                        !Event.RelatedEntities.Contains(Copy.OwningRulerId) ||
                        !Event.RelatedEntities.Contains(FOGEntityId(RootId)))
                    { Error=TEXT("Grand MR promotion history has inconsistent canonical provenance."); return false; }
                    TArray<FOGCharacterConvergenceRecord> History;
                    if (!Store.ListCharacterConvergencesByIdentity(Copy.IdentityId,History,Error)) return false;
                    if (!History.ContainsByPredicate([&](const auto& Row)
                        { return Row.ConvergenceId==FOGEntityId(RootId) &&
                            Row.ResultManifestationId==Copy.ManifestationId &&
                            Row.RuleId==FOGContentId(Rule) && Row.WorldTick==Event.WorldTick; }))
                    { Error=TEXT("Grand MR promotion history has no matching Convergence root."); return false; }
                }
                Error=TEXT("Higher-order acquisition cannot precede the committed promotion to Current Rarity MR.");
                return false;
            }
            if (ReachedTick || !Next.EventId.IsValid()) break;
            if (Next.EventId == Before.EventId)
            { Error = TEXT("Current Rarity evidence pagination failed to advance."); return false; }
            Before = Next;
        }
    }
    return true;
}

// This is the persistence boundary for an already qualified breakthrough.
// Qualification/grade selection is still supplied by the actual history and
// content authority, not inferred from a caller's level or a universal ladder.
bool CheckOwnedProgression(IOGWorldStore& Store,const FOGEntityId& Entity,
    int64 Tick,bool bRequireManifestation,bool& bFound,FOGCharacterManifestationRecord& Copy,FString& Error)
{
    if (!Entity.IsValid() || Tick<0)
    { Error=TEXT("Higher-order progression requires a valid entity and nonnegative World tick."); return false; }
    if (!Store.TryReadCharacterManifestation(Entity,bFound,Copy,Error)) return false;
    if (bFound)
    {
        if (Copy.ManifestationId!=Entity || !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick)
        { Error=TEXT("Higher-order progression requires the exact live, acquired Manifestation."); return false; }
        if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;
    }
    else if (bRequireManifestation)
    { Error=TEXT("World Fantasm requires an owned Manifestation."); return false; }
    else
    {
        bool Exists=false; FName Kind; FString State; int64 Revision=0;
        if (!Store.TryReadEntity(Entity,Exists,Kind,State,Revision,Error)) return false;
        if (!Exists)
        { Error=TEXT("Higher-order progression requires an existing canonical entity."); return false; }
    }
    return FOGCombatVitalityService(Store).RequireOutsideCommittedEncounter(Entity,Error);
}
}

bool FOGHigherOrderProgressionService::CommitValidatedTranscendence(
    const FOGEntityTranscendenceStateRecord& State,FString& OutError)
{
    OutError.Reset();
    if (!ResolvedQualification(Store,State.EntityId,State.BreakthroughWorldTick,State.ProofProvenanceJson,
        EOGCharacterAdvancementOperation::Transcendence,State.GradeId,{},&State.QualificationSnapshotJson,OutError)) return false;
    bool PreparedCopy=false; FOGContentId GradeIdentity; TUniquePtr<FOGDefinitionConsumerLease> GradeLease;
    if (!PrepareGradeAuthority(Store,PackageHost,State.EntityId,State.GradeId,false,PreparedCopy,GradeIdentity,GradeLease,OutError)) return false;
    if (!Store.BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed)
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; Transcendence rollback failed: ")+Failure;
        }
    };
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,State.EntityId,State.BreakthroughWorldTick,false,HasCopy,Copy,OutError) ||
        !ReconfirmGradeIdentity(PreparedCopy,GradeIdentity,HasCopy,Copy,OutError)) return false;
    if (HasCopy && Copy.CurrentRarity!=TEXT("MR"))
    { OutError=TEXT("Ordinary Manifestation Transcendence requires Current Rarity MR."); return false; }
    bool Existing=false; FOGEntityTranscendenceStateRecord Prior;
    if (!Store.TryReadEntityTranscendenceState(State.EntityId,Existing,Prior,OutError)) return false;
    if (Existing)
    { OutError=TEXT("Transcendence is an irreversible one-time ordinary progression commitment."); return false; }
    if (HasCopy && !CheckAuthoredMRChronology(Store,Copy,State.BreakthroughWorldTick,OutError)) return false;
    if (!Store.UpsertEntityTranscendenceState(State,OutError)) return false;
    FOGWorldEvent Event;
    Event.EventId=FOGEntityId::NewId();
    Event.EventType=TEXT("progression.transcended");
    Event.WorldTick=State.BreakthroughWorldTick;
    Event.PrimaryEntity=State.EntityId;
    Event.bChronicleEligible=true;
    Event.PayloadJson=FString::Printf(TEXT("{\"grade\":\"%s\"}"),*State.GradeId.ToString());
    if (!Store.AppendWorldEvent(Event,OutError) || !Store.CommitTransaction(OutError)) return false;
    Committed=true;
    return true;
}

bool FOGHigherOrderProgressionService::AcquireWorldFantasmFromDevelopment(const FOGEntityId& CopyId,
    const FOGEntityId& Promotion,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Promotion.IsValid())
    { Error=TEXT("A World Fantasm acquisition requires its issuing development transaction."); return false; }
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,CopyId,Tick,true,HasCopy,Copy,Error) ||
        !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Promotion,Found,Receipt,Error)) return false;
    TSharedPtr<FJsonObject> Payload;
    FString Ruler,Before,After;
    if (!Found || Receipt.EventId!=Promotion || Receipt.EventType!=TEXT("character.development_applied") ||
        Receipt.WorldTick!=Tick || Receipt.PrimaryEntity!=CopyId ||
        !Receipt.RelatedEntities.Contains(Copy.OwningRulerId) || Copy.CurrentRarity!=TEXT("MR") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("ruler_id"),Ruler) || Ruler!=Copy.OwningRulerId.ToString() ||
        !Payload->TryGetStringField(TEXT("previous_rarity"),Before) || Before.IsEmpty() || FName(*Before)==TEXT("MR") ||
        !Payload->TryGetStringField(TEXT("result_rarity"),After) || FName(*After)!=TEXT("MR"))
    { Error=TEXT("World Fantasm acquisition requires this copy's exact promotion to Current Rarity MR."); return false; }
    return GrantFirstWorldFantasmFromAttestedMR(Copy,Promotion,Tick,Error);
}
bool FOGHigherOrderProgressionService::AcquireWorldFantasmFromConvergence(const FOGEntityId& CopyId,
    const FOGEntityId& Convergence,const FOGEntityId& Cause,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Convergence.IsValid() || !Cause.IsValid())
    { Error=TEXT("A Grand World Fantasm acquisition requires its issuing Convergence transaction."); return false; }
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,CopyId,Tick,true,HasCopy,Copy,Error) ||
        !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Cause,Found,Receipt,Error)) return false;
    TSharedPtr<FJsonObject> Payload;
    FString Ruler,Root,Rule,Before,After;
    if (!Found || Receipt.EventId!=Cause || Receipt.EventType!=TEXT("character.grand_convergence") ||
        Receipt.WorldTick!=Tick || Receipt.PrimaryEntity!=CopyId ||
        !Receipt.RelatedEntities.Contains(Copy.OwningRulerId) || !Receipt.RelatedEntities.Contains(Convergence) ||
        Copy.LifecycleState!=TEXT("grand") || Copy.CurrentRarity!=TEXT("MR") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("ruler_id"),Ruler) || Ruler!=Copy.OwningRulerId.ToString() ||
        !Payload->TryGetStringField(TEXT("convergence_id"),Root) || Root!=Convergence.ToString() ||
        !Payload->TryGetStringField(TEXT("rule"),Rule) ||
        !Payload->TryGetStringField(TEXT("previous_rarity"),Before) || FName(*Before)==TEXT("MR") ||
        !Payload->TryGetStringField(TEXT("result_rarity"),After) || FName(*After)!=TEXT("MR") ||
        (Before.IsEmpty() && Copy.AcquisitionWorldTick!=Tick))
    { Error=TEXT("World Fantasm acquisition requires this Grand's exact Current Rarity MR outcome."); return false; }
    TArray<FOGCharacterConvergenceRecord> History;
    if (!Store.ListCharacterConvergencesByIdentity(Copy.IdentityId,History,Error)) return false;
    if (!History.ContainsByPredicate([&](const auto& Row)
        { return Row.ConvergenceId==Convergence && Row.ResultManifestationId==CopyId &&
            Row.WorldTick==Tick && Row.RuleId==FOGContentId(Rule); }))
    { Error=TEXT("World Fantasm acquisition has no matching retained Convergence root."); return false; }
    return GrantFirstWorldFantasmFromAttestedMR(Copy,Cause,Tick,Error);
}
bool FOGHigherOrderProgressionService::AcquireWorldFantasmFromGacha(const FOGEntityId& CopyId,
    const FOGEntityId& Pull,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Pull.IsValid())
    { Error=TEXT("A drawn World Fantasm acquisition requires its issuing Gacha transaction."); return false; }
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,CopyId,Tick,true,HasCopy,Copy,Error) ||
        !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Pull,Found,Receipt,Error)) return false;
    TSharedPtr<FJsonObject> Payload;
    FString Identity,Version,Rarity;
    if (!Found || Receipt.EventId!=Pull || Receipt.EventType!=TEXT("gacha_pull") ||
        Receipt.WorldTick!=Tick || Receipt.PrimaryEntity!=Copy.OwningRulerId ||
        !Receipt.RelatedEntities.Contains(CopyId) || Copy.ManifestationId!=CopyId ||
        Copy.OriginPullEventId!=Pull || Copy.AcquisitionWorldTick!=Tick ||
        !Copy.IsLiveLifecycle() || Copy.CurrentRarity!=TEXT("MR") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("identity"),Identity) || FOGContentId(Identity)!=Copy.IdentityId ||
        !Payload->TryGetStringField(TEXT("version"),Version) || FOGContentId(Version)!=Copy.ActiveVersionId ||
        !Payload->TryGetStringField(TEXT("rarity"),Rarity) || FName(*Rarity)!=TEXT("MR"))
    { Error=TEXT("World Fantasm acquisition requires this exact directly drawn Current Rarity MR copy."); return false; }
    return GrantFirstWorldFantasmFromAttestedMR(Copy,Pull,Tick,Error);
}
bool FOGHigherOrderProgressionService::GrantFirstWorldFantasmFromAttestedMR(
    const FOGCharacterManifestationRecord& Copy,const FOGEntityId& Cause,int64 Tick,FString& Error)
{
    const FOGEntityId CopyId=Copy.ManifestationId;
    bool Found=false;
    FOGManifestationWorldFantasmStateRecord State;
    if (!Store.TryReadManifestationWorldFantasmState(CopyId,Found,State,Error)) return false;
    if (Found)
    {
        if (State.UnlockedWorldTick<=Tick) return true;
        Error=TEXT("Current Rarity MR promotion cannot predate the retained World Fantasm acquisition.");
        return false;
    }
    TUniquePtr<FOGDefinitionConsumerLease> Lease;
    if (!ResolveWorldFantasmGradeSource(Copy.IdentityId,PackageHost,true,State.GradeId,Lease,Error)) return false;
    State.ManifestationId=CopyId;
    State.UnlockedWorldTick=State.UpdatedWorldTick=Tick;
    // Acquisition grants the grade only, not a guessed battlefield expression.
    return Store.UpsertManifestationWorldFantasmState(State,Error) &&
        AppendHigherOrderHistory(Store,CopyId,TEXT("progression.world_fantasm_unlocked"),Tick,Tick,
            State.GradeId,FOGContentId(),State.ExpressionProfileId,State.EvolutionStateJson,FString(),Error,Cause);
}

bool FOGHigherOrderProgressionService::ResolveWorldFantasmGradeSource(const FOGContentId& Identity,
    FOGOptionalPackageHost* Host,bool bActionTransaction,FOGContentId& Grade,
    TUniquePtr<FOGDefinitionConsumerLease>& Lease,FString& Error)
{
    Grade=FOGContentId(); Lease.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    if (!IsInGameThread() || !Library || !Identity.IsValid() || Library->bDiscovering || Library->bPublishing ||
        (bActionTransaction && !Library->bDiscovered))
    { Error=TEXT("Direct MR requires the published immutable Character Identity."); return false; }
    auto* Source=Cast<UOGCharacterIdentityAsset>(Library->Resolve(TEXT("character_identity"),Identity));
    if (!Source || Source->DefinitionId!=Identity || Source->Identity.IdentityId!=Identity ||
        !Source->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("Direct MR could not prove an immutable Character Origin Rarity."); return false; }
    Lease=Library->AcquireConsumerInternal(TEXT("character_identity"),Identity,Source,Host,Error,false,bActionTransaction);
    if (!Lease) return false;
    for (const auto& Band:OriginGradeBands)
        if (Band.Rarity==Source->Identity.OriginRarity)
        { Grade=FOGContentId(Band.Fantasm); return true; }
    Error=TEXT("The immutable Origin Rarity has no established World Fantasm grade.");
    return false;
}

bool FOGHigherOrderProgressionService::ValidateGachaDirectMRGradeSource(const FOGContentId& Identity,
    FOGOptionalPackageHost* Host,FString& Error)
{
    FOGContentId Grade; TUniquePtr<FOGDefinitionConsumerLease> Lease;
    return ResolveWorldFantasmGradeSource(Identity,Host,false,Grade,Lease,Error);
}

bool FOGHigherOrderProgressionService::UnlockOrEvolveWorldFantasm(
    const FOGManifestationWorldFantasmStateRecord& State,FString& OutError)
{
    OutError.Reset();
    if (!ResolvedQualification(Store,State.ManifestationId,State.UpdatedWorldTick,State.EvolutionStateJson,
        EOGCharacterAdvancementOperation::WorldFantasm,State.GradeId,State.ExpressionProfileId,nullptr,OutError)) return false;
    bool PreparedCopy=false; FOGContentId GradeIdentity; TUniquePtr<FOGDefinitionConsumerLease> GradeLease;
    if (!PrepareGradeAuthority(Store,PackageHost,State.ManifestationId,State.GradeId,true,PreparedCopy,GradeIdentity,GradeLease,OutError)) return false;
    if (!Store.BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed)
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; World Fantasm rollback failed: ")+Failure;
        }
    };
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,State.ManifestationId,State.UnlockedWorldTick,true,HasCopy,Copy,OutError) ||
        !ReconfirmGradeIdentity(PreparedCopy,GradeIdentity,HasCopy,Copy,OutError)) return false;
    bool Existing=false; FOGManifestationWorldFantasmStateRecord Prior;
    if (!Store.TryReadManifestationWorldFantasmState(State.ManifestationId,Existing,Prior,OutError)) return false;
    if (!Existing && Copy.CurrentRarity!=TEXT("MR"))
    { OutError=TEXT("World Fantasm first unlock requires Current Rarity MR."); return false; }
    if (!Existing && !CheckAuthoredMRChronology(Store,Copy,State.UnlockedWorldTick,OutError)) return false;
    // The retained published Identity determines the direct base grade;
    // the canonical store also prohibits subsequent grade replacement.
    const bool Changed=!Existing || Prior.ExpressionProfileId!=State.ExpressionProfileId ||
        NormalizeHigherOrderJson(Prior.EvolutionStateJson)!=NormalizeHigherOrderJson(State.EvolutionStateJson);
    if (!Store.UpsertManifestationWorldFantasmState(State,OutError)) return false;
    if (Changed && !AppendHigherOrderHistory(Store,State.ManifestationId,
            Existing?TEXT("progression.world_fantasm_evolved"):TEXT("progression.world_fantasm_unlocked"),
            State.UnlockedWorldTick,State.UpdatedWorldTick,State.GradeId,Prior.ExpressionProfileId,
            State.ExpressionProfileId,State.EvolutionStateJson,FString(),OutError)) return false;
    if (!Store.CommitTransaction(OutError)) return false;
    Committed=true;
    return true;
}

bool FOGHigherOrderProgressionService::UnlockOrEvolveProtagonistWorldManifestation(
    const FOGProtagonistWorldManifestationStateRecord& State,FString& OutError)
{
    OutError.Reset();
    if (!ResolvedQualification(Store,State.OwnerEntityId,State.UpdatedWorldTick,State.ProvenanceStateJson,
        EOGCharacterAdvancementOperation::PersonalWorld,{},State.ExpressionProfileId,nullptr,OutError)) return false;
    if (!Store.BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed)
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; personal World Manifestation rollback failed: ")+Failure;
        }
    };
    bool HasCopy=false; FOGCharacterManifestationRecord Copy;
    if (!CheckOwnedProgression(Store,State.OwnerEntityId,State.UnlockedWorldTick,false,HasCopy,Copy,OutError)) return false;
    if (HasCopy)
    { OutError=TEXT("Collectible Manifestations do not use the protagonist's intrinsic World Manifestation record."); return false; }
    if (!IsCanonicalProtagonist(Store,State.OwnerEntityId,OutError)) return false;
    // No collectible rarity or hidden pseudo-rarity is consulted. Provenance
    // describes the separately qualified emergent personal-history synthesis.
    bool Existing=false; FOGProtagonistWorldManifestationStateRecord Prior;
    if (!Store.TryReadProtagonistWorldManifestationState(State.OwnerEntityId,Existing,Prior,OutError)) return false;
    const bool Changed=!Existing || Prior.ExpressionProfileId!=State.ExpressionProfileId ||
        NormalizeHigherOrderJson(Prior.EvolutionStateJson)!=NormalizeHigherOrderJson(State.EvolutionStateJson) ||
        NormalizeHigherOrderJson(Prior.ProvenanceStateJson)!=NormalizeHigherOrderJson(State.ProvenanceStateJson);
    if (!Store.UpsertProtagonistWorldManifestationState(State,OutError)) return false;
    if (Changed && !AppendHigherOrderHistory(Store,State.OwnerEntityId,
            Existing?TEXT("progression.personal_world_evolved"):TEXT("progression.personal_world_unlocked"),
            State.UnlockedWorldTick,State.UpdatedWorldTick,FOGContentId(),Prior.ExpressionProfileId,
            State.ExpressionProfileId,State.EvolutionStateJson,NormalizeHigherOrderJson(State.ProvenanceStateJson),OutError))
        return false;
    if (!Store.CommitTransaction(OutError)) return false;
    Committed=true;
    return true;
}
