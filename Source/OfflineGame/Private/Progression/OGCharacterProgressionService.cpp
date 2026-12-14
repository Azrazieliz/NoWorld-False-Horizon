#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Progression/OGCharacterVersionMechanics.h"
#include "OGPreparedVersionTransition.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGCombatVitalityService.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGPhysicalItemStack.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
#include "Misc/ScopeExit.h"
#include "Misc/LexFromString.h"

bool FOGCharacterProgressionService::ValidateManifestationExists(
    const FOGEntityId& ManifestationId,
    FString& OutError) const
{
    bool bFound = false;
    FOGCharacterManifestationRecord Manifestation;
    if (!Store.TryReadCharacterManifestation(
            ManifestationId,
            bFound,
            Manifestation,
            OutError))
    {
        return false;
    }

    if (!bFound || !Manifestation.IsLiveLifecycle())
    {
        OutError =
            TEXT("Character progression requires a live canonical Manifestation.");
        return false;
    }

    return true;
}

bool FOGCharacterProgressionService::LearnSkill(
    const FOGEntitySkillRecord& Skill,
    const TArray<FOGSkillProvenanceRecord>& Provenance,
    FString& OutError)
{
    OutError.Reset();
    if (!Skill.OwnerEntityId.IsValid() || !Skill.SkillId.IsValid() ||
        Skill.LearnedWorldTick < 0 || Skill.CurrentState.IsNone())
    {
        OutError = TEXT("Skill-learning request is invalid.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    const auto Rollback = [&]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        return false;
    };

    bool Found=false; FOGCharacterManifestationRecord Copy;
    FName OwnerKind; FString OwnerState; int64 OwnerRevision = 0;
    if (!Store.TryReadEntity(Skill.OwnerEntityId, Found, OwnerKind, OwnerState, OwnerRevision, OutError)) return Rollback();
    if (!Found)
    { OutError=TEXT("Skill changes require an existing canonical learner."); return Rollback(); }
    if (!Store.TryReadCharacterManifestation(Skill.OwnerEntityId,Found,Copy,OutError)) return Rollback();
    if (Found != (OwnerKind == TEXT("character_manifestation")) ||
        (Found && (!Copy.IsLiveLifecycle() || Copy.ManifestationId != Skill.OwnerEntityId)))
    { OutError=TEXT("Skill changes cannot modify a retired or incomplete Manifestation."); return Rollback(); }

    TArray<FOGEntitySkillRecord> Existing;
    if (!Store.ListEntitySkills(Skill.OwnerEntityId, Existing, OutError)) return Rollback();
    const auto* Previous = Existing.FindByPredicate([&](const auto& Row)
        { return Row.SkillId == Skill.SkillId; });
    if (Found && !Previous && (Copy.AcquisitionWorldTick < 0 || Skill.LearnedWorldTick < Copy.AcquisitionWorldTick))
    { OutError=TEXT("New skill learning cannot predate the Manifestation's own acquisition."); return Rollback(); }
    const FString RequestedState = Skill.DevelopmentStateJson.IsEmpty() ? TEXT("{}") : Skill.DevelopmentStateJson;
    const bool bStateChanged = !Previous || Previous->CurrentState != Skill.CurrentState ||
        Previous->DevelopmentStateJson != RequestedState;
    if (bStateChanged && Provenance.IsEmpty())
    {
        OutError = TEXT("New learning or a skill-state change requires explicit causal provenance.");
        return Rollback();
    }
    for (const auto& Source : Provenance)
    {
        if (Source.OwnerEntityId != Skill.OwnerEntityId || Source.SkillId != Skill.SkillId ||
            Source.SourceKind.IsNone() || Source.SourceContentOrEntityId.TrimStartAndEnd().IsEmpty() ||
            Source.SourceWorldTick < 0 || (!Previous && Source.SourceWorldTick > Skill.LearnedWorldTick))
        {
            OutError = TEXT("Skill provenance must match the canonical learner and technique, with a valid causal source and time.");
            return Rollback();
        }
    }

    TArray<FOGSkillProvenanceRecord> Recorded;
    if (Previous && !Store.ListSkillProvenance(Skill.OwnerEntityId, Skill.SkillId, Recorded, OutError))
        return Rollback();
    int64 LatestEvidenceTick = Previous ? Previous->LearnedWorldTick : 0;
    for (const auto& Source : Recorded)
        LatestEvidenceTick = FMath::Max(LatestEvidenceTick, Source.SourceWorldTick);
    if (Previous && Previous->bHasStateObservedWorldTick)
        LatestEvidenceTick = FMath::Max(LatestEvidenceTick, Previous->StateObservedWorldTick);
    const auto HasSource = [](const TArray<FOGSkillProvenanceRecord>& Rows, const FOGSkillProvenanceRecord& Source)
    {
        return Rows.ContainsByPredicate([&](const auto& Row)
        {
            return Row.SourceKind == Source.SourceKind &&
                Row.SourceContentOrEntityId.Equals(Source.SourceContentOrEntityId, ESearchCase::CaseSensitive);
        });
    };
    TArray<FOGSkillProvenanceRecord> NewSources;
    TOptional<int64> LatestNewSource;
    for (const auto& Source : Provenance)
    {
        // Only a source that will actually persist can date the transition.
        if (HasSource(Recorded, Source) || HasSource(NewSources, Source)) continue;
        NewSources.Add(Source);
        LatestNewSource = FMath::Max(LatestNewSource.Get(0), Source.SourceWorldTick);
    }
    if (Previous && bStateChanged &&
        (!LatestNewSource.IsSet() || LatestNewSource.GetValue() < LatestEvidenceTick))
    {
        OutError = TEXT("Changing an existing technique requires a new causal source at or after the recorded evidence.");
        return Rollback();
    }

    // Incoming state cannot select its own observation clock; acquisition and
    // newly committed state-changing evidence are the authoritative dates.
    if (bStateChanged)
    {
        FOGEntitySkillRecord Causal = Skill;
        if (Previous) Causal.LearnedWorldTick = Previous->LearnedWorldTick;
        const bool bNewLifecycle = !Previous || Previous->CurrentState != Skill.CurrentState;
        Causal.bHasStateObservedWorldTick = bNewLifecycle || (Previous && Previous->bHasStateObservedWorldTick);
        Causal.StateObservedWorldTick = !Previous ? Causal.LearnedWorldTick :
            (bNewLifecycle ? LatestNewSource.GetValue() : Previous->StateObservedWorldTick);
        if (!Store.UpsertEntitySkill(Causal, OutError)) return Rollback();
    }
    for (const auto& Source : NewSources)
        if (!Store.UpsertSkillProvenance(Source, OutError)) return Rollback();
    if (!Store.CommitTransaction(OutError)) return Rollback();
    return true;
}

bool FOGCharacterProgressionService::ReadSkillStateAt(const FOGEntitySkillRecord& Skill, FName RequiredState,
    int64 Tick, bool& bMatches, FString& OutError) const
{
    return ReadSkillStateAt(Store,Skill,RequiredState,Tick,bMatches,OutError);
}

bool FOGCharacterProgressionService::ReadSkillStateAt(const IOGWorldStore& ReadStore,
    const FOGEntitySkillRecord& Skill,FName RequiredState,int64 Tick,bool& bMatches,FString& OutError)
{
    bMatches = false;
    if (Tick < 0 || Skill.LearnedWorldTick < 0 || RequiredState.IsNone())
    {
        OutError = TEXT("An exact technique and valid observation tick are required.");
        return false;
    }
    if (Skill.LearnedWorldTick > Tick) return true; // Known not yet learned.
    if (Skill.bHasStateObservedWorldTick && Skill.StateObservedWorldTick > Tick)
    {
        OutError = TEXT("A later technique state cannot prove the required state at this deadline.");
        return false;
    }
    if (!Skill.bHasStateObservedWorldTick)
    {
        // Compatibility for legitimately undated historical rows. We cannot
        // identify which of their sources changed state, so later known
        // evidence makes the earlier state indeterminate rather than failed.
        TArray<FOGSkillProvenanceRecord> Sources;
        if (!ReadStore.ListSkillProvenance(Skill.OwnerEntityId, Skill.SkillId, Sources, OutError)) return false;
        if (Sources.ContainsByPredicate([Tick](const auto& Source) { return Source.SourceWorldTick > Tick; }))
        {
            OutError = TEXT("Legacy technique state cannot precede its retained proficiency evidence.");
            return false;
        }
    }
    bMatches = Skill.CurrentState == RequiredState;
    return true;
}

bool FOGCharacterProgressionService::ReadRouteObservationTick(const FOGManifestationRouteNodeRecord& Node,
    TOptional<int64>& OutObservation,FString& Error)
{
    OutObservation.Reset();
    TSharedPtr<FJsonObject> State;
    if ((Node.bHasEnteredWorldTick && Node.EnteredWorldTick<0) ||
        (Node.bHasCompletedWorldTick && Node.CompletedWorldTick<0) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(
            Node.StateJson.IsEmpty()?TEXT("{}"):Node.StateJson),State) || !State)
    { Error=TEXT("Canonical route has invalid milestones or state."); return false; }
    if (!State->HasField(RouteObservationClockField)) return true;
    FString Exact;
    int64 Tick=0;
    if (!State->TryGetStringField(RouteObservationClockField,Exact) || !LexTryParseString(Tick,*Exact) ||
        LexToString(Tick)!=Exact || Tick<0 ||
        (Node.bHasEnteredWorldTick && Tick<Node.EnteredWorldTick) ||
        (Node.bHasCompletedWorldTick && Tick<Node.CompletedWorldTick))
    { Error=TEXT("Canonical route has an invalid exact state observation."); return false; }
    OutObservation=Tick;
    return true;
}

