#include "Progression/OGCharacterAdvancementDefinition.h"
#include "../Combat/OGCombatPersonalExperience.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Object(const FString& Text,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("Advancement content requires an unambiguous JSON object."); return false; }
    return true;
}
bool MeaningfulFoundation(const TSharedPtr<FJsonObject>& Node)
{
    FString Source;
    if (Node->TryGetStringField(TEXT("source"),Source))
        return Source==TEXT("rank") || Source==TEXT("capability") || Source==TEXT("entity");
    for (const TCHAR* Field:{TEXT("all"),TEXT("any")})
    {
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (Node->TryGetArrayField(Field,Items))
        {
            if (Items->IsEmpty()) return false;
            // Every alternative must retain a real floor; conjunctive proofs
            // may add other evidence after their necessary foundation.
            const bool All=FString(Field)==TEXT("all");
            bool Found=false;
            for (const auto& Item:*Items)
            {
                const bool Has=Item && Item->Type==EJson::Object && MeaningfulFoundation(Item->AsObject());
                if (!All && !Has) return false;
                Found|=Has;
            }
            return Found;
        }
    }
    return false;
}
bool Quality(int32 V) { return V>=-1 && V<=10000; }
bool Reference(const FOGDefinitionReference& R)
{ return R.Id.IsValid() && !R.System.IsNone() && R.MinimumVersion>0; }
bool PayloadPath(const FString& Path)
{
    TArray<FString> Parts; Path.ParseIntoArray(Parts,TEXT("."),false);
    return !Parts.IsEmpty() && !Parts.ContainsByPredicate([](const auto& Part){return Part.TrimStartAndEnd().IsEmpty();});
}
bool ExactMap(const TMap<FName,FOGLargeNumber>& Map,FString& Error)
{
    for (const auto& P:Map)
        if (P.Key.IsNone() || !P.Value.HasValidExactEncoding() || P.Value.GetSign()<0)
        { Error=TEXT("Practice dimensions require named nonnegative exact authored values."); return false; }
    return true;
}
}

bool UOGCharacterAdvancementDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        SubjectKinds.IsEmpty() || AcceptedSourceEventTypes.IsEmpty() || Operations.IsEmpty() ||
        !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("Advancement requires source authority, actual subject/source types, qualification and outcomes."); return false; }
    if (!DirectionTitle.IsEmpty() || !DirectionOutcome.IsEmpty() || !DirectionWarning.IsEmpty())
    {
        if (bAutomatic || DirectionTitle.ToString().TrimStartAndEnd().IsEmpty() ||
            DirectionOutcome.ToString().TrimStartAndEnd().IsEmpty() || DirectionTitle.ToString()==DefinitionId.ToString())
        { Error=TEXT("An owner invitation needs its public name and outcome, separately from automatic or hidden rules."); return false; }
        const bool Risk=!Effects.IsEmpty() || RequestedIrreversibleLossBps>0 || bProtectedCatastrophicCollapse ||
            Operations.ContainsByPredicate([](const auto& Operation)
            {
                return Operation.Kind==EOGCharacterAdvancementOperation::GrandVacancy ||
                    !Operation.GrandPreviousBearerPath.IsEmpty() || Operation.SourceFactors.ContainsByPredicate(
                        [](const auto& Donor){return Donor.DonorCompletenessCostBps>0;});
            });
        if (Risk && DirectionWarning.ToString().TrimStartAndEnd().IsEmpty())
        { Error=TEXT("The owner must see the consequences for others and any irreversible losses before directing this development."); return false; }
    }
    for (FName Kind:SubjectKinds)
        if (Kind!=TEXT("ruler") && Kind!=TEXT("protagonist") && Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation"))
        { Error=TEXT("Advancement subjects must be actual independently existing characters."); return false; }
    if ((!IdentityId.IsEmpty() && !IdentityId.IsValid()) || (!VersionId.IsEmpty() && !VersionId.IsValid()))
    { Error=TEXT("Character-specific advancement selectors require canonical identity/version references."); return false; }
    for (FName Type:AcceptedSourceEventTypes)
        if (Type.IsNone()) { Error=TEXT("Advancement source event type cannot be empty."); return false; }
    const auto& Personal=PersonalCombat;
    for (const auto* Value:{&Personal.MinimumDirectDamage,&Personal.MinimumPeriodicDamage,&Personal.MinimumHealing})
        if (!Value->HasValidExactEncoding() || Value->GetSign()<0)
        { Error=TEXT("Personal combat thresholds require exact nonnegative amounts."); return false; }
    if ((!Personal.EncounterDefinition.IsEmpty() && !Personal.EncounterDefinition.IsValid()) ||
        (!Personal.CompletedOwnSkill.IsEmpty() && !Personal.CompletedOwnSkill.IsValid()) ||
        (!Personal.CompletedOwnVersion.IsEmpty() && (!Personal.CompletedOwnVersion.IsValid() || !Personal.CompletedOwnSkill.IsValid())) ||
        (Personal.HasTerms() && (AcceptedSourceEventTypes.Num()!=1 ||
            AcceptedSourceEventTypes[0]!=FOGCombatPersonalExperience::EventType())))
    { Error=TEXT("Personal combat terms require a single witnessed encounter source and valid skill/Version scope."); return false; }
    if (RequestedIrreversibleLossBps<0 || RequestedIrreversibleLossBps>10000 ||
        MaximumOfflineLossBps<0 || MaximumOfflineLossBps>10000 ||
        !FOGStrategicRuleExecution::ValidatePredicate(CausallyLockedPredicateJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("Development consequences require an authored offline-loss envelope."); return false; }
    for (const auto& R:RequiredSkills)
        if (!R.SkillId.IsValid() || R.State.IsNone() || !ExactMap(R.MinimumPractice,Error))
        { if (Error.IsEmpty()) Error=TEXT("Skill qualifications require exact learned states and practice dimensions."); return false; }
    for (const auto& R:RequiredFactors)
        if (!R.FactorId.IsValid() || (!R.SubstanceId.IsEmpty() && !R.SubstanceId.IsValid()) ||
            !Quality(R.MinimumPurityBps) || !Quality(R.MinimumMaturityBps) || !Quality(R.MinimumCompletenessBps))
        { Error=TEXT("Factor qualifications require actual constituent identity and authored quality intervals."); return false; }
    for (const auto& R:RequiredClasses)
        if (!R.ClassId.IsValid() || R.AttainedTier.IsNone())
        { Error=TEXT("Class qualification requires an exact discipline and attained mastery tier."); return false; }
    for (const auto& R:RequiredEvents)
        if (R.EventType.IsNone() || R.MinimumDistinctEvents<1 ||
            (R.Subject!=TEXT("subject") && R.Subject!=TEXT("actor")) ||
            !FOGStrategicRuleExecution::ValidatePredicate(R.PredicateJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Development proofs require exact canonical events, subjects and predicates."); return false; }
    bool Transcendence=false;
    TSet<FString> Targets;
    for (const auto& Op:Operations)
    {
        const FString Key=LexToString(static_cast<uint8>(Op.Kind))+TEXT(":")+Op.Id.ToString()+TEXT(":")+Op.SecondaryId.ToString();
        TSharedPtr<FJsonObject> Patch;
        if (static_cast<uint8>(Op.Kind)>static_cast<uint8>(EOGCharacterAdvancementOperation::SkillInvention) ||
            Targets.Contains(Key) || (bAutomatic && Op.bPlayerDirected) || !Object(Op.StatePatchJson,Patch,Error))
        { if (Error.IsEmpty()) Error=TEXT("Development operations must be unambiguous; player-directed commitments cannot run automatically."); return false; }
        Targets.Add(Key);
        const bool Succession=!Op.GrandPreviousBearerPath.IsEmpty() || !Op.GrandPreviousMandateReceiptPath.IsEmpty() ||
            !Op.GrandSuccessionReason.IsNone();
        if (Succession && (Op.Kind!=EOGCharacterAdvancementOperation::GrandAppointment ||
            !PayloadPath(Op.GrandPreviousBearerPath) || !PayloadPath(Op.GrandPreviousMandateReceiptPath) ||
            Op.GrandPreviousBearerPath==Op.GrandPreviousMandateReceiptPath || Op.GrandSuccessionReason.IsNone()))
        { Error=TEXT("Grand succession requires an authored cause and distinct immutable incumbent/mandate receipt paths."); return false; }
        // These are written by the resolver from actual receipts and cannot be
        // replaced by an authored JSON patch masquerading as persisted proof.
        for (const TCHAR* Reserved:{TEXT("practice"),TEXT("native_integration"),TEXT("native_selection"),TEXT("skill_invention"),TEXT("native_integration_suspended"),TEXT("development_provenance"),TEXT("qualification"),
            TEXT("qualification_receipt_id"),TEXT("native_contributions"),TEXT("composition_receipt_id"),TEXT("synthesis_definition_id"),
            TEXT("expression_definition_id"),TEXT("expression_definition_system"),TEXT("definition_provenance"),TEXT("personal_world_id"),
            TEXT("factor_lineage_contributions"),TEXT("development_receipt_id"),TEXT("development_observed_world_tick_exact"),
            TEXT("grand_succession_source_event_id"),TEXT("grand_succession_previous_bearer_id"),TEXT("grand_succession_previous_mandate_receipt_id"),
            TEXT("grand_succession_vacancy_receipt_id")})
            if (Patch->HasField(Reserved)) { Error=TEXT("Development state patches cannot overwrite canonical evidence or integration authority."); return false; }
        if (Op.Kind!=EOGCharacterAdvancementOperation::RestoreEffectiveRank &&
            Op.Kind!=EOGCharacterAdvancementOperation::Reinforcement && !Op.Id.IsValid())
        { Error=TEXT("A development operation requires an exact authored result identity."); return false; }
        if (Op.Kind==EOGCharacterAdvancementOperation::Skill)
        {
            if (Op.ResultState.IsNone() || !ExactMap(Op.PracticeGrants,Error))
            { if (Error.IsEmpty()) Error=TEXT("Skill development requires its resulting causal state."); return false; }
            TSet<FOGContentId> Inputs;
            for (const auto& Input:Op.InputSkills)
            {
                if (!Input.IsValid() || Inputs.Contains(Input))
                { Error=TEXT("Skill synthesis inputs must be distinct actual learned techniques."); return false; }
                Inputs.Add(Input);
            }
            if (!Op.NativeDefinition.Id.IsEmpty() && (!Reference(Op.NativeDefinition) ||
                (Op.NativeRole==TEXT("passive")?Op.NativeDefinition.System!=TEXT("passive"):
                    ((Op.NativeRole!=TEXT("active") && Op.NativeRole!=TEXT("ultimate")) || Op.NativeDefinition.System!=TEXT("ability")))))
            { Error=TEXT("A learned kit integration requires an installed native definition and an explicit kit role."); return false; }
            if ((Op.bSelectForKit || Op.ReplacesSkillId.IsValid()) && !Reference(Op.NativeDefinition))
            { Error=TEXT("A kit choice must retain its actual native definition."); return false; }
            for (const auto& Resource:Op.NativeResources)
                if (!Reference(Resource) || Resource.System!=TEXT("combat_resource") || !Reference(Op.NativeDefinition))
                { Error=TEXT("A learned technique resource must retain its published combat-resource definition."); return false; }
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Factor)
        {
            if (!Op.SubstanceId.IsValid() || !Quality(Op.ResultPurityBps) || !Quality(Op.ResultMaturityBps) ||
                !Quality(Op.ResultCompletenessBps) || !Quality(Op.ResultExpressionBps) ||
                (!Op.ParentFactors.IsEmpty() && Op.LineageRelation.IsNone()))
            { Error=TEXT("Factor development requires source-specific substance and valid authored qualities/lineage."); return false; }
            TSet<FOGContentId> Parents;
            for (const auto& Parent:Op.ParentFactors)
            {
                if (!Parent.IsValid() || Parent==Op.Id || Parents.Contains(Parent))
                { Error=TEXT("Factor synthesis requires distinct retained parent constituents."); return false; }
                Parents.Add(Parent);
            }
            TSet<FString> SourcePaths;
            for (const auto& Source:Op.SourceFactors)
            {
                const FString Path=Source.OwnerPath+TEXT("|")+Source.InstancePath;
                if (Source.DonorCompletenessCostBps<0 || Source.DonorCompletenessCostBps>10000 ||
                    (Source.DonorCompletenessCostBps>0 && (!Op.bPlayerDirected || bAutomatic)))
                { Error=TEXT("Donor loss requires an exact basis-point amount and a directed development operation."); return false; }
                if (!PayloadPath(Source.OwnerPath) || !PayloadPath(Source.InstancePath) || SourcePaths.Contains(Path) ||
                    !Source.FactorId.IsValid() || (!Source.SubstanceId.IsEmpty() && !Source.SubstanceId.IsValid()) ||
                    Source.RelationKind.IsNone() || !Quality(Source.MinimumPurityBps) || !Quality(Source.MinimumMaturityBps) ||
                    !Quality(Source.MinimumCompletenessBps) || !FOGStrategicRuleExecution::ValidatePredicate(Source.EligibilityJson,Error))
                { if (Error.IsEmpty()) Error=TEXT("Factor donor inputs require exact canonical receipt paths, constituent identities and authored causal conditions."); return false; }
                SourcePaths.Add(Path);
            }
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::RankDevelopment ||
            Op.Kind==EOGCharacterAdvancementOperation::RankBreakthrough || Op.Kind==EOGCharacterAdvancementOperation::EffectiveRank)
        {
            if (!Reference(Op.RankRules) || Op.RankRules.System!=TEXT("rank_suppression") ||
                Op.ResultLevel<1 || Op.ResultLevel>100)
            { Error=TEXT("Rank development requires the shared canonical ordering and an authored level within 1–100."); return false; }
        }
        else if (Op.Kind==EOGCharacterAdvancementOperation::Transcendence)
        {
            Transcendence=true;
            if (bAutomatic) { Error=TEXT("Irreversible Transcendence requires the explicit developmental command."); return false; }
        }
        else if ((Op.Kind==EOGCharacterAdvancementOperation::Class || Op.Kind==EOGCharacterAdvancementOperation::GrandVacancy ||
            Op.Kind==EOGCharacterAdvancementOperation::Route || Op.Kind==EOGCharacterAdvancementOperation::Form ||
            Op.Kind==EOGCharacterAdvancementOperation::Reinforcement) && Op.ResultState.IsNone())
        { Error=TEXT("The authored developmental transition must name its actual resulting state."); return false; }
        if (Op.Kind==EOGCharacterAdvancementOperation::Route && !Op.SecondaryId.IsValid())
        { Error=TEXT("A developmental route requires its exact route and node identities."); return false; }
        if (Op.Kind==EOGCharacterAdvancementOperation::WorldFantasm &&
            (!Reference(Op.NativeDefinition) || Op.NativeDefinition.System!=TEXT("world_fantasm_expression")))
        { Error=TEXT("World Fantasm expression requires a published native execution profile."); return false; }
        if (Op.Kind==EOGCharacterAdvancementOperation::SkillInvention &&
            (!Reference(Op.NativeDefinition) || Op.NativeDefinition.System!=TEXT("skill_synthesis") || Op.ResultState.IsNone()))
        { Error=TEXT("Original skill invention requires its installed bounded synthesis grammar and resulting learned state."); return false; }
        if (Op.Kind==EOGCharacterAdvancementOperation::PersonalWorld &&
            (!Reference(Op.NativeDefinition) || Op.NativeDefinition.System!=TEXT("personal_world_synthesis")))
        { Error=TEXT("Personal World evolution requires an installed low-level history-driven synthesis grammar."); return false; }
        if (Op.Kind==EOGCharacterAdvancementOperation::Constitution &&
            (!Reference(Op.NativeDefinition) || Op.NativeDefinition.System!=TEXT("constitution") || Op.ConstitutionStateChanges.IsEmpty()))
        { Error=TEXT("Physical mutation requires the exact existing constitution and authored claim-state transitions."); return false; }
        if (Op.Kind==EOGCharacterAdvancementOperation::Recovery &&
            (!Op.HealthRestoration.HasValidExactEncoding() || Op.HealthRestoration.GetSign()<0 ||
                Op.HealthRestorationBps<0 || Op.HealthRestorationBps>10000 ||
                (Op.HealthRestorationBps>0 && !Op.HealthRestoration.IsZero()) ||
                Op.InjurySeverityBps < -1 || Op.InjurySeverityBps>10000 ||
                (Op.InjurySeverityBps>=0 && Op.InjuryState.IsNone()) ||
                (Op.HealthRestoration.IsZero() && Op.HealthRestorationBps==0 && Op.InjurySeverityBps<0)))
        { Error=TEXT("Recovery requires authored exact healing or injury restoration; a lifecycle label cannot grant health."); return false; }
    }
    if (Transcendence)
    {
        TSharedPtr<FJsonObject> Foundation;
        if (PowerFoundationJson.IsEmpty() || !FOGStrategicRuleExecution::ValidatePredicate(PowerFoundationJson,Error) ||
            !Object(PowerFoundationJson,Foundation,Error) || !MeaningfulFoundation(Foundation) ||
            (RequiredEvents.IsEmpty() && RequiredSkills.IsEmpty() && RequiredFactors.IsEmpty() && RequiredClasses.IsEmpty()))
        { if (Error.IsEmpty()) Error=TEXT("Transcendence needs a real power/Existence floor and independently resolved personal proofs."); return false; }
    }
    else if (!PowerFoundationJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(PowerFoundationJson,Error)) return false;
    for (const auto& Cost:Costs)
        if (!Cost.ResourceId.IsValid() || Cost.Amount<0) { Error=TEXT("Development costs require authored nonnegative resources."); return false; }
    for (const auto& Effect:Effects)
    {
        TSharedPtr<FJsonObject> Payload;
        if (Effect.Kind.IsNone() || !Object(Effect.PayloadJson,Payload,Error)) return false;
    }
    return true;
}

void UOGCharacterAdvancementDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Op:Operations)
    {
        if (Op.NativeDefinition.Id.IsValid()) Out.Add(Op.NativeDefinition);
        Out.Append(Op.NativeResources);
        if (Op.RankRules.Id.IsValid()) Out.Add(Op.RankRules);
    }
}
