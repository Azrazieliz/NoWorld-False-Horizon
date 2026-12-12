#include "World/OGExistentialContinuity.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSovereigntyJson.h"

using namespace OGSovereigntyJson;
namespace
{
TSharedPtr<FJsonValue> At(const TSharedPtr<FJsonObject>& Object,const FString& Path)
{
    TArray<FString> Parts; Path.ParseIntoArray(Parts,TEXT("."),false); auto Current=Object;
    for (int32 I=0;I<Parts.Num();++I)
    {
        if (!Current || Parts[I].IsEmpty()) return {};
        const auto* Value=Current->Values.Find(Parts[I]); if (!Value || !*Value) return {};
        if (I==Parts.Num()-1) return *Value;
        if ((*Value)->Type!=EJson::Object) return {}; Current=(*Value)->AsObject();
    }
    return {};
}
bool RequiresRoute(EOGIndividualLifeTransition Transition)
{
    return Transition==EOGIndividualLifeTransition::Resurrect || Transition==EOGIndividualLifeTransition::Regress ||
        Transition==EOGIndividualLifeTransition::Reincarnate;
}
}

bool UOGExistentialContinuityDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        !FOGStrategicRuleExecution::ValidatePredicate(TerminalEvidenceJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("Existential continuity requires its explicit sourced metaphysical law."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto& Mechanism:Mechanisms)
    {
        if (!Mechanism.RouteId.IsValid() || Seen.Contains(Mechanism.RouteId) ||
            static_cast<uint8>(Mechanism.Source)>static_cast<uint8>(EOGContinuityMechanismSource::EquippedItems) ||
            static_cast<uint8>(Mechanism.Outcome)>static_cast<uint8>(EOGContinuityOutcome::OngoingRecovery) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Mechanism.EligibilityJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Continuity mechanisms require distinct sourced routes and real state predicates."); return false; }
        Seen.Add(Mechanism.RouteId);
        if (Mechanism.Source==EOGContinuityMechanismSource::RelatedWorldEntities)
        {
            if (Mechanism.RelatedEntityKinds.IsEmpty() || Mechanism.SubjectReferencePath.TrimStartAndEnd().IsEmpty())
            { Error=TEXT("Related recovery mechanisms must declare their real entity kind and subject relation."); return false; }
            TArray<FString> Parts; Mechanism.SubjectReferencePath.ParseIntoArray(Parts,TEXT("."),false);
            if (Parts.IsEmpty() || Parts.ContainsByPredicate([](const auto& Part){return Part.IsEmpty() || Part!=Part.TrimStartAndEnd();}))
            { Error=TEXT("A recovery subject relation requires an unambiguous canonical object path."); return false; }
            TSet<FName> Kinds;
            for (const auto Kind:Mechanism.RelatedEntityKinds)
            { if (Kind.IsNone() || Kinds.Contains(Kind)) { Error=TEXT("Recovery mechanism entity kinds must be distinct."); return false; } Kinds.Add(Kind); }
        }
    }
    return true;
}

bool FOGExistentialContinuityService::Evaluate(const UOGExistentialContinuityDefinition& Law,const FOGStrategicRuleContext& Context,
    TArray<FOGContinuityWitness>& Routes,bool& Terminal,TSharedPtr<FJsonObject>& Proof,FString& Error) const
{
    Routes.Reset(); Terminal=false; Proof=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> EvidenceRows;
    for (const auto& Mechanism:Law.Mechanisms)
    {
        TArray<TPair<FOGEntityId,TSharedPtr<FJsonObject>>> Candidates;
        if (Mechanism.Source==EOGContinuityMechanismSource::OwnedItems || Mechanism.Source==EOGContinuityMechanismSource::EquippedItems)
        {
            TArray<FOGItemInstanceRecord> Items; TMap<FOGEntityId,FOGEquipmentBindingRecord> Equipment;
            if (Mechanism.Source==EOGContinuityMechanismSource::OwnedItems)
            { if (!Store.ListItemInstancesByOwner(Context.SubjectId,Items,Error)) return false; }
            else
            {
                TArray<FOGEquipmentBindingRecord> Bindings;
                if (!Store.ListEquipmentBindings(Context.SubjectId,Bindings,Error)) return false;
                for (const auto& Binding:Bindings)
                {
                    if (Binding.WearerEntityId!=Context.SubjectId || Equipment.Contains(Binding.ItemId)) continue;
                    bool Found=false; FOGItemInstanceRecord Item;
                    if (!Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error)) return false;
                    if (!Found) { Error=TEXT("An equipped recovery mechanism is missing its canonical item instance."); return false; }
                    Equipment.Add(Binding.ItemId,Binding); Items.Add(MoveTemp(Item));
                }
            }
            for (const auto& Item:Items)
            {
                if ((Mechanism.Source==EOGContinuityMechanismSource::OwnedItems && Item.OwnerEntityId!=Context.SubjectId) ||
                    Item.CreatedWorldTick>Context.WorldTick) continue;
                auto State=MakeShared<FJsonObject>(); TSharedPtr<FJsonObject> Durability,Evolution,History;
                if (!OGSovereigntyJson::Read(Item.DurabilityStateJson,Durability,Error) || !OGSovereigntyJson::Read(Item.EvolutionStateJson,Evolution,Error) ||
                    !OGSovereigntyJson::Read(Item.HistoryStateJson,History,Error)) return false;
                State->SetObjectField(TEXT("durability"),Durability); State->SetObjectField(TEXT("evolution"),Evolution); State->SetObjectField(TEXT("history"),History);
                State->SetStringField(TEXT("item_id"),Item.ItemId.ToString()); State->SetStringField(TEXT("owner_id"),Item.OwnerEntityId.ToString());
                State->SetStringField(TEXT("definition_id"),Item.DefinitionId.ToString()); State->SetStringField(TEXT("rank_id"),Item.CurrentRankId.ToString());
                State->SetStringField(TEXT("quality_id"),Item.QualityId.ToString());
                if (const auto* Binding=Equipment.Find(Item.ItemId))
                {
                    TSharedPtr<FJsonObject> BindingState;
                    if (!OGSovereigntyJson::Read(Binding->StateJson,BindingState,Error)) return false;
                    auto Actual=MakeShared<FJsonObject>(); Actual->SetStringField(TEXT("wearer_id"),Binding->WearerEntityId.ToString());
                    Actual->SetStringField(TEXT("item_id"),Binding->ItemId.ToString()); Actual->SetStringField(TEXT("slot_id"),Binding->SlotId.ToString());
                    Actual->SetObjectField(TEXT("state"),BindingState); State->SetObjectField(TEXT("equipment"),Actual);
                }
                Candidates.Emplace(Item.ItemId,State);
            }
        }
        else
        {
            TArray<FOGEntityId> Ids;
            if (Mechanism.Source==EOGContinuityMechanismSource::Subject) Ids.Add(Context.SubjectId);
            else for (const auto Kind:Mechanism.RelatedEntityKinds)
            { TArray<FOGEntityId> KindIds; if (!Store.ListEntityIdsByKind(Kind,KindIds,Error)) return false; Ids.Append(KindIds); }
            Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
            for (const auto& Candidate:Ids)
            {
                bool Found=false; FName Kind; FString Json; int64 Revision=0; TSharedPtr<FJsonObject> State;
                if (!Store.TryReadEntity(Candidate,Found,Kind,Json,Revision,Error)) return false;
                if (!Found) continue;
                if (!OGSovereigntyJson::Read(Json,State,Error)) return false;
                if (State->HasField(TEXT("diagnosticFixture"))) continue;
                if (Mechanism.Source==EOGContinuityMechanismSource::RelatedWorldEntities)
                {
                    const auto Relation=At(State,Mechanism.SubjectReferencePath); FString Subject;
                    if (!Relation || !Relation->TryGetString(Subject) || Subject!=Context.SubjectId.ToString()) continue;
                }
                // Preserve genuine relation fields such as an operation's
                // entity_id (its patient) or a contract's subordinate. The
                // containing record identity has a separate trusted name.
                State->SetStringField(TEXT("canonical_entity_id"),Candidate.ToString());
                State->SetStringField(TEXT("canonical_entity_kind"),Kind.ToString());
                Candidates.Emplace(Candidate,State);
            }
        }
        // The rule selects its route; canonical identity only makes selection
        // reproducible among multiple equally eligible sources of that route.
        Candidates.Sort([](const auto& A,const auto& B){return A.Key.ToString()<B.Key.ToString();});
        for (const auto& Candidate:Candidates)
        {
            auto Check=Context; Check.Bindings.Add(TEXT("mechanism"),Candidate.Key); Check.Evidence=MakeShared<FJsonObject>();
            Check.Facts=MakeShared<FJsonObject>(); if (Context.Facts) Check.Facts->Values=Context.Facts->Values;
            Check.Facts->SetObjectField(TEXT("mechanism"),Candidate.Value);
            bool Available=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Mechanism.EligibilityJson,Check,Available,Error)) return false;
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("route_id"),Mechanism.RouteId.ToString());
            Row->SetStringField(TEXT("mechanism_id"),Candidate.Key.ToString()); Row->SetBoolField(TEXT("available"),Available);
            Row->SetObjectField(TEXT("canonical_inputs"),Check.Evidence); EvidenceRows.Add(MakeShared<FJsonValueObject>(Row));
            if (Available) { FOGContinuityWitness Witness; Witness.RouteId=Mechanism.RouteId; Witness.Outcome=Mechanism.Outcome;
                Witness.MechanismId=Candidate.Key; Witness.Evidence=Check.Evidence;
                Witness.CanonicalState=Candidate.Value; Routes.Add(MoveTemp(Witness)); }
        }
    }
    auto Check=Context; Check.Evidence=MakeShared<FJsonObject>(); bool PositiveTerminal=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Law.TerminalEvidenceJson,Check,PositiveTerminal,Error)) return false;
    // A constant/empty predicate cannot stand in for proof that an individual's
    // existence has actually been destroyed and every legitimate route lost.
    Terminal=PositiveTerminal && !Check.Evidence->Values.IsEmpty() && Routes.IsEmpty();
    Proof->SetArrayField(TEXT("mechanism_evaluations"),EvidenceRows); Proof->SetObjectField(TEXT("terminal_inputs"),Check.Evidence);
    Proof->SetBoolField(TEXT("positive_terminal_evidence"),PositiveTerminal); Proof->SetBoolField(TEXT("no_viable_route"),Routes.IsEmpty());
    return true;
}

