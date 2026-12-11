#include "Interaction/OGInteractionExecutionRequirements.h"
#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "GameFramework/Actor.h"
#include "Characters/OGCharacterConstitution.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"

bool FOGInteractionRoleRequirement::Validate(FString& Error) const
{
    if (Role.IsNone() || (!BodyPlanId.IsEmpty() && !BodyPlanId.IsValid()) ||
        !FOGStrategicRuleExecution::ValidatePredicate(ConditionJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("An interaction requirement needs its exact role and canonical predicate."); return false; }
    TSet<FOGContentId> Parts;
    for (const auto& Part:RequiredParts)
    {
        if (!Part.IsValid() || Parts.Contains(Part))
        { Error=TEXT("Physical role requirements contain an invalid or repeated anatomical part."); return false; }
        Parts.Add(Part);
    }
    TSet<FName> Capabilities;
    for (const auto Capability:RequiredCapabilities)
    {
        if (Capability.IsNone() || Capabilities.Contains(Capability))
        { Error=TEXT("Physical role requirements contain an invalid or repeated capability."); return false; }
        Capabilities.Add(Capability);
    }
    for (const auto& Item:Equipment)
        if ((!Item.ItemDefinitionId.IsValid() && !Item.SlotId.IsValid()) ||
            (!Item.ItemDefinitionId.IsEmpty() && !Item.ItemDefinitionId.IsValid()) ||
            (!Item.SlotId.IsEmpty() && !Item.SlotId.IsValid()))
        { Error=TEXT("An equipment requirement must name its actual source item or equipment slot."); return false; }
    return true;
}

bool FOGSystemicInteractionRuntime::EvaluateActionRequirements(const FOGInteractionActionNode& Node,
    int64 Tick,bool& Satisfied,FString& Error,TSharedPtr<FJsonObject>* Evidence) const
{
    Satisfied=false;
    FOGStrategicRuleContext Context; Context.ActorId=RulerId; Context.SubjectId=RulerId;
    Context.LocationId=Entry.LocationId; Context.WorldTick=Tick; Context.PackageHost=BoundPackageHost;
    Context.Facts=MakeShared<FJsonObject>(); Context.Evidence=MakeShared<FJsonObject>();
    Context.Facts->SetStringField(TEXT("interaction_context"),Entry.Context.ToString());
    Context.Facts->SetStringField(TEXT("graph_id"),Graph.GraphId.ToString());
    Context.Facts->SetStringField(TEXT("node_id"),Node.NodeId.ToString());
    Context.Facts->SetStringField(TEXT("context_event_id"),Entry.ContextEventId.ToString());
    Context.Facts->SetStringField(TEXT("participant_count_exact"),LexToString(Participants.Num()));
    TSet<FName> AmbiguousRoles;
    for (const auto& Participant:Participants)
    {
        const auto Role=Participant.Binding.Role;
        if (Context.Bindings.Contains(Role)) { Context.Bindings.Remove(Role); AmbiguousRoles.Add(Role); }
        else if (!AmbiguousRoles.Contains(Role)) Context.Bindings.Add(Role,Participant.Binding.Character.EntityId);
    }
    bool Pass=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Node.ConditionJson,Context,Pass,Error)) return false;
    if (!Pass) { if (Evidence) *Evidence=Context.Evidence; return true; }
    for (const auto& Requirement:Node.PhysicalRequirements)
    {
        const auto* Participant=Participants.FindByPredicate([&](const auto& P){return P.Binding.Role==Requirement.Role;});
        if (!Participant || !Requirement.Validate(Error))
        { if (Error.IsEmpty()) Error=TEXT("A physical action requirement lost its independently bound role."); return false; }
        Context.SubjectId=Participant->Binding.Character.EntityId;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Requirement.ConditionJson,Context,Pass,Error)) return false;
        if (!Pass) { if (Evidence) *Evidence=Context.Evidence; return true; }
        if (Requirement.BodyPlanId.IsValid() || !Requirement.RequiredParts.IsEmpty())
        {
            FOGCommittedCharacterConstitution Body;
            const bool Read=Store.IsWriteTransactionActive()
                ? FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store,Participant->Binding.Character,BoundPackageHost,Body,Error,Tick)
                : FOGCharacterConstitutionQuery::ResolveCommitted(Store,Participant->Binding.Character,BoundPackageHost,Body,Error,Tick);
            if (!Read) return false;
            Pass=Body.bHasConstitution && (!Requirement.BodyPlanId.IsValid() || Requirement.BodyPlanId==Body.Projection.BodyPlanId);
            for (const auto& Part:Requirement.RequiredParts) Pass &= Body.Projection.PresentParts.Contains(Part);
            Context.Evidence->SetBoolField(TEXT("anatomy:")+Context.SubjectId.ToString(),Pass);
            if (!Pass) { if (Evidence) *Evidence=Context.Evidence; return true; }
        }
        for (const auto Capability:Requirement.RequiredCapabilities)
        {
            auto Predicate=MakeShared<FJsonObject>(); Predicate->SetStringField(TEXT("source"),TEXT("capability"));
            Predicate->SetStringField(TEXT("entity"),Context.SubjectId.ToString());
            Predicate->SetStringField(TEXT("id"),Capability.ToString()); Predicate->SetStringField(TEXT("op"),TEXT("gt"));
            Predicate->SetStringField(TEXT("value"),TEXT("0"));
            if (!FOGStrategicRuleExecution::Evaluate(Store,Predicate,Context,Pass,Error)) return false;
            if (!Pass) { if (Evidence) *Evidence=Context.Evidence; return true; }
        }
        if (!Requirement.Equipment.IsEmpty() || !Requirement.MovementContext.IsNone())
        {
            FOGFoundationCharacterPhysicalProjection Physical;
            if (!Characters.ProjectPhysicalState(Participant->Binding.Character,Physical,Error)) return false;
            if (!Requirement.MovementContext.IsNone() && (!Physical.bHasPresence || Physical.Presence.UpdatedWorldTick>Tick ||
                Physical.Presence.MovementContext!=Requirement.MovementContext))
            { if (Evidence) *Evidence=Context.Evidence; return true; }
            for (const auto& Required:Requirement.Equipment)
            {
                const auto* Equipped=Physical.Equipment.FindByPredicate([&](const auto& Item)
                { return (!Required.ItemDefinitionId.IsValid() || Item.Item.DefinitionId==Required.ItemDefinitionId) &&
                    (!Required.SlotId.IsValid() || Item.Binding.SlotId==Required.SlotId) && (Required.bAllowBroken || !Item.bBroken); });
                if (!Equipped) { if (Evidence) *Evidence=Context.Evidence; return true; }
                Context.Evidence->SetStringField(TEXT("equipment:")+Requirement.Role.ToString()+TEXT(":")+Required.SlotId.ToString(),
                    Equipped->Item.ItemId.ToString());
            }
        }
    }
    Satisfied=true; if (Evidence) *Evidence=Context.Evidence; return true;
}


bool FOGSystemicInteractionRuntime::ValidateActualParticipants(FString& Error) const
{
    if (!Entry.World.IsValid() || Graph.SourceContractHash.IsEmpty()) return true;
    for (const auto& Participant:Participants)
    {
        auto* Actor=Participant.Binding.Actor.Get();
        const auto* Binding=Actor?Actor->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
        FOGInteractionParticipant Current;
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->GetWorld()!=Entry.World.Get() || !Binding ||
            !Binding->BuildParticipant(Participant.Binding.Role,Current,Error) ||
            Current.Character.EntityId!=Participant.Binding.Character.EntityId ||
            Current.Character.ManifestationId!=Participant.Binding.Character.ManifestationId ||
            Current.Character.OwnerEntityId!=Participant.Binding.Character.OwnerEntityId ||
            Current.RigFamilyId!=Participant.Binding.RigFamilyId || Current.Actor!=Participant.Binding.Actor)
        { if (Error.IsEmpty()) Error=TEXT("An interaction role no longer owns its original actual native body."); return false; }
    }
    return true;
}
