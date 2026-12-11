#include "Progression/OGGrandConvergenceService.h"
#include "Combat/OGCombatVitalityService.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGPhysicalItemStack.h"
#include "Progression/OGGrandConvergenceDefinition.h"
#include "Progression/OGHigherOrderProgressionService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"

#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"

namespace
{
bool ResolveReinforcementProof(const IOGWorldStore& Store,const FOGCharacterManifestationRecord& Copy,
    const FOGManifestationReinforcementRecord& Reinforcement,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out.Reset();
    TSharedPtr<FJsonObject> State;
    if (!Reinforcement.bMaxReinforced || Reinforcement.UpdatedWorldTick>Tick ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Reinforcement.StateJson),State) || !State)
    { Error=TEXT("Grand Convergence requires an actual resolved maximum-reinforcement endpoint."); return false; }
    const auto SaveProof=[&](const FOGWorldEvent& Event,const FString& Definition)
    {
        Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("manifestation_id"),Copy.ManifestationId.ToString());
        Out->SetStringField(TEXT("receipt_id"),Event.EventId.ToString()); Out->SetStringField(TEXT("definition_id"),Definition);
        Out->SetStringField(TEXT("reinforcement_state"),Reinforcement.ReinforcementState.ToString());
        Out->SetStringField(TEXT("completed_world_tick_exact"),LexToString(Event.WorldTick));
    };
    // New authored development keeps the exact issuing immutable receipt. A
    // caller-set completion flag alone cannot become Convergence authority.
    const TArray<TSharedPtr<FJsonValue>>* Provenance=nullptr;
    if (State->TryGetArrayField(TEXT("development_provenance"),Provenance))
        for (int32 Index=Provenance->Num()-1;Index>=0;--Index)
        {
            const auto Value=(*Provenance)[Index]; auto Entry=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
            FString Id; FGuid Guid;
            if (!Entry || !Entry->TryGetStringField(TEXT("receipt_id"),Id) || !FGuid::Parse(Id,Guid)) continue;
            bool Found=false; FOGWorldEvent Event;
            if (!Store.TryReadWorldEvent(FOGEntityId(Guid),Found,Event,Error)) return false;
            TSharedPtr<FJsonObject> Payload; const TArray<TSharedPtr<FJsonValue>>* Operations=nullptr; FString Definition;
            if (!Found || Event.EventType!=TEXT("character.advancement_applied") || Event.PrimaryEntity!=Copy.ManifestationId ||
                Event.WorldTick>Reinforcement.UpdatedWorldTick || Event.WorldTick<Copy.AcquisitionWorldTick ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload ||
                !Payload->TryGetStringField(TEXT("definition_id"),Definition) || !Payload->TryGetArrayField(TEXT("operations"),Operations)) continue;
            for (const auto& O:*Operations)
            {
                auto Operation=O && O->Type==EJson::Object?O->AsObject():nullptr;
                FString Kind,Result; bool Complete=false;
                if (Operation && Operation->TryGetStringField(TEXT("kind"),Kind) && Kind==TEXT("reinforcement") &&
                    Operation->TryGetStringField(TEXT("state"),Result) && FName(*Result)==Reinforcement.ReinforcementState &&
                    Operation->TryGetBoolField(TEXT("complete"),Complete) && Complete)
                { SaveProof(Event,Definition); return true; }
            }
        }
    // The existing authored DevelopmentCatalog service already resolves its
    // character-specific routes, facts, materials and costs. Preserve that
    // producer as equally valid evidence; do not require a replacement catalog.
    TSet<FString> Completed;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (State->TryGetArrayField(TEXT("completed_development"),Rows))
        for (const auto& Row:*Rows) if (Row && Row->Type==EJson::String) Completed.Add(Row->AsString());
    FOGWorldEventCursor Cursor;
    for (;;)
    {
        TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Copy.ManifestationId,TEXT("character.development_applied"),false,128,Cursor,Events,Next,Error)) return false;
        for (const auto& Event:Events)
        {
            TSharedPtr<FJsonObject> Payload; FString Development,Owner; bool Complete=false;
            if (Event.PrimaryEntity!=Copy.ManifestationId || Event.WorldTick>Reinforcement.UpdatedWorldTick ||
                Event.WorldTick<Copy.AcquisitionWorldTick || !Event.RelatedEntities.Contains(Copy.OwningRulerId) ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload ||
                !Payload->TryGetStringField(TEXT("ruler_id"),Owner) || Owner!=Copy.OwningRulerId.ToString() ||
                !Payload->TryGetStringField(TEXT("development_id"),Development) || !Completed.Contains(Development) ||
                !Payload->TryGetBoolField(TEXT("completed_ceiling"),Complete) || !Complete) continue;
            SaveProof(Event,Development); return true;
        }
        if (!Next.EventId.IsValid()) break;
        if (Next.EventId==Cursor.EventId) { Error=TEXT("Maximum-reinforcement qualification history did not advance."); return false; }
        Cursor=Next;
    }
    Error=TEXT("Maximum reinforcement is asserted but has no retained authored completion receipt; its original qualification must be recovered.");
    return false;
}
}