bool FOGExistentialContinuityService::Qualify(const UOGIndividualLifecycleRuleDefinition& Rule,const FOGWorldIndividualView& Before,
    FOGStrategicRuleContext& Context,bool& Eligible,FString& Error) const
{
    Eligible=true;
    const bool Exceptional=Rule.Transition==EOGIndividualLifeTransition::ExistentialDestroy || Rule.Transition==EOGIndividualLifeTransition::Terminate ||
        Rule.Transition==EOGIndividualLifeTransition::Regress || Rule.Transition==EOGIndividualLifeTransition::Reincarnate;
    if (!Exceptional && !RequiresRoute(Rule.Transition) && Rule.ContinuityLaw.Id.IsEmpty()) return true;
    FOGContentId LawId=Rule.ContinuityLaw.Id; TSharedPtr<FJsonObject> Life;
    if (!OGSovereigntyJson::Read(Before.LifecycleJson,Life,Error)) return false;
    FString RetainedLaw;
    if (LawId.IsEmpty() && Life->TryGetStringField(TEXT("continuity_law_id"),RetainedLaw)) LawId=FOGContentId(RetainedLaw);
    if (LawId.IsEmpty())
    {
        if (Before.LifeState==TEXT("existentially_destroyed") || Exceptional)
        { Error=TEXT("Exceptional continuation requires the individual's actual retained metaphysical law."); return false; }
        return true; // Existing independently qualified physical resurrection rules retain their authority.
    }
    auto* Library=UOGDefinitionLibrary::Get(); auto* Law=Library?Cast<UOGExistentialContinuityDefinition>(Library->Resolve(UOGExistentialContinuityDefinition::SystemId(),LawId)):nullptr;
    if (!Law || !Law->ValidateDefinition(Error))
    { Error=TEXT("The individual's retained continuity law is unavailable; its history is preserved."); return false; }
    TSharedPtr<FJsonObject> Source;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Law,Context.PackageHost,Source,Error)) return false;
    TArray<FOGContinuityWitness> Routes; bool Terminal=false; TSharedPtr<FJsonObject> Proof;
    if (!Evaluate(*Law,Context,Routes,Terminal,Proof,Error)) return false;
    if (Rule.Transition==EOGIndividualLifeTransition::Terminate)
        Eligible=Before.LifeState==TEXT("existentially_destroyed") && Terminal;
    else if (RequiresRoute(Rule.Transition))
    {
        const auto Outcome=Rule.Transition==EOGIndividualLifeTransition::Regress?EOGContinuityOutcome::Regression:
            (Rule.Transition==EOGIndividualLifeTransition::Reincarnate?EOGContinuityOutcome::Reincarnation:EOGContinuityOutcome::RestoreOriginal);
        const auto* Selected=Routes.FindByPredicate([&](const auto& Route){return Route.Outcome==Outcome &&
            (Rule.ContinuityRouteId.IsEmpty() || Route.RouteId==Rule.ContinuityRouteId);});
        Eligible=Selected!=nullptr;
        if (Selected)
        {
            Context.Bindings.Add(TEXT("mechanism"),Selected->MechanismId);
            if (!Context.Facts) Context.Facts=MakeShared<FJsonObject>();
            Context.Facts->SetObjectField(TEXT("mechanism"),Selected->CanonicalState);
            auto Selection=MakeShared<FJsonObject>(); Selection->SetStringField(TEXT("route_id"),Selected->RouteId.ToString());
            Selection->SetStringField(TEXT("mechanism_id"),Selected->MechanismId.ToString());
            Selection->SetObjectField(TEXT("canonical_state"),Selected->CanonicalState);
            Selection->SetObjectField(TEXT("qualification_inputs"),Selected->Evidence);
            Proof->SetObjectField(TEXT("selected_mechanism"),Selection);
        }
    }
    Proof->SetStringField(TEXT("law_id"),LawId.ToString()); Proof->SetObjectField(TEXT("definition_provenance"),Source);
    if (Context.Evidence) Context.Evidence->SetObjectField(TEXT("existential_continuity"),Proof);
    return true;
}