bool FOGCharacterProgressionService::ValidateCurrentRouteAt(
    const FOGManifestationRouteNodeRecord& Node,int64 Tick,FString& Error)
{
    TOptional<int64> Observation;
    if (!ReadRouteObservationTick(Node,Observation,Error)) return false;
    if (Tick<0 || (Observation.IsSet() && Observation.GetValue()>Tick) ||
        (Node.bHasEnteredWorldTick && Node.EnteredWorldTick>Tick) ||
        (Node.bHasCompletedWorldTick && Node.CompletedWorldTick>Tick))
    { Error=TEXT("Current development route state cannot establish earlier authority."); return false; }
    return true;
}

bool FOGCharacterProgressionService::SetRouteNode(
    const FOGManifestationRouteNodeRecord& Node,int64 WorldTick,FString& OutError)
{
    if (!ValidateManifestationExists(
            Node.ManifestationId,
            OutError))
    {
        return false;
    }

    return Store.UpsertManifestationRouteNode(Node,OutError,WorldTick);
}

bool FOGCharacterProgressionService::ReadFormObservationTick(const FOGManifestationFormRecord& Form,
    TOptional<int64>& OutObservation,FString& Error)
{
    OutObservation.Reset();
    TSharedPtr<FJsonObject> State;
    if (Form.UnlockedWorldTick<0 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(
            Form.StateJson.IsEmpty()?TEXT("{}"):Form.StateJson),State) || !State)
    { Error=TEXT("Canonical form has invalid unlock history or state."); return false; }
    if (!State->HasField(FormObservationClockField)) return true;
    FString Exact;
    int64 Tick=0;
    if (!State->TryGetStringField(FormObservationClockField,Exact) || !LexTryParseString(Tick,*Exact) ||
        LexToString(Tick)!=Exact || Tick<Form.UnlockedWorldTick)
    { Error=TEXT("Canonical form has an invalid exact state observation."); return false; }
    OutObservation=Tick;
    return true;
}

