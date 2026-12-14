#include "Runtime/OGGameCoreSubsystem.h"
#include "Content/OGDefinitionLibrary.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Characters/OGCharacterConstitution.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Combat/OGNativeCombatField.h"
#include "Effects/OGNativeCombatEffect.h"
#include "World/OGDomainPowerExecution.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGEquipmentGameplayService.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

FOGCombatCanonicalConditionResolver UOGGameCoreSubsystem::MakeCanonicalCombatConditionResolver()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this); const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
        EOGNativeConditionSubject Subject,const FString& Predicate,bool& Allowed,FString& Error)
    {
        Allowed=false; auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected || !Store->IsOpen() ||
            (Store->IsWriteTransactionActive() && (!Core->bSubmittingNativeAction || !Core->bEvaluatingCanonicalCombatTransaction)))
        { Error=TEXT("Mechanical context must be read from its owning canonical World or action transaction."); return false; }
        FOGStrategicRuleContext Context; Context.ActorId=Source.UnitEntityId; Context.TargetId=Target.UnitEntityId;
        Context.SubjectId=Subject==EOGNativeConditionSubject::Source?Source.UnitEntityId:Target.UnitEntityId;
        Context.WorldTick=Core->GetCanonicalWorldTick(); Context.PackageHost=Core->GetOptionalPackageHost();
        Context.Bindings.Add(TEXT("source"),Source.UnitEntityId); Context.Bindings.Add(TEXT("recipient"),Target.UnitEntityId);
        Context.Facts=MakeShared<FJsonObject>();
        Context.Facts->SetStringField(TEXT("source_hp_exact"),Source.CurrentHp.ToExactString());
        Context.Facts->SetStringField(TEXT("target_hp_exact"),Target.CurrentHp.ToExactString());
        Context.Facts->SetBoolField(TEXT("same_team"),Source.TeamIndex==Target.TeamIndex);
        bool Found=false; FOGWorldPresenceRecord Presence;
        if (!Store->TryReadWorldPresence(Context.SubjectId,Found,Presence,Error)) return false;
        if (Found && Presence.UpdatedWorldTick<=Context.WorldTick)
        {
            Context.LocationId=Presence.LocationId; FOGLocationRecord Location;
            if (!Store->TryReadLocation(Presence.LocationId,Found,Location,Error)) return false;
            if (Found && Location.CreatedWorldTick<=Context.WorldTick) Context.TerritoryId=Location.TerritoryId;
        }
        return FOGStrategicRuleExecution::Evaluate(*Store,Predicate,Context,Allowed,Error);
    };
}

FOGCombatSkillAuthorityResolver UOGGameCoreSubsystem::MakeCanonicalCombatSkillResolver()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this); const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGCombatUnitState& Unit,const FOGContentId& Skill,bool& Allowed,FString& Error)
    {
        Allowed=false; auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected || !Store->IsOpen() ||
            (Store->IsWriteTransactionActive() && !Core->bSubmittingNativeAction))
        { Error=TEXT("Native skill authority requires the current canonical World or its owned combat transaction."); return false; }
        return FOGCharacterEffectiveKit::CanExecute(*Store,Unit,Skill,Core->GetCanonicalWorldTick(),Core->GetOptionalPackageHost(),Allowed,Error);
    };
}