bool FOGGrandConvergenceService::PerformConvergence(
    FOGCharacterManifestationRecord ResultManifestation,
    const TArray<FOGEntityId>& SourceManifestationIds,
    const TArray<FOGContentId>& SourceLineageIds,
    const FOGContentId& RuleId,
    int64 WorldTick,
    const FString& StateJson,
    FOGEntityId& OutConvergenceId,
    FString& OutError)
{
    return PerformConvergence(
        MoveTemp(ResultManifestation),
        SourceManifestationIds,
        SourceLineageIds,
        RuleId,
        WorldTick,
        StateJson,
        false,
        OutConvergenceId,
        OutError);
}

bool FOGGrandConvergenceService::PerformConvergence(
    FOGCharacterManifestationRecord ResultManifestation,
    const TArray<FOGEntityId>& SourceManifestationIds,
    const TArray<FOGContentId>& SourceLineageIds,
    const FOGContentId& RuleId,
    int64 WorldTick,
    const FString& StateJson,
    bool bExplicitlyConfirmProtectedSources,
    FOGEntityId& OutConvergenceId,
    FString& OutError)
{
    OutConvergenceId=FOGEntityId(); OutError.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGGrandConvergenceDefinition>(Library->Resolve(TEXT("convergence"),RuleId)):nullptr;
    if (!Rule || Rule->DefinitionId!=RuleId)
    { OutError=TEXT("Grand Convergence requires its published character-specific rule."); return false; }
    TSharedPtr<FJsonObject> SourceProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,PackageHost,SourceProvenance,OutError)) return false;
    return PerformResolved(MoveTemp(ResultManifestation),SourceManifestationIds,SourceLineageIds,
        *Rule,WorldTick,StateJson,bExplicitlyConfirmProtectedSources,OutConvergenceId,OutError);
}
bool FOGGrandConvergenceService::PerformResolved(
    FOGCharacterManifestationRecord ResultManifestation,const TArray<FOGEntityId>& SourceManifestationIds,
    const TArray<FOGContentId>& SourceLineageIds,const UOGGrandConvergenceDefinition& Rule,int64 WorldTick,
    const FString& StateJson,bool bExplicitlyConfirmProtectedSources,FOGEntityId& OutConvergenceId,FString& OutError)
{
    OutConvergenceId=FOGEntityId(); OutError.Reset();
    const auto RuleId=Rule.DefinitionId;
    if (!Rule.ValidateDefinition(OutError)) return false;
    if (ResultManifestation.IdentityId!=Rule.IdentityId ||
        SourceManifestationIds.Num()!=Rule.Lineages.Num() || SourceLineageIds.Num()!=Rule.Lineages.Num())
    { OutError=TEXT("Selected copies do not match this Identity's exact Convergence Set."); return false; }
    FOGResolvedSkillSet ResultKit;
    if (!UOGCharacterGameplayDefinition::ResolveInstalledKit(Rule.IdentityId,Rule.ResultVersionId,ResultKit,OutError) ||
        ResultKit.CurrentForm!=Rule.ResultVersionId)
    { if (OutError.IsEmpty()) OutError=TEXT("Convergence result must resolve its exact installed Version."); return false; }
    for (const auto& R:Rule.SkillSynthesis)
        if (!ResultKit.ActiveSkills.Contains(R.Output) && !ResultKit.PassiveSkills.Contains(R.Output) &&
            !ResultKit.IsUltimate(R.Output))
        { OutError=TEXT("A synthesized skill is absent from the actual result Version kit."); return false; }
    for (const auto& R:Rule.FormSynthesis)
    {
        FOGResolvedSkillSet FormKit;
        if (!UOGCharacterGameplayDefinition::ResolveInstalledKit(Rule.IdentityId,R.VersionId,FormKit,OutError) ||
            FormKit.CurrentForm!=R.VersionId)
        { if (OutError.IsEmpty()) OutError=TEXT("Synthesized form must resolve its exact installed Version."); return false; }
    }
    if (!ResultManifestation.ManifestationId.IsValid() ||
        !ResultManifestation.OwningRulerId.IsValid() ||
        !ResultManifestation.IdentityId.IsValid() ||
        !RuleId.IsValid() ||
        WorldTick < 0 ||
        SourceManifestationIds.IsEmpty() ||
        (!SourceLineageIds.IsEmpty() &&
         SourceLineageIds.Num() !=
             SourceManifestationIds.Num()))
    {
        OutError =
            TEXT("Grand Convergence request is invalid.");
        return false;
    }

    // All validation, synthesis writes and retirement refer to the same
    // transaction, including uniqueness of the existing Grand result.
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted=false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; convergence rollback failed: ")+Failure;
        }
    };
    TArray<FOGCharacterManifestationRecord> Copies;
    if (!Store.ListCharacterManifestationsByOwnerAndIdentity(ResultManifestation.OwningRulerId,
            ResultManifestation.IdentityId,Copies,OutError)) return false;
    for (const auto& Copy:Copies)
        if (Copy.LifecycleState==TEXT("grand") && Copy.ManifestationId!=ResultManifestation.ManifestationId)
        {
            OutError=TEXT("Integrate new lineages into the existing Grand Manifestation; do not create a second result.");
            return false;
        }

    const FOGCharacterProgressionService Progression(Store);
    const auto CheckSkillSnapshot = [&Progression,WorldTick,&OutError](const TArray<FOGEntitySkillRecord>& Skills)
    {
        for (const auto& Skill : Skills)
        {
            bool bMatches = false;
            if (!Progression.ReadSkillStateAt(Skill,Skill.CurrentState,WorldTick,bMatches,OutError)) return false;
            if (!bMatches)
            { OutError=TEXT("Convergence cannot consume future technique progression."); return false; }
        }
        return true;
    };
    TSet<FOGContentId> SelectedLineages;
    TArray<FOGEntitySkillRecord> SourceSkills;
    TArray<FOGManifestationFormRecord> SourceForms;
    TArray<FOGManifestationRouteNodeRecord> SourceNodes;
    TArray<TSharedPtr<FJsonValue>> SourceEquipmentEvidence;
    TArray<TSharedPtr<FJsonValue>> SourceReinforcementEvidence;
    TSet<FOGEntityId> UniqueSources;
    TArray<FOGCharacterManifestationRecord> Sources;
    Sources.Reserve(
        SourceManifestationIds.Num());

    for (const FOGEntityId& SourceId :
         SourceManifestationIds)
    {
        if (!SourceId.IsValid() ||
            SourceId ==
                ResultManifestation.ManifestationId ||
            UniqueSources.Contains(SourceId))
        {
            OutError =
                TEXT("Grand Convergence contains an invalid or duplicate source Manifestation.");
            return false;
        }

        UniqueSources.Add(SourceId);

        bool bFound = false;
        FOGCharacterManifestationRecord Source;
        if (!Store.TryReadCharacterManifestation(
                SourceId,
                bFound,
                Source,
                OutError))
        {
            return false;
        }

        if (!bFound)
        {
            OutError =
                TEXT("Grand Convergence source Manifestation does not exist.");
            return false;
        }

        if (Source.OwningRulerId !=
                ResultManifestation.OwningRulerId ||
            Source.IdentityId !=
                ResultManifestation.IdentityId)
        {
            OutError =
                TEXT("Grand Convergence sources must share one owner and Character Identity.");
            return false;
        }

        if (!Source.IsLiveLifecycle() || Source.LifecycleState==TEXT("grand"))
        {
            OutError=TEXT("A retired source or the existing Grand Manifestation cannot be consumed as a separate copy.");
            return false;
        }
        TArray<FOGWorldEvent> LatestSourceVersion;
        if (!Store.ListWorldEvents(SourceId,TEXT("character.version_transition"),false,1,LatestSourceVersion,OutError))
            return false;
        if (!LatestSourceVersion.IsEmpty() && LatestSourceVersion[0].WorldTick>WorldTick)
        { OutError=TEXT("Convergence cannot consume a source before its committed Version transition."); return false; }
        if (!FOGCombatVitalityService(Store).RequireOutsideCommittedEncounter(Source.ManifestationId,OutError))
            return false;

        bool bManagementFound = false;
        FOGManifestationManagementMetadataRecord Management;
        if (!Store.TryReadManifestationManagementMetadata(
                SourceId,
                bManagementFound,
                Management,
                OutError))
        {
            return false;
        }

        if (bManagementFound &&
            (Management.bProtected ||
             Management.bLocked) &&
            !bExplicitlyConfirmProtectedSources)
        {
            OutError =
                TEXT("Grand Convergence source is Protected/Locked and requires explicit confirmation.");
            return false;
        }

        bool bReinforcementFound = false;
        FOGManifestationReinforcementRecord Reinforcement;
        if (!Store.TryReadManifestationReinforcement(
                SourceId,
                bReinforcementFound,
                Reinforcement,
                OutError))
        {
            return false;
        }

        if (!bReinforcementFound ||
            !Reinforcement.bMaxReinforced)
        {
            OutError =
                TEXT("Grand Convergence requires every selected source to be max reinforced.");
            return false;
        }
        TSharedPtr<FJsonObject> ReinforcementProof;
        if (!ResolveReinforcementProof(Store,Source,Reinforcement,WorldTick,ReinforcementProof,OutError)) return false;
        SourceReinforcementEvidence.Add(MakeShared<FJsonValueObject>(ReinforcementProof));

        const auto& Label=SourceLineageIds[Sources.Num()];
        const auto* Need=Rule.Lineages.FindByPredicate([&](const auto& L){return L.LineageId==Label;});
        if (!Need || SelectedLineages.Contains(Label) || Reinforcement.ReinforcementState!=Need->RequiredReinforcementState ||
            (Need->RequiredVersionId.IsValid() && Source.ActiveVersionId!=Need->RequiredVersionId))
        { OutError=TEXT("Source does not satisfy its distinct authored lineage and reinforcement contract."); return false; }
        SelectedLineages.Add(Label);
        TArray<FOGManifestationRouteNodeRecord> Nodes;
        TArray<FOGManifestationFormRecord> Forms;
        TArray<FOGEntitySkillRecord> Skills;
        if (!Store.ListManifestationRouteNodes(SourceId,Nodes,OutError) ||
            !Store.ListManifestationForms(SourceId,Forms,OutError) ||
            !Store.ListEntitySkills(SourceId,Skills,OutError) || !CheckSkillSnapshot(Skills)) return false;
        for (const auto& Form:Forms)
            if (!FOGCharacterProgressionService::ValidateCurrentFormAt(Form,WorldTick,OutError)) return false;
        for (const auto& Node:Nodes)
            if (!FOGCharacterProgressionService::ValidateCurrentRouteAt(Node,WorldTick,OutError)) return false;
        for (const auto& R:Need->CompletedNodes)
            if (!Nodes.ContainsByPredicate([&](const auto& N){return N.RouteId==R.RouteId &&
                N.NodeId==R.NodeId && N.State==TEXT("completed") && N.bHasCompletedWorldTick && N.CompletedWorldTick<=WorldTick;}))
            { OutError=TEXT("Selected source has not completed its required lineage."); return false; }
        for (const auto& R:Need->RequiredSkills)
            if (!Skills.ContainsByPredicate([&](const auto& S){return S.SkillId==R &&
                S.CurrentState==TEXT("learned") && S.LearnedWorldTick<=WorldTick;}))
            { OutError=TEXT("Selected source lacks required learned technique."); return false; }
        for (const auto& R:Need->RequiredForms)
            if (!Forms.ContainsByPredicate([&](const auto& F){return F.FormId==R &&
                F.State==TEXT("unlocked") && F.UnlockedWorldTick<=WorldTick;}))
            { OutError=TEXT("Selected source lacks required unlocked form."); return false; }
        if (Source.AcquisitionWorldTick>WorldTick || Reinforcement.UpdatedWorldTick>WorldTick ||
            Nodes.ContainsByPredicate([&](const auto& N){return (N.bHasEnteredWorldTick && N.EnteredWorldTick>WorldTick) || (N.bHasCompletedWorldTick && N.CompletedWorldTick>WorldTick);}) ||
            Forms.ContainsByPredicate([&](const auto& F){return F.UnlockedWorldTick>WorldTick;}))
        { OutError=TEXT("Convergence cannot consume future progression."); return false; }
        // Source slot mappings remain raw historical records. The item and
        // its provenance may later change owner or disappear; freeze the
        // proved claim in this immutable Grand history, without transferring it.
        TArray<FOGEquipmentBindingRecord> Bindings;
        if (!Store.ListEquipmentBindings(SourceId,Bindings,OutError)) return false;
        for (const auto& Binding:Bindings)
        {
            FOGItemInstanceRecord Item;
            bool FoundItem=false,Available=false;
            if (Binding.WearerEntityId!=SourceId ||
                !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,OutError) ||
                !Store.TryReadItemInstance(Binding.ItemId,FoundItem,Item,OutError)) return false;
            if (!FoundItem || (Item.OwnerEntityId!=SourceId && Item.OwnerEntityId!=Source.OwningRulerId))
            { OutError=TEXT("Convergence cannot record foreign or missing equipped source stock."); return false; }
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,WorldTick,Available,OutError)) return false;
            if (!Available)
            { OutError=TEXT("Convergence cannot record equipped source provenance from after its action."); return false; }
            const auto Evidence=MakeShared<FJsonObject>();
            Evidence->SetStringField(TEXT("source_manifestation_id"),SourceId.ToString());
            Evidence->SetStringField(TEXT("source_version_id"),Source.ActiveVersionId.ToString());
            Evidence->SetStringField(TEXT("slot_id"),Binding.SlotId.ToString());
            Evidence->SetStringField(TEXT("slot_state_json"),Binding.StateJson);
            Evidence->SetStringField(TEXT("item_id"),Item.ItemId.ToString());
            Evidence->SetStringField(TEXT("definition_id"),Item.DefinitionId.ToString());
            Evidence->SetStringField(TEXT("owner_entity_id"),Item.OwnerEntityId.ToString());
            Evidence->SetStringField(TEXT("created_world_tick_exact"),LexToString(Item.CreatedWorldTick));
            Evidence->SetStringField(TEXT("item_history_json"),Item.HistoryStateJson);
            SourceEquipmentEvidence.Add(MakeShared<FJsonValueObject>(Evidence));
        }
        SourceSkills.Append(Skills); SourceForms.Append(Forms); SourceNodes.Append(Nodes);
        Sources.Add(MoveTemp(Source));
    }

    bool bResultFound = false;
    FOGCharacterManifestationRecord ExistingResult;
    if (!Store.TryReadCharacterManifestation(
            ResultManifestation.ManifestationId,
            bResultFound,
            ExistingResult,
            OutError))
    {
        return false;
    }

    if (bResultFound)
    {
        if (ExistingResult.OwningRulerId!=ResultManifestation.OwningRulerId ||
            ExistingResult.IdentityId!=Rule.IdentityId || ExistingResult.LifecycleState!=TEXT("grand") ||
            !Rule.RequiredGrandVersionId.IsValid() || ExistingResult.ActiveVersionId!=Rule.RequiredGrandVersionId)
        { OutError=TEXT("Existing Grand does not meet the authored extension prerequisite."); return false; }
        if (ExistingResult.AcquisitionWorldTick>WorldTick)
        { OutError=TEXT("Grand extension cannot precede the original Grand acquisition."); return false; }
        TArray<FOGWorldEvent> LatestGrandVersion;
        if (!Store.ListWorldEvents(ExistingResult.ManifestationId,TEXT("character.version_transition"),false,1,LatestGrandVersion,OutError))
            return false;
        if (!LatestGrandVersion.IsEmpty() && LatestGrandVersion[0].WorldTick>WorldTick)
        { OutError=TEXT("Grand extension cannot precede its committed Version transition."); return false; }
        ResultManifestation=ExistingResult;
    }
    else
    {
        if (Rule.RequiredGrandVersionId.IsValid())
        { OutError=TEXT("An extension requires the existing Grand."); return false; }
        bool bEntityFound=false; FName Kind; FString State; int64 Revision=0;
        if (!Store.TryReadEntity(ResultManifestation.ManifestationId,bEntityFound,Kind,State,Revision,OutError)) return false;
        if (bEntityFound) { OutError=TEXT("Convergence cannot overwrite a canonical entity."); return false; }
        int64 Last=-1;
        for (const auto& Copy:Copies) Last=FMath::Max(Last,Copy.AcquisitionOrdinal);
        if (Last==MAX_int64) { OutError=TEXT("Manifestation acquisition ordinal is exhausted."); return false; }
        FOGCharacterManifestationRecord NewCopy;
        NewCopy.ManifestationId=ResultManifestation.ManifestationId; NewCopy.OwningRulerId=ResultManifestation.OwningRulerId;
        NewCopy.IdentityId=Rule.IdentityId; NewCopy.AcquisitionWorldTick=WorldTick; NewCopy.AcquisitionOrdinal=Last+1;
        NewCopy.BuildLabel=ResultManifestation.BuildLabel; ResultManifestation=MoveTemp(NewCopy);
    }
    ResultManifestation.ActiveVersionId=Rule.ResultVersionId;
    // The existing Grand is not replaced by a fresh copy. Do not silently
    // regress its already attained rarity or its independent Rank level.
    const TArray<FName> Rarities={TEXT("R"),TEXT("SR"),TEXT("SSR"),TEXT("UR"),TEXT("LR"),TEXT("MR")};
    if (bResultFound && !Rule.ResultRarity.IsNone())
    {
        const int32 From=Rarities.IndexOfByKey(ExistingResult.CurrentRarity);
        const int32 To=Rarities.IndexOfByKey(Rule.ResultRarity);
        if (From==INDEX_NONE || To<From)
        { OutError=TEXT("Grand extension cannot implicitly regress Current Rarity."); return false; }
    }
    bool HasRank=false; FOGEntityRankStateRecord Rank;
    if (bResultFound && !Store.TryReadEntityRankState(ResultManifestation.ManifestationId,HasRank,Rank,OutError)) return false;
    if (HasRank && Rule.ResultLevel>0 && Rule.ResultLevel!=ExistingResult.Level)
    { OutError=TEXT("Grand extension cannot replace the independent attained Rank level."); return false; }
    if (Rule.ResultLevel>0) ResultManifestation.Level=Rule.ResultLevel;
    if (!Rule.ResultRarity.IsNone()) ResultManifestation.CurrentRarity=Rule.ResultRarity;
    TArray<FOGCharacterConvergenceRecord> History;
    if (!Store.ListCharacterConvergencesByIdentity(Rule.IdentityId,History,OutError)) return false;
    if (History.ContainsByPredicate([&](const auto& R){return R.ResultManifestationId==ResultManifestation.ManifestationId && R.WorldTick>WorldTick;}))
    { OutError=TEXT("Grand extension cannot precede its prior Convergence history."); return false; }
    if (History.ContainsByPredicate([&](const auto& R){return R.ResultManifestationId==ResultManifestation.ManifestationId && R.RuleId==RuleId;}))
    { OutError=TEXT("This authored synthesis was already integrated into the Grand."); return false; }
    TArray<FOGEntitySkillRecord> ExistingSkills;
    TArray<FOGManifestationFormRecord> ExistingForms;
    TArray<FOGManifestationRouteNodeRecord> ExistingNodes;
    if (bResultFound && (!Store.ListEntitySkills(ResultManifestation.ManifestationId,ExistingSkills,OutError) ||
        !Store.ListManifestationForms(ResultManifestation.ManifestationId,ExistingForms,OutError) ||
        !Store.ListManifestationRouteNodes(ResultManifestation.ManifestationId,ExistingNodes,OutError) ||
        !CheckSkillSnapshot(ExistingSkills))) return false;
    if (ExistingNodes.ContainsByPredicate([&](const auto& N){return (N.bHasEnteredWorldTick && N.EnteredWorldTick>WorldTick) || (N.bHasCompletedWorldTick && N.CompletedWorldTick>WorldTick);}) ||
        ExistingForms.ContainsByPredicate([&](const auto& F){return F.UnlockedWorldTick>WorldTick;}))
    { OutError=TEXT("Grand extension cannot precede existing progression."); return false; }
    for (const auto& Form:ExistingForms)
        if (!FOGCharacterProgressionService::ValidateCurrentFormAt(Form,WorldTick,OutError)) return false;
    for (const auto& Node:ExistingNodes)
        if (!FOGCharacterProgressionService::ValidateCurrentRouteAt(Node,WorldTick,OutError)) return false;
    const auto HasSkill=[&](const FOGContentId& Id)
    {
        const auto Known=[&](const auto& S){return S.SkillId==Id && S.CurrentState==TEXT("learned") && S.LearnedWorldTick<=WorldTick;};
        return SourceSkills.ContainsByPredicate(Known) || ExistingSkills.ContainsByPredicate([&](const auto& S){
            return S.SkillId==Id && (S.CurrentState==TEXT("learned") || S.CurrentState==TEXT("inherited")) &&
                S.LearnedWorldTick<=WorldTick;});
    };
    const auto HasForm=[&](const FOGContentId& Id)
    {
        const auto Known=[&](const auto& F){return F.FormId==Id && F.State==TEXT("unlocked") && F.UnlockedWorldTick<=WorldTick;};
        return SourceForms.ContainsByPredicate(Known) || ExistingForms.ContainsByPredicate(Known);
    };
    for (const auto& R:Rule.SkillSynthesis)
        for (const auto& I:R.Inputs)
            if (!HasSkill(I)) { OutError=TEXT("Skill synthesis input was not actually learned."); return false; }
    for (const auto& R:Rule.FormSynthesis)
        for (const auto& I:R.Inputs)
            if (!HasForm(I)) { OutError=TEXT("Form synthesis input was not actually unlocked."); return false; }
    for (const auto& R:Rule.ExpressedNodes)
        if (!SourceNodes.ContainsByPredicate([&](const auto& N){return N.RouteId==R.RouteId &&
            N.NodeId==R.NodeId && N.State==TEXT("completed") && N.bHasCompletedWorldTick && N.CompletedWorldTick<=WorldTick;}))
        { OutError=TEXT("Authored expression requires a completed source route node."); return false; }

    // An existing Grand may already own durable combat vitality. Resolve its
    // old and synthesized capacities in this exact transaction, without
    // manufacturing a new life or automatically restoring wounds.
    FOGEquipmentCatalog EquipmentCatalog;
    bool HasManagedEquipment=false;
    // A continuing Grand may change Version without an existing vitality
    // row. The next body still has to be able to retain its current kit.
    if (bResultFound && ExistingResult.ActiveVersionId!=ResultManifestation.ActiveVersionId &&
        !FOGCharacterProgressionService::ValidateRetainedVersionEquipment(
            Store,ResultManifestation,WorldTick,EquipmentCatalog,HasManagedEquipment,OutError)) return false;
    const auto* MechanicalCatalog=HasManagedEquipment?&EquipmentCatalog:nullptr;
    FOGOwnedVitalityTransition Vitality;
    if (bResultFound && !FOGCombatVitalityService(Store).CaptureOwnedStatTransition(
            ResultManifestation.ManifestationId,MechanicalCatalog,Vitality,OutError,WorldTick)) return false;
    ResultManifestation.LifecycleState=FName(TEXT("grand"));

    if (!Store.UpsertManifestationWithVersionEvidence(
            ResultManifestation,
            WorldTick,
            OutError))
    {
        return false;
    }

    if (!bResultFound)
    {
        FOGManifestationReinforcementRecord ResultReinforcement;
        ResultReinforcement.ManifestationId =
            ResultManifestation.ManifestationId;
        ResultReinforcement.ReinforcementState =
            FName(TEXT("grand_result_unassessed"));
        ResultReinforcement.bMaxReinforced =
            false;
        ResultReinforcement.UpdatedWorldTick =
            WorldTick;
        ResultReinforcement.StateJson =
            TEXT("{\"source\":\"grand_convergence\"}");

        if (!Store.UpsertManifestationReinforcement(
                ResultReinforcement,
                OutError))
        {
            return false;
        }
    }

    FOGCharacterConvergenceRecord Convergence;
    Convergence.ConvergenceId =
        FOGEntityId::NewId();
    Convergence.IdentityId =
        ResultManifestation.IdentityId;
    Convergence.ResultManifestationId =
        ResultManifestation.ManifestationId;
    Convergence.RuleId =
        RuleId;
    Convergence.WorldTick =
        WorldTick;
    TSharedPtr<FJsonObject> GrandHistory;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(
            StateJson.IsEmpty()?TEXT("{}"):StateJson),GrandHistory) || !GrandHistory)
    { OutError=TEXT("Convergence history requires a canonical JSON object."); return false; }
    GrandHistory->SetArrayField(TEXT("source_equipment_evidence"),SourceEquipmentEvidence);
    GrandHistory->SetArrayField(TEXT("source_reinforcement_evidence"),SourceReinforcementEvidence);
    if (!FJsonSerializer::Serialize(GrandHistory,TJsonWriterFactory<>::Create(&Convergence.StateJson)))
    { OutError=TEXT("Cannot serialize retained source equipment provenance."); return false; }

    if (!Store.UpsertCharacterConvergence(
            Convergence,
            WorldTick,
            OutError))
    {
        return false;
    }

    // Materialize the compatible expression, preserve other skills as learned
    // knowledge (not another active kit), and keep independent form unlocks.
    auto WriteSkill=[&](const FOGContentId& Id,FName State)->bool
    {
        const auto* Previous=ExistingSkills.FindByPredicate([&](const auto& S){return S.SkillId==Id;});
        if (Previous && Previous->CurrentState!=State)
        {
            if (State==TEXT("inherited")) return true;
            if (Previous->CurrentState!=TEXT("inherited"))
            { OutError=TEXT("Synthesis cannot silently overwrite an existing skill state."); return false; }
        }
        FOGEntitySkillRecord Skill=Previous?*Previous:FOGEntitySkillRecord();
        Skill.OwnerEntityId=ResultManifestation.ManifestationId; Skill.SkillId=Id; Skill.CurrentState=State;
        if (!Previous) Skill.LearnedWorldTick=WorldTick;
        FOGSkillProvenanceRecord Proof; Proof.OwnerEntityId=Skill.OwnerEntityId; Proof.SkillId=Id;
        Proof.SourceKind=TEXT("grand_convergence"); Proof.SourceContentOrEntityId=Convergence.ConvergenceId.ToString();
        Proof.SourceWorldTick=WorldTick;
        return FOGCharacterProgressionService(Store).LearnSkill(Skill, {Proof}, OutError);
    };
    TSet<FOGContentId> WrittenSkills;
    for (const auto& R:Rule.SkillSynthesis)
    {
        if (!WriteSkill(R.Output,TEXT("learned"))) return false;
        WrittenSkills.Add(R.Output);
    }
    for (const auto& Skill:SourceSkills)
        if (Skill.CurrentState==TEXT("learned") && Skill.LearnedWorldTick<=WorldTick && !WrittenSkills.Contains(Skill.SkillId))
        {
            if (!WriteSkill(Skill.SkillId,TEXT("inherited"))) return false;
            WrittenSkills.Add(Skill.SkillId);
        }
    // Each inherited form retains its original state and acquired Version
    // association. A shared ID with conflicting associations is ambiguous,
    // not permission to express either Version. Source records remain intact.
    auto ReadFormState=[&](const FString& Json,TSharedPtr<FJsonObject>& Object,FOGContentId& Version)->bool
    {
        Version=FOGContentId();
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json.IsEmpty()?TEXT("{}"):Json),Object) || !Object)
        { OutError=TEXT("Convergence form history contains invalid state."); return false; }
        if (Object->HasField(TEXT("version_id")))
        {
            FString Id;
            if (!Object->TryGetStringField(TEXT("version_id"),Id) || !FOGContentId(Id).IsValid())
            { OutError=TEXT("Convergence form history contains an invalid Version association."); return false; }
            Version=FOGContentId(Id);
        }
        return true;
    };
    auto WriteForm=[&](const FOGContentId& Id,const FOGContentId& Version,const FOGManifestationFormRecord* Inherited)->bool
    {
        TSharedPtr<FJsonObject> Proof;
        FOGContentId Associated=Version;
        if (Inherited)
        {
            if (!ReadFormState(Inherited->StateJson,Proof,Associated)) return false;
            if (Associated.IsValid())
            {
                FOGResolvedSkillSet Kit;
                if (!UOGCharacterGameplayDefinition::ResolveInstalledKit(Rule.IdentityId,Associated,Kit,OutError) ||
                    Kit.CurrentForm!=Associated)
                { if (OutError.IsEmpty()) OutError=TEXT("Inherited form has no exact installed Identity Version."); return false; }
            }
        }
        else Proof=MakeShared<FJsonObject>();
        if (const auto* Previous=ExistingForms.FindByPredicate([&](const auto& F){return F.FormId==Id;}))
        {
            if (!Inherited)
            { OutError=TEXT("An authored synthesis cannot silently overwrite an existing form."); return false; }
            TSharedPtr<FJsonObject> Old; FOGContentId OldVersion;
            if (!ReadFormState(Previous->StateJson,Old,OldVersion)) return false;
            if (OldVersion!=Associated)
            { OutError=TEXT("Inherited form ID has conflicting Version associations."); return false; }
            return true;
        }
        FOGManifestationFormRecord Form; Form.ManifestationId=ResultManifestation.ManifestationId;
        Form.FormId=Id; Form.State=TEXT("unlocked"); Form.UnlockedWorldTick=WorldTick;
        // The source's complete record is retained separately; do not strip
        // mechanical state when copying the available expression to the Grand.
        if (Inherited) Proof->SetStringField(TEXT("inherited_from_manifestation"),Inherited->ManifestationId.ToString());
        Proof->SetStringField(TEXT("convergence_id"),Convergence.ConvergenceId.ToString());
        if (Associated.IsValid()) Proof->SetStringField(TEXT("version_id"),Associated.ToString());
        if (!FJsonSerializer::Serialize(Proof,TJsonWriterFactory<>::Create(&Form.StateJson)) ||
            !Store.UpsertManifestationForm(Form,OutError,WorldTick)) return false;
        ExistingForms.Add(Form); return true;
    };
    for (const auto& R:Rule.FormSynthesis)
        if (!WriteForm(R.Output,R.VersionId,nullptr)) return false;
    for (const auto& Form:SourceForms)
        if (Form.State==TEXT("unlocked") && Form.UnlockedWorldTick<=WorldTick &&
            !WriteForm(Form.FormId,FOGContentId(),&Form)) return false;
    for (const auto& R:Rule.ExpressedNodes)
    {
        const auto* Previous=ExistingNodes.FindByPredicate([&](const auto& N){return N.RouteId==R.RouteId && N.NodeId==R.NodeId;});
        if (Previous && Previous->State==TEXT("completed")) continue;
        if (Previous) { OutError=TEXT("Convergence cannot silently overwrite an existing route state."); return false; }
        FOGManifestationRouteNodeRecord Node; Node.ManifestationId=ResultManifestation.ManifestationId;
        Node.RouteId=R.RouteId; Node.NodeId=R.NodeId; Node.State=TEXT("completed");
        Node.bHasEnteredWorldTick=Node.bHasCompletedWorldTick=true; Node.EnteredWorldTick=Node.CompletedWorldTick=WorldTick;
        if (!Store.UpsertManifestationRouteNode(Node,OutError,WorldTick)) return false;
    }

    for (int32 Index = 0;
         Index < Sources.Num();
         ++Index)
    {
        const FOGCharacterManifestationRecord& Source =
            Sources[Index];

        FOGCharacterConvergenceSourceRecord SourceRecord;
        SourceRecord.ConvergenceId =
            Convergence.ConvergenceId;
        SourceRecord.SourceManifestationId =
            Source.ManifestationId;
        SourceRecord.Ordinal =
            Index;

        if (SourceLineageIds.IsValidIndex(Index))
        {
            SourceRecord.LineageId =
                SourceLineageIds[Index];
        }

        if (!Store.UpsertCharacterConvergenceSource(
                SourceRecord,
                OutError) ||
            !Store.SetManifestationLifecycle(
                Source.ManifestationId,
                FName(TEXT("converged")),
                OutError))
        {
            return false;
        }
    }

    FOGWorldEvent Event;
    Event.EventId =
        FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("character.grand_convergence"));
    Event.WorldTick =
        WorldTick;
    Event.PrimaryEntity =
        ResultManifestation.ManifestationId;
    for (const FOGEntityId& SourceId :
         SourceManifestationIds)
    {
        Event.RelatedEntities.Add(
            SourceId);
    }
    Event.bChronicleEligible=true;
    Event.RelatedEntities.AddUnique(ResultManifestation.OwningRulerId);
    Event.RelatedEntities.AddUnique(Convergence.ConvergenceId);
    const auto EventState=MakeShared<FJsonObject>();
    EventState->SetStringField(TEXT("identity"),ResultManifestation.IdentityId.ToString());
    EventState->SetStringField(TEXT("rule"),RuleId.ToString());
    EventState->SetNumberField(TEXT("source_count"),SourceManifestationIds.Num());
    EventState->SetStringField(TEXT("ruler_id"),ResultManifestation.OwningRulerId.ToString());
    EventState->SetStringField(TEXT("convergence_id"),Convergence.ConvergenceId.ToString());
    EventState->SetStringField(TEXT("previous_rarity"),bResultFound?ExistingResult.CurrentRarity.ToString():FString());
    EventState->SetStringField(TEXT("result_rarity"),ResultManifestation.CurrentRarity.ToString());
    if (!FJsonSerializer::Serialize(EventState,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { OutError=TEXT("Cannot serialize exact Grand progression provenance."); return false; }

    if (bResultFound
        ? !FOGCombatVitalityService(Store).AppendOwnedStatTransitionReceipt(Vitality,MechanicalCatalog,Event,OutError)
        : !Store.AppendWorldEvent(Event,OutError))
    {
        return false;
    }

    if (ResultManifestation.CurrentRarity==TEXT("MR") && (!bResultFound || ExistingResult.CurrentRarity!=TEXT("MR")) &&
        !FOGHigherOrderProgressionService(Store,PackageHost).AcquireWorldFantasmFromConvergence(
            ResultManifestation.ManifestationId,Convergence.ConvergenceId,Event.EventId,WorldTick,OutError)) return false;

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }

    bCommitted=true;
    OutConvergenceId =
        Convergence.ConvergenceId;
    return true;
}