bool FOGCharacterProgressionService::ValidateCurrentFormAt(
    const FOGManifestationFormRecord& Form,int64 Tick,FString& Error)
{
    TOptional<int64> Observation;
    if (!ReadFormObservationTick(Form,Observation,Error)) return false;
    if (Tick<Form.UnlockedWorldTick || Observation.Get(Form.UnlockedWorldTick)>Tick)
    { Error=TEXT("Current form state cannot qualify before its retained observation."); return false; }
    return true;
}

bool FOGCharacterProgressionService::UnlockOrUpdateForm(
    const FOGManifestationFormRecord& Form,int64 WorldTick,FString& OutError)
{
    if (!ValidateManifestationExists(
            Form.ManifestationId,
            OutError))
    {
        return false;
    }

    return Store.UpsertManifestationForm(Form,OutError,WorldTick);
}

bool FOGCharacterProgressionService::SetReinforcement(
    const FOGManifestationReinforcementRecord& Reinforcement,
    FString& OutError)
{
    if (!ValidateManifestationExists(
            Reinforcement.ManifestationId,
            OutError))
    {
        return false;
    }

    return Store.UpsertManifestationReinforcement(
        Reinforcement,
        OutError);
}

bool FOGCharacterProgressionService::TransitionVersion(const FOGEntityId& Owner,const FOGEntityId& Copy,
    const FOGContentId& RuleId,int64 WorldTick,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGCharacterVersionTransitionDefinition>(Library->Resolve(TEXT("character_version_transition"),RuleId)):nullptr;
    if (!Rule || Rule->DefinitionId!=RuleId)
    { Error=TEXT("Version transition requires a published exact rule."); return false; }
    auto Lease=Library->AcquireConsumer(TEXT("character_version_transition"),RuleId,Rule,PackageHost,Error);
    if (!Lease) return false;
    return TransitionResolved(Owner,Copy,*Rule,WorldTick,Error);
}
bool FOGCharacterProgressionService::ValidateRetainedVersionEquipment(IOGWorldStore& Store,
    const FOGCharacterManifestationRecord& Next,int64 WorldTick,FOGEquipmentCatalog& Catalog,
    bool& HasManagedEquipment,FString& Error)
{
    HasManagedEquipment=false;
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(Next.ManifestationId,Bindings,Error)) return false;
    for (const auto& Binding : Bindings)
        if (!FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error)) return false;
    if (!Bindings.IsEmpty())
    {
        if (!FOGEquipmentCatalog::LoadInstalled(Catalog,Error,false)) return false;
        for (const auto& B:Bindings)
        {
            bool Found=false;
            FOGItemInstanceRecord Item;
            TArray<FOGItemModifierRecord> Modifiers;
            if (!Store.TryReadItemInstance(B.ItemId,Found,Item,Error) ||
                !Store.ListItemModifiers(B.ItemId,Modifiers,Error)) return false;
            if (!Found || Item.ItemId!=B.ItemId || B.WearerEntityId!=Next.ManifestationId ||
                (Item.OwnerEntityId!=Next.OwningRulerId && Item.OwnerEntityId!=Next.ManifestationId) ||
                !Catalog.FindRule(Next,B.SlotId,Item) || !Modifiers.IsEmpty())
            { Error=TEXT("Transition requires an authored compatible mechanical rule for every retained equipped item."); return false; }
            bool Available=false;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,WorldTick,Available,Error)) return false;
            if (!Available)
            { Error=TEXT("Version transition cannot carry equipment from after the transition."); return false; }
        }
    }
    HasManagedEquipment=!Bindings.IsEmpty();
    return true;
}