FOGCombatSourceCapabilityResolver UOGGameCoreSubsystem::MakeCanonicalCombatCapabilityResolver()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this);
    const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGCombatUnitState& Unit,const TArray<FName>& Requirements,bool& Allowed,FString& Error)
    {
        Allowed=false; Error.Reset();
        auto* Core=Owner.Get();
        auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected ||
            !Store->IsOpen() || (Store->IsWriteTransactionActive() &&
                (!Core->bSubmittingNativeAction || !Core->bEvaluatingCanonicalCombatTransaction)))
        { Error=TEXT("Combat constitution requires the current canonical World or its owned action transaction."); return false; }
        bool HasCopy=false; FOGCharacterManifestationRecord Copy;
        if (!Store->TryReadCharacterManifestation(Unit.UnitEntityId,HasCopy,Copy,Error)) return false;
        const int64 WorldTick = Core->GetCanonicalWorldTick();
        if (HasCopy && (Copy.ManifestationId != Unit.UnitEntityId || Copy.IdentityId!=Unit.IdentityId ||
            Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm || !Copy.IsLiveLifecycle() ||
            Copy.AcquisitionWorldTick < 0 || Copy.AcquisitionWorldTick > WorldTick))
        { Error=TEXT("Combat source no longer matches its canonical Manifestation identity/version."); return false; }
        FOGFoundationCharacterContext Context; Context.EntityId=Unit.UnitEntityId;
        FOGCommittedCharacterConstitution Resolved;
        const bool bRead=Store->IsWriteTransactionActive()
            ? FOGCharacterConstitutionQuery::ResolveInActionTransaction(*Store,Context,Core->GetOptionalPackageHost(),Resolved,Error,WorldTick)
            : FOGCharacterConstitutionQuery::ResolveCommitted(*Store,Context,Core->GetOptionalPackageHost(),Resolved,Error,WorldTick);
        if (!bRead) return false;
        FOGDomainCombatProjection Domain;
        if (!FOGDomainPowerExecution::ReadForEntity(*Store,Unit.UnitEntityId,WorldTick,
            Domain,Error,Core->GetOptionalPackageHost())) return false;
        for (FName Capability:Requirements)
            if ((!Resolved.bHasConstitution || !Resolved.Projection.Capabilities.Contains(Capability)) &&
                !Domain.Capabilities.Contains(Capability)) return true;
        Allowed=true; return true;
    };
}

bool UOGGameCoreSubsystem::ValidateCanonicalEncounterParticipants(const FOGTurnBattleState& State,
    const FOGEntityId& Ruler,int64 WorldTick,FString& Error) const
{
    if (!IsInGameThread() || !WorldStore || !WorldStore->IsOpen() || !Ruler.IsValid() || WorldTick < 0)
    { Error=TEXT("Canonical encounter participant authority is unavailable."); return false; }
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!WorldStore->TryReadEntity(Ruler,Found,Kind,Json,Revision,Error)) return false;
    if (!Found || Kind!=TEXT("ruler"))
    { Error=TEXT("Encounter owner must be an existing Ruler."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Plan=State.EncounterDefinitionId.IsValid() && Library?
        Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
    if (!State.EncounterDefinitionId.IsEmpty() && !Plan)
    { Error=TEXT("The exact authored encounter plan is unavailable."); return false; }
    for (const auto& Unit:State.Units)
    {
        if (!Unit.UnitEntityId.IsValid() || !Unit.IdentityId.IsValid() || !Unit.SkillSet.CurrentForm.IsValid() ||
            !WorldStore->TryReadEntity(Unit.UnitEntityId,Found,Kind,Json,Revision,Error)) return false;
        TSharedPtr<FJsonObject> Entity;
        if (!Found || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Entity) ||
            !Entity || Entity->HasField(TEXT("diagnosticFixture")))
        { Error=TEXT("The admitted participant no longer has its actual canonical entity."); return false; }
        bool HasCopy=false; FOGCharacterManifestationRecord Copy;
        if (!WorldStore->TryReadCharacterManifestation(Unit.UnitEntityId,HasCopy,Copy,Error)) return false;
        if (HasCopy != (Kind == TEXT("character_manifestation")))
        { Error=TEXT("An encounter participant cannot bypass its declared Manifestation type."); return false; }
        if (HasCopy)
        {
            if (Copy.ManifestationId != Unit.UnitEntityId || Copy.IdentityId!=Unit.IdentityId ||
                Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm || !Copy.IsLiveLifecycle() ||
                Copy.AcquisitionWorldTick < 0 || Copy.AcquisitionWorldTick > WorldTick)
            { Error=TEXT("The encounter participant no longer matches a live canonical Manifestation acquired at its authority tick."); return false; }
            if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(*WorldStore,Copy,WorldTick,Error)) return false;
            continue;
        }
        if (Unit.UnitEntityId==Ruler)
        {
            if (Kind!=TEXT("ruler")) { Error=TEXT("Canonical Ruler kind changed."); return false; }
            continue;
        }
        // Historical trusted native encounters may predate an authored shared
        // plan. Do not invent identity fields for these retained records.
        if (!Plan) continue;
        FName IdentityField=Plan->CanonicalIdentityField,VersionField=Plan->CanonicalVersionField;
        if (auto* Kit=Cast<UOGCharacterGameplayDefinition>(Library->Resolve(TEXT("character"),Unit.SkillSet.CurrentForm)))
        {
            if (Kit->IdentityId!=Unit.IdentityId || Kit->DefinitionId!=Unit.SkillSet.CurrentForm)
            { Error=TEXT("Published NPC character source changed."); return false; }
            if (Kit->TurnPolicy.Id.IsValid())
            {
                const auto* Policy=Cast<UOGNativeTurnPolicy>(Library->Resolve(Kit->TurnPolicy.System,Kit->TurnPolicy.Id));
                if (!Policy || !Policy->Validate(Error)) return false;
                IdentityField=Policy->CanonicalIdentityField; VersionField=Policy->CanonicalVersionField;
            }
        }
        FString Identity,Version;
        if (!Entity->TryGetStringField(IdentityField.ToString(),Identity) || Identity!=Unit.IdentityId.ToString() ||
            !Entity->TryGetStringField(VersionField.ToString(),Version) || Version!=Unit.SkillSet.CurrentForm.ToString())
        { Error=TEXT("The NPC no longer matches its exact authored canonical identity/Version."); return false; }
    }
    return true;
}