bool FOGExistentialContinuityService::Read(const FOGEntityId& Subject,int64 Tick,FOGExistentialContinuityView& Out,
    FString& Error,FOGOptionalPackageHost* Host) const
{
    Out={}; FOGWorldIndividualView Individual;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Subject,Tick,Individual,Error)) return false;
    Out.IndividualId=Subject; Out.LifeState=Individual.LifeState; Out.IncarnationId=Subject;
    TSharedPtr<FJsonObject> Life;
    if (!OGSovereigntyJson::Read(Individual.LifecycleJson,Life,Error)) return false;
    FOGEntityId Incarnation;
    if (!Id(Life,TEXT("incarnation_id"),Incarnation,false)) return false;
    if (Incarnation.IsValid()) Out.IncarnationId=Incarnation;
    if (Individual.LifeState==TEXT("alive"))
    { Out.Status=Individual.bAvailable?TEXT("alive"):TEXT("unavailable"); Out.Description=FText::FromString(Individual.bAvailable?TEXT("Your current life continues."):TEXT("Recovery or release is required before direct action.")); return true; }
    if (Individual.LifeState==TEXT("terminal"))
    {
        bool Found=false; FOGWorldEvent Terminal; TSharedPtr<FJsonObject> Payload;
        if (!Id(Life,TEXT("terminal_event_id"),Out.TerminalReceipt) || !Store.TryReadWorldEvent(Out.TerminalReceipt,Found,Terminal,Error)) return false;
        FString After;
        if (!Found || Terminal.EventType!=TEXT("individual.terminated") || Terminal.PrimaryEntity!=Subject || Terminal.WorldTick>Tick ||
            !OGSovereigntyJson::Read(Terminal.PayloadJson,Payload,Error) || !Payload->TryGetStringField(TEXT("after_life_state"),After) || After!=TEXT("terminal"))
        { Error=TEXT("Terminal history requires its authentic completed existential consequence."); return false; }
        Out.Status=TEXT("terminal"); Out.bWorldMayContinue=false; Out.bMayInitiateNewWorld=true;
        Out.Description=FText::FromString(TEXT("This life has ended without a remaining continuation. Its history can be preserved before a new World begins.")); return true;
    }
    Out.Status=TEXT("assessment_required"); Out.Description=FText::FromString(TEXT("This life is unavailable. The World continues while legitimate recovery is evaluated."));
    FString LawText;
    if (!Life->TryGetStringField(TEXT("continuity_law_id"),LawText)) return true;
    auto* Library=UOGDefinitionLibrary::Get(); auto* Law=Library?Cast<UOGExistentialContinuityDefinition>(Library->Resolve(UOGExistentialContinuityDefinition::SystemId(),FOGContentId(LawText))):nullptr;
    if (!Law || !Law->ValidateDefinition(Error)) { Error.Reset(); return true; }
    FOGStrategicRuleContext Context; Context.ActorId=Subject; Context.SubjectId=Subject; Context.TargetId=Subject;
    Context.LocationId=Individual.LocationId; Context.WorldTick=Tick; Context.PackageHost=Host;
    if (!FOGCharacterWorldStateService(Store).BuildIndividualFacts(Subject,Tick,Context.Facts,Error)) return false;
    // UI evaluates current canonical facts, never undisclosed source-event prose.
    TArray<FOGContinuityWitness> Routes; bool Terminal=false; TSharedPtr<FJsonObject> Proof;
    if (!Evaluate(*Law,Context,Routes,Terminal,Proof,Error)) return false;
    if (!Routes.IsEmpty())
    {
        const bool Ongoing=Routes.ContainsByPredicate([](const auto& Route){return Route.Outcome==EOGContinuityOutcome::OngoingRecovery;});
        Out.Status=Ongoing?TEXT("recovery_underway"):TEXT("recovery_possible");
        Out.Description=FText::FromString(Ongoing?TEXT("A recovery is underway. The surrounding World continues while its outcome remains unresolved."):
            TEXT("A legitimate continuation remains. Recovery and the surrounding World can continue."));
    }
    return true;
}