bool FOGCharacterProgressionService::TransitionResolved(const FOGEntityId& Owner,const FOGEntityId& Copy,
    const UOGCharacterVersionTransitionDefinition& Rule,int64 WorldTick,FString& Error,
    FPreparePresentation PreparePresentation,const FOGCanonicalReadStamp* ExpectedSource,
    UOGGameCoreSubsystem* Core,const FOGVersionMechanicsReview* Reviewed,TFunction<void()> PublishPresentation)
{
    Error.Reset();
    if (!Owner.IsValid() || !Copy.IsValid() || WorldTick<0 || !Rule.ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("Invalid owned Version transition."); return false; }
    if ((Core!=nullptr)!=(Reviewed!=nullptr) || (Reviewed && (!ExpectedSource || !PreparePresentation ||
        !IsValid(Core) || Core->GetWorldStore()!=&Store || Core->GetCanonicalWorldTick()!=WorldTick ||
        !FOGCharacterVersionMechanics::MatchesBoundary(*Core,Copy,*Reviewed))))
    { Error=TEXT("The form change no longer matches the original mechanical preparation."); return false; }
    FOGResolvedSkillSet TargetKit; FOGCombatStats TargetStats;
    if (!UOGCharacterGameplayDefinition::ResolveInstalledKit(Rule.IdentityId,Rule.ToVersionId,TargetKit,Error) ||
        TargetKit.CurrentForm!=Rule.ToVersionId ||
        !UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Rule.IdentityId,Rule.ToVersionId,TargetStats,Error))
    { if (Error.IsEmpty()) Error=TEXT("Target Version has no exact installed kit and base statistics."); return false; }
    // Keep the live encounter locked through rollback as well as publication.
    // A direct/non-embodied caller cannot acquire this path.
    TUniquePtr<FOGPreparedVersionTransition> Encounter;
    if (Reviewed && Reviewed->Battle.IsValid())
    {
        if (!PublishPresentation || Store.IsWriteTransactionActive())
        { Error=TEXT("An active form needs the original owning publication and an idle source boundary."); return false; }
        Encounter.Reset(new FOGPreparedVersionTransition(*Core));
    }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT { if (!Committed) { FString Failure; if (!Store.RollbackTransaction(Failure)) Error+=TEXT("; Version rollback failed: ")+Failure; } };
    if (ExpectedSource)
    {
        FOGCanonicalReadStamp Locked;
        if (!Store.TryGetActiveTransactionReadStamp(Locked) || Locked.DatabaseEpoch!=ExpectedSource->DatabaseEpoch ||
            Locked.DataVersion!=ExpectedSource->DataVersion || Locked.LocalChanges!=ExpectedSource->LocalChanges ||
            Locked.TransactionDepth!=1 || !PreparePresentation)
        { Error=TEXT("The reviewed Version change no longer has the same committed source."); return false; }
    }
    bool Found=false; FOGCharacterManifestationRecord M;
    if (!Store.TryReadCharacterManifestation(Copy,Found,M,Error)) return false;
    if (!Found || !M.IsLiveLifecycle() || M.OwningRulerId!=Owner || M.IdentityId!=Rule.IdentityId ||
        M.ActiveVersionId!=Rule.FromVersionId || M.AcquisitionWorldTick<0 || M.AcquisitionWorldTick>WorldTick)
    { Error=TEXT("Version transition does not match the live owned copy or its continuing state."); return false; }
    TArray<FOGWorldEvent> PriorVersions;
    if (!Store.ListWorldEvents(Copy,TEXT("character.version_transition"),false,1,PriorVersions,Error)) return false;
    if (!PriorVersions.IsEmpty() && PriorVersions[0].WorldTick>WorldTick)
    { Error=TEXT("Version transition cannot precede a prior committed Version transition."); return false; }
    if (M.LifecycleState==TEXT("grand"))
    {
        TArray<FOGCharacterConvergenceRecord> Convergences;
        if (!Store.ListCharacterConvergencesByIdentity(M.IdentityId,Convergences,Error)) return false;
        if (Convergences.ContainsByPredicate([&](const auto& Row)
            { return Row.ResultManifestationId==Copy && Row.WorldTick>WorldTick; }))
        { Error=TEXT("Version transition cannot precede a prior committed Convergence of this copy."); return false; }
    }
    TArray<FOGManifestationFormRecord> Forms;
    if (!Store.ListManifestationForms(Copy,Forms,Error)) return false;
    const auto* Acquired=Forms.FindByPredicate([&](const auto& F){return F.FormId==Rule.RequiredFormId &&
        F.State==TEXT("unlocked") && F.UnlockedWorldTick<=WorldTick;});
    if (!Acquired)
    { Error=TEXT("This Manifestation has not acquired the required form."); return false; }
    if (!ValidateCurrentFormAt(*Acquired,WorldTick,Error)) return false;
    // Ordinary authored forms may be associated with a Version by the
    // transition rule itself. A synthesized/inherited explicit association
    // is stronger evidence and cannot be reinterpreted as a different body.
    TSharedPtr<FJsonObject> FormState;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(
        Acquired->StateJson.IsEmpty()?TEXT("{}"):Acquired->StateJson),FormState) || !FormState)
    { Error=TEXT("Acquired form state is malformed."); return false; }
    if (FormState->HasField(TEXT("version_id")))
    {
        FString Associated;
        if (!FormState->TryGetStringField(TEXT("version_id"),Associated) || FOGContentId(Associated)!=Rule.ToVersionId)
        { Error=TEXT("The acquired form does not express this exact target Version."); return false; }
    }
    FOGCharacterManifestationRecord Next=M; Next.ActiveVersionId=Rule.ToVersionId;
    FOGEquipmentCatalog Catalog;
    FOGVersionMechanicsReview Authorized;
    if (!FOGCharacterVersionMechanics::ReadEquipment(Store,M,Rule,WorldTick,Catalog,Authorized.Equipment,Error)) return false;
    if (Reviewed ? Authorized.Equipment!=Reviewed->Equipment :
        Authorized.Equipment.ContainsByPredicate([](const auto& Row){return Row.FromSlot!=Row.ToSlot;}))
    { Error=TEXT("A slot change requires its exact equipment review and native preparation."); return false; }
    const auto* MechanicalCatalog=Authorized.Equipment.IsEmpty()?nullptr:&Catalog;
    FOGCombatVitalityService Vitality(Store); FOGOwnedVitalityTransition Before;
    if (Encounter)
    {
        if (!Encounter->Capture(M,Rule,*Reviewed,Catalog,WorldTick,Error)) return false;
    }
    else
    {
        if (!Vitality.CaptureOwnedStatTransition(Copy,MechanicalCatalog,Before,Error,WorldTick)) return false;
        if (Reviewed && (Before.Prior.LifeId!=Reviewed->Life || Before.Prior.ReceiptId!=Reviewed->VitalityReceipt))
        { Error=TEXT("The character's prior vitality or life changed before the reviewed transition."); return false; }
    }
    if (!Store.UpsertManifestationWithVersionEvidence(Next,WorldTick,Error)) return false;
    FOGWorldEvent Event; Event.EventId=FOGEntityId::NewId(); Event.EventType=TEXT("character.version_transition");
    Event.WorldTick=WorldTick; Event.PrimaryEntity=Copy; Event.RelatedEntities={Copy,Owner}; Event.bChronicleEligible=true;
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("transition_id"),Event.EventId.ToString());
    Payload->SetStringField(TEXT("owner_id"),Owner.ToString());
    Payload->SetStringField(TEXT("manifestation_id"),Copy.ToString());
    Payload->SetStringField(TEXT("rule_id"),Rule.DefinitionId.ToString());
    Payload->SetStringField(TEXT("identity_id"),Rule.IdentityId.ToString());
    Payload->SetStringField(TEXT("from_version"),Rule.FromVersionId.ToString());
    Payload->SetStringField(TEXT("to_version"),Rule.ToVersionId.ToString());
    Payload->SetStringField(TEXT("acquired_form"),Rule.RequiredFormId.ToString());
    Payload->SetStringField(TEXT("form_unlocked_tick_exact"),LexToString(Acquired->UnlockedWorldTick));
    if (!FOGCharacterVersionMechanics::ApplyEquipment(Store,Next,Authorized,Catalog,Event,*Payload,Error)) return false;
    if (PreparePresentation && !PreparePresentation(M,Next,*Payload,Error)) return false;
    if (!FOGCharacterVersionMechanics::VerifyEquipment(Store,Copy,Authorized,WorldTick,Error,&Event.EventId)) return false;
    if (Encounter)
    {
        if (!Encounter->Stage(Next,Rule,Catalog,Event,Payload,Error)) return false;
    }
    else if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
        !Vitality.AppendOwnedStatTransitionReceipt(Before,MechanicalCatalog,Event,Error)) return false;
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true;
    if (Encounter) Encounter->Publish(PublishPresentation);
    else if (PublishPresentation) PublishPresentation();
    return true;
}