bool UOGGameCoreSubsystem::ReconcileOwnedActionBaseline(FOGTurnBattle& Candidate,FString& Error) const
{
    // At transaction entry the only visible changes are previously committed
    // canonical facts. Do not depend on the asynchronous presentation feed.
    if (!WorldStore || !WorldStore->IsWriteTransactionActive() || !LastNativeBattleReceipt.IsValid() ||
        !ValidateCanonicalEncounterParticipants(Candidate.GetState(),ActiveCombatRulerId,GetCanonicalWorldTick(),Error))
    { if (Error.IsEmpty()) Error=TEXT("Encounter action has no canonical baseline."); return false; }
    bool Found=false; FOGWorldEvent Previous;
    if (!WorldStore->TryReadWorldEvent(LastNativeBattleReceipt,Found,Previous,Error)) return false;
    TSharedPtr<FJsonObject> Payload; FString Battle;
    const bool Accepted=Previous.EventType==TEXT("combat.encounter_started") ||
        Previous.EventType==TEXT("combat.native_fields_observed") || Previous.EventType==TEXT("combat.earned_kits_admitted") ||
        Previous.EventType==TEXT("combat.world_projectile_launched") || Previous.EventType==TEXT("combat.world_projectile_contact") ||
        Previous.EventType==TEXT("combat.world_projectile_retired") ||
        Previous.EventType==TEXT("combat.turn_action_resolved") || Previous.EventType==TEXT("combat.ruler_command") ||
        Previous.EventType==TEXT("combat.world_mode_changed") || Previous.EventType==TEXT("combat.world_cast_started") ||
        Previous.EventType==TEXT("combat.world_impact_resolved") || Previous.EventType==TEXT("combat.world_cast_cancelled") ||
        (Previous.EventType==TEXT("combat.world_clock_advanced") || Previous.EventType==TEXT("combat.world_party_configured") || Previous.EventType==TEXT("combat.world_party_switched") || Previous.EventType==TEXT("combat.world_withdrawal_changed"));
    if (!Found || !Accepted || Previous.PrimaryEntity!=ActiveCombatRulerId ||
        Previous.WorldTick<0 || Previous.WorldTick>GetCanonicalWorldTick() ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Previous.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("battle_id"),Battle) || Battle!=Candidate.GetState().BattleId.ToString())
    { Error=TEXT("The action baseline has lost its exact previous committed encounter receipt."); return false; }
    bool HealthChanged=false;
    return Candidate.ReconcileCommittedHealth(*WorldStore,ActiveCombatRulerId,Previous.WorldTick,
        GetCanonicalWorldTick(),HealthChanged,Error) &&
        Candidate.ReconcileCommittedRank(*WorldStore,GetCanonicalWorldTick(),Error) &&
        FOGDomainPowerExecution::ApplyCombatProjection(*WorldStore,Candidate,GetCanonicalWorldTick(),
            GetOptionalPackageHost(),Error,ActiveCombatRulerId);
}

bool UOGGameCoreSubsystem::PinEncounterDefinitions(const FOGTurnBattle& Battle,
    TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Candidate;
    TSet<FString> Seen;
    auto Resolve=[&](FName System,const FOGContentId& Id)->UDataAsset*
    { return Library?Library->Resolve(System,Id):nullptr; };
    auto PinAsset=[&](FName System,const FOGContentId& Id,UDataAsset* Asset,bool bDirect=false)
    {
        if (!Id.IsValid() || !Asset)
        { Error=TEXT("Missing accepted encounter definition: ")+System.ToString()+TEXT("/")+Id.ToString(); return false; }
        const FString Key=System.ToString()+TEXT("|")+Id.ToString()+TEXT("|")+FSoftObjectPath(Asset).ToString();
        if (Seen.Contains(Key)) return true;
        auto Lease=Library?Library->AcquireConsumer(System,Id,Asset,OptionalPackageHost.Get(),Error,bDirect):
            (bDirect?FOGDefinitionConsumerLease::ForBase(OptionalPackageHost.Get(),FSoftObjectPath(Asset),Error):nullptr);
        if (!Lease)
        { if (Error.IsEmpty()) Error=TEXT("No definition ownership authority for: ")+Key; return false; }
        Seen.Add(Key); Candidate.Add(MoveTemp(Lease)); return true;
    };
    auto PinDeclared=[&](FName System,const FOGContentId& Id)
    {
        return Id.IsEmpty() || PinAsset(System,Id,Resolve(System,Id));
    };
    const FOGDefinitionResolver ResolveDefinition=Resolve;
    auto PinMechanicalClosure=[&](const UOGReusableDefinition& Source)
    {
        TArray<FOGDefinitionReference> Dependencies; Source.CollectRequiredDefinitions(Dependencies);
        for (const auto& Ref:Dependencies)
        {
            if (Ref.System==TEXT("effect"))
            {
                const auto* Accepted=Battle.NativeEffectDefinitions.Find(Ref.Id);
                const auto* Installed=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
                if (!Accepted || !Installed || !(Installed->Specification==*Accepted))
                { Error=TEXT("An accepted mechanical source is missing its exact transitive effect: ")+Ref.Id.ToString(); return false; }
            }
            else if (Ref.System==UOGNativeCombatFieldDefinition::SystemId())
            {
                const auto* Accepted=Battle.FindNativeFieldDefinition(Ref.Id);
                const auto* Installed=Cast<UOGNativeCombatFieldDefinition>(Resolve(Ref.System,Ref.Id));
                if (!Accepted || !Installed || !(Installed->Specification==*Accepted))
                { Error=TEXT("An accepted mechanical condition is missing its exact transitive field: ")+Ref.Id.ToString(); return false; }
            }
            if (!PinDeclared(Ref.System,Ref.Id)) return false;
        }
        return true;
    };
    const auto& State=Battle.GetState();
    TMap<FOGContentId,FOGSynthesizedSkillProjection> Synthesized;
    TMap<FOGContentId,FOGEntityId> SynthesisOwners;
    TMap<FOGContentId,FOGNativeAbilityDefinition> SynthesizedAbilities;
    TMap<FOGContentId,FOGEntityId> DerivedAbilityOwners;
    TSet<FOGContentId> AdmittedSynthesizedPassives;
    if (!PinDeclared(TEXT("encounter"),State.EncounterDefinitionId)) return false;
    const auto* Plan=State.EncounterDefinitionId.IsValid()?
        Cast<UOGNativeEncounterDefinition>(Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
    for (const auto& Id:State.RulerCommandSlots)
    {
        // The opening writer permits only this plan's authored commands.
        // Match that authority even in a World phase where the slots are dormant.
        if (State.EncounterDefinitionId.IsValid() && !Id.IsEmpty() &&
            (!Plan || !Plan->RulerCommands.ContainsByPredicate([&](const auto& Ref){return Ref.Id==Id;})))
        { Error=TEXT("Encounter command slots differ from the original encounter plan."); return false; }
        if (!PinDeclared(UOGRulerTurnCommand::SystemId(),Id)) return false;
        if (Id.IsEmpty()) continue;
        const auto* Command=Cast<UOGRulerTurnCommand>(Resolve(UOGRulerTurnCommand::SystemId(),Id));
        if (!Command || !Command->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("An accepted command has no installed native definition."); return false; }
        TArray<FOGDefinitionReference> Effects;
        Command->CollectRecipientStackEffects(Effects);
        for (const auto& Ref:Effects)
            if (!Battle.NativeEffectDefinitions.Contains(Ref.Id))
            { Error=TEXT("An accepted Ruler Command is missing its exact recipient effect."); return false; }
    }
    for (const auto& Unit:State.Units)
    {
        // Registered character kits must retain their exact dependency closure.
        // Native compiled and procedural resolvers may have no registered kit;
        // those are not silently converted into a fabricated data definition.
        if (auto* Kit=Resolve(TEXT("character"),Unit.SkillSet.CurrentForm))
            if (!PinAsset(TEXT("character"),Unit.SkillSet.CurrentForm,Kit)) return false;
        if (WorldStore)
        {
            const auto PinEarnedKit=[&](const FOGCombatUnitState& Snapshot)
            {
                FOGCharacterEffectiveKitProjection Effective;
                if (!FOGCharacterEffectiveKit::ReadRetained(*WorldStore,Snapshot,GetCanonicalWorldTick(),GetOptionalPackageHost(),Effective,Error)) return false;
                for (const auto& Ref:Effective.Sources) if (!PinDeclared(Ref.System,Ref.Id)) return false;
                for (const auto& Ref:Effective.Resources) if (!PinDeclared(Ref.System,Ref.Id)) return false;
                for (const auto& Derived:Effective.Synthesized)
                {
                    const auto& Skill=Derived.GetSkillId();
                    if (const auto* Existing=Synthesized.Find(Skill))
                    {
                        if (SynthesisOwners.FindRef(Skill)!=Unit.UnitEntityId || Existing->Role!=Derived.Role ||
                            !(Existing->Ability==Derived.Ability) ||
                            !FOGNativePassiveSpecification::StaticStruct()->CompareScriptStruct(&Existing->Passive,&Derived.Passive,0) ||
                            Existing->ReactionAbilities!=Derived.ReactionAbilities || Existing->bHasWorldAbility!=Derived.bHasWorldAbility ||
                            (Derived.bHasWorldAbility && !FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(
                                &Existing->WorldAbility,&Derived.WorldAbility,0)))
                        { Error=TEXT("Retained invented skill identity has conflicting owner or immutable mechanics."); return false; }
                    }
                    else
                    { Synthesized.Add(Skill,Derived); SynthesisOwners.Add(Skill,Unit.UnitEntityId); }
                    if (Derived.IsPassive() && Snapshot.SkillSet.PassiveSkills.Contains(Skill)) AdmittedSynthesizedPassives.Add(Skill);
                    const auto RetainAbility=[&](const FOGNativeAbilityDefinition& Ability)
                    {
                        if (const auto* Previous=SynthesizedAbilities.Find(Ability.SkillId); Previous && !(*Previous==Ability))
                        { Error=TEXT("Retained inventions disagree about one exact reaction executor."); return false; }
                        if (auto* Asset=Cast<UOGNativeCombatAbility>(Resolve(TEXT("ability"),Ability.SkillId)))
                        {
                            if (!Asset->ValidateInstalled(Error) || !(Asset->Definition==Ability))
                            { if (Error.IsEmpty()) Error=TEXT("An invented passive's retained installed reaction changed."); return false; }
                        }
                        else
                        {
                            if (const auto* Owner=DerivedAbilityOwners.Find(Ability.SkillId); Owner && *Owner!=Unit.UnitEntityId)
                            { Error=TEXT("A derived reaction executor cannot borrow another individual's invention proof."); return false; }
                            DerivedAbilityOwners.Add(Ability.SkillId,Unit.UnitEntityId);
                        }
                        SynthesizedAbilities.Add(Ability.SkillId,Ability); return true;
                    };
                    if (!Derived.IsPassive() && !RetainAbility(Derived.Ability)) return false;
                    for (const auto& Reaction:Derived.ReactionAbilities) if (!RetainAbility(Reaction)) return false;
                }
                return true;
            };
            if (!PinEarnedKit(Unit)) return false;
            if (const auto* History=Battle.NativeKitAdmissionHistory.Find(Unit.UnitEntityId))
                for (int32 Index=0;Index<History->Num();++Index)
                {
                    const auto& Admission=(*History)[Index];
                    const auto& Next=History->IsValidIndex(Index+1)?(*History)[Index+1].Skills:Unit.SkillSet;
                    if (Admission.Skills.CurrentForm!=Next.CurrentForm)
                    {
                        auto* Rule=Cast<UOGCharacterVersionTransitionDefinition>(
                            Resolve(TEXT("character_version_transition"),Admission.VersionRuleId));
                        if (!Rule || Rule->IdentityId!=Unit.IdentityId || Rule->FromVersionId!=Admission.Skills.CurrentForm ||
                            Rule->ToVersionId!=Next.CurrentForm || Rule->DefinitionId!=Admission.VersionRuleId ||
                            !Rule->ValidateResolvedReferences(ResolveDefinition,Error) ||
                            !PinAsset(TEXT("character_version_transition"),Admission.VersionRuleId,Rule) ||
                            !PinMechanicalClosure(*Rule))
                        { if (Error.IsEmpty()) Error=TEXT("The retained Version edge lost its original definition or ownership."); return false; }
                    }
                    auto Historical=Unit; Historical.SkillSet=Admission.Skills;
                    Historical.EffectiveKitAuthorityJson=Admission.AuthorityJson;
                    if (!PinEarnedKit(Historical)) return false;
                }
        }
        if (WorldStore)
        {
            bool Found=false; FName Kind; FString Json; int64 Revision=0;
            if (!WorldStore->TryReadEntity(Unit.UnitEntityId,Found,Kind,Json,Revision,Error)) return false;
            if (Found)
            {
                TSharedPtr<FJsonObject> Entity;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Entity) || !Entity)
                { Error=TEXT("Encounter participant definition references are malformed."); return false; }
                auto PinField=[&](const TCHAR* Field,FName System)
                {
                    if (!Entity->HasField(Field)) return true;
                    FString Id;
                    if (!Entity->TryGetStringField(Field,Id))
                    { Error=TEXT("Malformed canonical definition reference: ")+FString(Field); return false; }
                    return PinDeclared(System,FOGContentId(Id));
                };
                if (!PinField(TEXT("system_binding_id"),TEXT("binding")) ||
                    !PinField(TEXT("combat_reward_definition_id"),TEXT("combat_reward"))) return false;
            }
        }
    }
    for (const auto& Pair:Battle.NativePassiveRules)
    {
        const auto& Accepted=Pair.Value;
        auto* Asset=Cast<UOGNativeCombatPassive>(Resolve(TEXT("passive"),Accepted.PassiveSkillId));
        const auto* Derived=Synthesized.Find(Accepted.PassiveSkillId);
        const auto* Specification=Derived && Derived->IsPassive()?&Derived->Passive:Asset?&Asset->Specification:nullptr;
        const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Accepted.OwnerUnitId;});
        if (Derived && (!Derived->IsPassive() || Asset || SynthesisOwners.FindRef(Accepted.PassiveSkillId)!=Accepted.OwnerUnitId))
        { Error=TEXT("An admitted invented passive has conflicting installed or individual ownership authority."); return false; }
        bool ProvenOwner=Specification && Unit && Specification->MatchesSource(*Unit);
        if (!ProvenOwner && Specification && Unit)
            if (const auto* History=Battle.NativeKitAdmissionHistory.Find(Unit->UnitEntityId))
                for (const auto& Admission:*History)
                { auto Historical=*Unit; Historical.SkillSet=Admission.Skills;
                  if (Specification->MatchesSource(Historical)) { ProvenOwner=true; break; } }
        if (!Specification || !Unit || !ProvenOwner ||
            !Specification->Triggers.ContainsByPredicate([&](const auto& Rule)
                { return FOGNativePassiveTrigger::StaticStruct()->CompareScriptStruct(&Rule,&Accepted.Rule,0); }))
        { Error=TEXT("Accepted native passive no longer matches its exact installed or earned rule."); return false; }
        if (Asset && !PinAsset(TEXT("passive"),Accepted.PassiveSkillId,Asset)) return false;
    }
    for (const auto& Skill:AdmittedSynthesizedPassives)
    {
        const auto& Derived=Synthesized.FindChecked(Skill); const auto OwnerId=SynthesisOwners.FindChecked(Skill);
        const auto* Owner=State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==OwnerId;});
        for (const auto& Rule:Derived.Passive.Triggers)
        {
            const auto* Accepted=Battle.NativePassiveRules.Find(FOGTurnBattle::NativePassiveKey(OwnerId,Rule.Trigger.TriggerId));
            if (!Owner || !Accepted || Accepted->OwnerUnitId!=OwnerId || Accepted->PassiveSkillId!=Skill ||
                !FOGNativePassiveTrigger::StaticStruct()->CompareScriptStruct(&Accepted->Rule,&Rule,0))
            { Error=TEXT("An earned passive checkpoint is missing one of its exact original trigger bindings."); return false; }
            for (const auto& Action:Rule.Trigger.ActionIds)
                if (!Battle.HasAdmittedReactionExecutor(*Owner,Rule,Action))
                { Error=TEXT("An earned passive checkpoint lost its exact retained reaction executor."); return false; }
        }
        TArray<FOGDefinitionReference> Required; Derived.Passive.CollectRequiredDefinitions(Required);
        for (const auto& Ref:Required)
            if ((Ref.System==TEXT("effect") && !Battle.NativeEffectDefinitions.Contains(Ref.Id)) ||
                (Ref.System==UOGNativeCombatFieldDefinition::SystemId() && !Battle.NativeFieldDefinitions.Contains(Ref.Id)) ||
                (Ref.System==TEXT("combat_resource") && !Battle.NativeResourceSpecifications.Contains(FOGTurnBattle::NativePassiveKey(OwnerId,Ref.Id))))
            { Error=TEXT("An earned passive checkpoint lost its exact condition definition or resource."); return false; }
    }
    for (const auto& Pair:Battle.NativeResourceSpecifications)
    {
        auto* Asset=Cast<UOGCombatResourceDefinition>(Resolve(TEXT("combat_resource"),Pair.Value.ResourceId));
        if (!Asset || !(Asset->Specification==Pair.Value))
        { Error=TEXT("Accepted battle resource no longer matches its installed definition."); return false; }
        if (!PinAsset(TEXT("combat_resource"),Pair.Value.ResourceId,Asset)) return false;
    }
    for (const auto& Pair:Battle.NativeEffectDefinitions)
    {
        auto* Asset=Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),Pair.Key));
        if (!Asset || !(Asset->Specification==Pair.Value) || !Asset->ValidateDefinition(Error) ||
            !Asset->ValidateResolvedReferences(ResolveDefinition,Error))
        { Error=TEXT("Accepted effect no longer matches its installed definition."); return false; }
        if (!PinAsset(TEXT("effect"),Pair.Key,Asset) || !PinMechanicalClosure(*Asset)) return false;
    }
    TArray<FOGNativeCombatFieldSpecification> Fields; Battle.GetNativeFieldDefinitions(Fields);
    for (const auto& Field:Fields)
    {
        auto* Asset=Cast<UOGNativeCombatFieldDefinition>(Resolve(UOGNativeCombatFieldDefinition::SystemId(),Field.FieldId));
        if (!Asset || !(Asset->Specification==Field) || !Asset->ValidateDefinition(Error) ||
            !Asset->ValidateResolvedReferences(ResolveDefinition,Error))
        { if (Error.IsEmpty()) Error=TEXT("Accepted native field no longer matches its installed source specification."); return false; }
        // The installed consumer retains the complete versioned definition
        // closure, including observational cycles; every mechanical member
        // also matches the exact snapshot admitted by the combat executor.
        if (!PinAsset(UOGNativeCombatFieldDefinition::SystemId(),Field.FieldId,Asset) || !PinMechanicalClosure(*Asset)) return false;
    }
    for (const auto& Pair:Battle.NativeAbilities)
    {
        if (const auto* Derived=SynthesizedAbilities.Find(Pair.Value.SkillId))
        {
            if (!(*Derived==Pair.Value) ||
                (DerivedAbilityOwners.Contains(Pair.Value.SkillId) && Battle.NativeAbilityAssetPaths.Contains(Pair.Key)))
            { Error=TEXT("Accepted invented mechanics differ from their immutable grammar and earned-input proof."); return false; }
            if (DerivedAbilityOwners.Contains(Pair.Value.SkillId))
                continue; // Its exact grammar, earned inputs and dependencies are pinned above.
        }
        auto* Asset=Cast<UOGNativeCombatAbility>(Resolve(TEXT("ability"),Pair.Value.SkillId));
        const auto* Direct=Battle.NativeAbilityAssetPaths.Find(Pair.Key);
        bool bDirect=false;
        if (Direct)
        {
            const FSoftObjectPath Path(*Direct);
            if (Asset && FSoftObjectPath(Asset)!=Path)
            { Error=TEXT("An admitted ability source cannot be replaced by another asset."); return false; }
            if (!Asset)
            {
                // Older direct authored base assets are supported only by their
                // retained exact object path, never by loading an optional package as base.
                auto Proof=FOGDefinitionConsumerLease::ForBase(OptionalPackageHost.Get(),Path,Error);
                if (!Proof) return false;
                Asset=Cast<UOGNativeCombatAbility>(Path.TryLoad());
                bDirect=true;
            }
        }
        if (!Asset || !Asset->ValidateInstalled(Error) || !(Asset->Definition==Pair.Value))
        { if (Error.IsEmpty()) Error=TEXT("Accepted native ability source is missing or changed; encounter preserved."); return false; }
        if (!PinAsset(TEXT("ability"),Pair.Value.SkillId,Asset,bDirect)) return false;
    }
    for (const auto& Pair:Battle.WorldAbilities)
    {
        if (const auto* Derived=Synthesized.Find(Pair.Value.SkillId))
        {
            if (Pair.Key!=Derived->Ability.SkillId || !Derived->bHasWorldAbility ||
                !FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(&Pair.Value,&Derived->WorldAbility,0))
            { Error=TEXT("Accepted invented World action differs from its authored timing and geometry grammar."); return false; }
            continue;
        }
        auto* Asset=Cast<UOGWorldAbilityDefinition>(Resolve(TEXT("world_ability"),Pair.Key));
        if (!Asset || !FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(
                &Pair.Value,&Asset->Specification,0))
        { Error=TEXT("Accepted World ability no longer matches its exact installed timing and geometry."); return false; }
        if (!PinAsset(TEXT("world_ability"),Pair.Key,Asset)) return false;
    }
    if (WorldStore)
    {
        // Retired deliveries still retain original practice provenance in
        // this encounter's launch history. Recompute the cumulative closure
        // so later kit admission/recovery cannot drop those exact sources.
        TArray<FOGDefinitionReference> ProjectileUseSources;
        if (!FOGEquipmentGameplayService(*WorldStore,GetOptionalPackageHost()).ReadEncounterProjectileUseSources(
            State.BattleId,GetCanonicalWorldTick(),ProjectileUseSources,Error)) return false;
        for (const auto& Ref:ProjectileUseSources)
            if (!PinDeclared(Ref.System,Ref.Id)) return false;
    }
    Out=MoveTemp(Candidate); return true;
}