bool FOGCharacterProgressionService::ValidateCurrentVersionAt(const IOGWorldStore& Store,const FOGCharacterManifestationRecord& Copy,
    int64 Tick,FString& Error)
{
    if (Tick<0 || !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick)
        { Error=TEXT("Current Version requires a live owned body acquired by this action."); return false; }
    // The projected Version is the current one. Never apply a later
    // expression to an older action, or fabricate an earlier body profile.
    TArray<FOGWorldEvent> LatestVersion;
    if (!Store.ListWorldEvents(Copy.ManifestationId,TEXT("character.version_transition"),false,1,LatestVersion,Error))
        return false;
    if (!LatestVersion.IsEmpty() && LatestVersion[0].WorldTick>Tick)
        { Error=TEXT("Current Version is from after this action."); return false; }
    if (Copy.LifecycleState==TEXT("grand"))
    {
        TArray<FOGCharacterConvergenceRecord> Convergences;
        if (!Store.ListCharacterConvergencesByIdentity(Copy.IdentityId,Convergences,Error))
            return false;
        if (Convergences.ContainsByPredicate([&](const auto& Row)
            { return Row.ResultManifestationId==Copy.ManifestationId && Row.WorldTick>Tick; }))
            { Error=TEXT("Current Grand Version is from after this action."); return false; }
    }
    return true;
}