bool UOGGameCoreSubsystem::EncodeEncounterDefinitionClosure(
    const TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Consumers,FString& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    TMap<FString,FOGContentPackageRecord> Packages;
    for (const auto& Consumer:Consumers)
    {
        TArray<FOGContentPackageRecord> Closure;
        if (!Consumer || !Consumer->DescribeClosure(Closure,Error)) return false;
        for (const auto& P:Closure)
        {
            const FString Key=P.PackageId.ToString();
            if (const auto* Existing=Packages.Find(Key))
            {
                if (Existing->Version!=P.Version || Existing->ContentHash!=P.ContentHash ||
                    Existing->ManifestJson!=P.ManifestJson)
                { Error=TEXT("Encounter consumers disagree on exact content provenance."); return false; }
            }
            else Packages.Add(Key,P);
        }
    }
    TArray<FString> Keys; Packages.GetKeys(Keys); Keys.Sort();
    auto Field=[&Out](const FString& Value){Out+=LexToString(Value.Len())+TEXT(":")+Value;};
    Field(TEXT("noworld.encounter_definition_closure.v1"));
    for (const auto& Key:Keys)
    {
        const auto& P=Packages.FindChecked(Key);
        Field(Key); Field(LexToString(P.Version)); Field(P.ContentHash); Field(P.ManifestJson);
    }
    // Installation paths are deliberately not identity: verified relocation is compatible.
    return true;
}

bool UOGGameCoreSubsystem::EncodeEncounterDefinitionSources(
    const TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Consumers,FString& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    TSet<FString> Unique;
    for (const auto& Consumer:Consumers)
    {
        if (!Consumer) { Error=TEXT("Encounter definition source lease is absent."); return false; }
        for (const auto& Source:Consumer->GetDefinitionSources()) Unique.Add(Source);
    }
    TArray<FString> Ordered=Unique.Array(); Ordered.Sort();
    auto Field=[&Out](const FString& Value){Out+=LexToString(Value.Len())+TEXT(":")+Value;};
    Field(TEXT("noworld.encounter_definition_sources.v1"));
    for (const auto& Source:Ordered) Field(Source);
    return true;
}

void UOGGameCoreSubsystem::ReleaseCompletedEncounterDefinitions()
{
    if (IsNativeCombatHandoffPending()) return;
    if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Completed)
    {
        ActiveEncounterDefinitionConsumers.Reset();
        LastEarnedKitAttempt.Reset();
    }
}
