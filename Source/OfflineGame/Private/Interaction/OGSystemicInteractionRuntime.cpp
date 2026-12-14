#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Combat/OGWorldPartyExecution.h"
#include "Combat/OGCombatVitalityService.h"
#include "Characters/OGCharacterVersionReceipts.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGIndividualAutonomyService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGStrategicRuleExecution.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Interaction/OGInteractionStagingVolume.h"
#include "Interaction/OGInteractionSupportWitness.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
    const FName PlayerRole(TEXT("player"));
    bool FailSystemicInteraction(FString& Error, const TCHAR* Message) { Error = Message; return false; }

    // A grammar pass rejects permissive-reader extensions (comments, trailing
    // commas, non-JSON numbers and trailing documents) before deserialization.
    struct FStrictInteractionJson
    {
        const FString& Text;
        int32 At = 0;
        void Space() { while (At < Text.Len() && (Text[At] == ' ' || Text[At] == '\t' || Text[At] == '\r' || Text[At] == '\n')) ++At; }
        bool Take(TCHAR C) { Space(); if (At < Text.Len() && Text[At] == C) { ++At; return true; } return false; }
        bool Digit() const { return At < Text.Len() && Text[At] >= '0' && Text[At] <= '9'; }
        bool String()
        {
            if (!Take('"')) return false;
            while (At < Text.Len())
            {
                const TCHAR C = Text[At++];
                if (C == '"') return true;
                if (C < 0x20) return false;
                if (C != '\\') continue;
                if (At >= Text.Len()) return false;
                const TCHAR Escape = Text[At++];
                if (Escape == 'u')
                {
                    for (int32 I = 0; I < 4; ++I)
                    {
                        if (At >= Text.Len()) return false;
                        const TCHAR H = Text[At++];
                        if (!((H >= '0' && H <= '9') || (H >= 'a' && H <= 'f') || (H >= 'A' && H <= 'F'))) return false;
                    }
                }
                else if (Escape != '"' && Escape != '\\' && Escape != '/' && Escape != 'b' && Escape != 'f' && Escape != 'n' && Escape != 'r' && Escape != 't') return false;
            }
            return false;
        }
        bool Value(int32 Depth = 0)
        {
            Space();
            if (At >= Text.Len() || Depth > 64) return false;
            if (Text[At] == '"') return String();
            if (Text[At] == '{' || Text[At] == '[')
            {
                if (Depth >= 64) return false;
                const bool bObject = Text[At++] == '{';
                const TCHAR End = bObject ? '}' : ']';
                if (Take(End)) return true;
                do
                {
                    if (bObject && (!String() || !Take(':'))) return false;
                    if (!Value(Depth + 1)) return false;
                    if (Take(End)) return true;
                } while (Take(','));
                return false;
            }
            for (const TCHAR* Literal : { TEXT("true"), TEXT("false"), TEXT("null") })
            {
                const int32 Length = FCString::Strlen(Literal);
                if (Text.Mid(At, Length) == Literal) { At += Length; return true; }
            }
            const int32 Start = At;
            if (Text[At] == '-') ++At;
            if (!Digit()) return false;
            if (Text[At] == '0') ++At;
            else while (Digit()) ++At;
            if (At < Text.Len() && Text[At] == '.')
            { ++At; if (!Digit()) return false; while (Digit()) ++At; }
            if (At < Text.Len() && (Text[At] == 'e' || Text[At] == 'E'))
            {
                ++At;
                if (At < Text.Len() && (Text[At] == '+' || Text[At] == '-')) ++At;
                if (!Digit()) return false;
                while (Digit()) ++At;
            }
            double Number = 0;
            return LexTryParseString(Number, *Text.Mid(Start, At - Start)) && FMath::IsFinite(Number);
        }
    };

    bool ReadStateJson(const FString& Json, TSharedPtr<FJsonObject>& Out, FString& Error, bool bPatch = false)
    {
        Out.Reset();
        if (Json.Len() > 8 * 1024 * 1024) return FailSystemicInteraction(Error, TEXT("Interaction JSON exceeds 8 Mi characters."));
        FStrictInteractionJson Grammar{Json};
        if (!Grammar.Value()) return FailSystemicInteraction(Error, TEXT("Interaction state requires strict JSON."));
        Grammar.Space();
        if (Grammar.At != Json.Len()) return FailSystemicInteraction(Error, TEXT("Interaction JSON has trailing data."));
        struct FScope { bool bObject = false; TSet<FString> Keys; };
        TArray<FScope> Stack;
        const auto Reader = TJsonReaderFactory<>::Create(Json);
        EJsonNotation N;
        while (Reader->ReadNext(N))
        {
            if (N == EJsonNotation::Error) return FailSystemicInteraction(Error, TEXT("Malformed interaction JSON."));
            const bool bEnd = N == EJsonNotation::ObjectEnd || N == EJsonNotation::ArrayEnd;
            if (!bEnd && !Stack.IsEmpty() && Stack.Last().bObject)
            {
                const FString Key = Reader->GetIdentifier();
                if (Stack.Last().Keys.Contains(Key)) return FailSystemicInteraction(Error, TEXT("Duplicate interaction JSON member."));
                Stack.Last().Keys.Add(Key);
                if (bPatch)
                {
                    FString Reserved = Key.ToLower();
                    Reserved.ReplaceInline(TEXT("_"), TEXT("")); Reserved.ReplaceInline(TEXT("-"), TEXT(""));
                    // Schema/authority protection, never a test of a character's
                    // permission or eligibility. These patches only express state.
                    for (const TCHAR* Name : { TEXT("eligible"), TEXT("eligibility"), TEXT("iseligible"), TEXT("beligible"),
                        TEXT("permission"), TEXT("permissions"), TEXT("consent"), TEXT("consentstate"),
                        TEXT("affection"), TEXT("affectionpoints"), TEXT("affectionthreshold"), TEXT("authorizedadult"),
                        TEXT("reward"), TEXT("rewards"), TEXT("currency"), TEXT("grants"),
                        TEXT("manifestationid"), TEXT("identityid"), TEXT("owningrulerid"), TEXT("ownerentityid"),
                        TEXT("versionid"), TEXT("activeversionid"), TEXT("grand"), TEXT("grandstate"),
                        TEXT("isgrand"), TEXT("bgrand"), TEXT("convergence"), TEXT("progressionstate") })
                        if (Reserved == Name) return FailSystemicInteraction(Error, TEXT("Interaction patch contains a reserved authority/access/reward field."));
                }
            }
            if (N == EJsonNotation::ObjectStart || N == EJsonNotation::ArrayStart)
            { FScope Scope; Scope.bObject = N == EJsonNotation::ObjectStart; Stack.Add(MoveTemp(Scope)); }
            else if (bEnd && !Stack.IsEmpty()) Stack.Pop();
        }
        if (!Stack.IsEmpty() || !Reader->GetErrorMessage().IsEmpty() ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out, FJsonSerializer::EFlags::StoreNumbersAsStrings) || !Out.IsValid())
            return FailSystemicInteraction(Error, TEXT("Interaction state must be a complete JSON object."));
        return true;
    }

    FString StateJson(const TSharedPtr<FJsonObject>& Object)
    {
        FString Json;
        FJsonSerializer::Serialize(Object.ToSharedRef(), TJsonWriterFactory<>::Create(&Json));
        return Json;
    }
    void MergeState(const TSharedPtr<FJsonObject>& Target, const TSharedPtr<FJsonObject>& Patch)
    {
        for (const auto& Pair : Patch->Values)
        {
            const TSharedPtr<FJsonObject>* Existing = nullptr;
            if (Pair.Value->Type == EJson::Object && Target->TryGetObjectField(Pair.Key, Existing))
                MergeState(*Existing, Pair.Value->AsObject());
            else Target->SetField(Pair.Key, Pair.Value);
        }
    }
    bool MergeStateJson(FString& Json, const FString& PatchJson, FString& Error)
    {
        TSharedPtr<FJsonObject> Current, Patch;
        if (!ReadStateJson(Json, Current, Error) || !ReadStateJson(PatchJson, Patch, Error, true)) return false;
        if (!Patch->Values.IsEmpty()) { MergeState(Current, Patch); Json = StateJson(Current); }
        return true;
    }
    const FOGInteractionParticipant* UniqueRole(const TArray<FOGInteractionParticipant>& Bindings, FName Role)
    {
        const FOGInteractionParticipant* Result = nullptr;
        if (Role.IsNone()) return nullptr;
        for (const auto& Binding : Bindings) if (Binding.Role == Role)
        { if (Result) return nullptr; Result = &Binding; }
        return Result;
    }
    bool ValidateSynchronizedSourceRoles(const FOGInteractionActionNode& Node,
        const TArray<FOGInteractionParticipantState>& Participants,FString& Error)
    {
        if (Node.SharedSceneAction.IsNone()) return true;
        TSet<FName> BoundRoles,SourceRoles;
        for (const auto& Participant:Participants)
        {
            if (!Node.RequiredRoles.Contains(Participant.Binding.Role)) continue;
            const FOGInteractionAnimationBinding* Binding=nullptr;
            if (!Node.ResolveAnimationBinding(Participant,Binding,Error)) return false;
            if (!Binding || Binding->SharedSceneRole.IsNone() ||
                BoundRoles.Contains(Participant.Binding.Role) || SourceRoles.Contains(Binding->SharedSceneRole) ||
                !Node.RolePlacements.ContainsByPredicate([&](const auto& Placement)
                    { return Placement.Role==Participant.Binding.Role; }))
                return FailSystemicInteraction(Error,TEXT("Synchronized action needs distinct compatible authored role tracks and placements."));
            BoundRoles.Add(Participant.Binding.Role);
            SourceRoles.Add(Binding->SharedSceneRole);
        }
        // Match the native synchronized-scene contract without requiring any
        // optional media to load before its presentation is chosen.
        return (BoundRoles.Num()>=2 && BoundRoles.Num()==Node.RequiredRoles.Num()) ||
            FailSystemicInteraction(Error,TEXT("Synchronized action is missing its authored participant roles."));
    }
    bool ValidatePatches(const FOGInteractionAuthoredConsequences& Consequences,
        const TArray<FOGInteractionParticipant>& Bindings, FString& Error)
    {
        TSharedPtr<FJsonObject> Object;
        for (const auto& Patch : Consequences.PresentationPatches)
        {
            const auto* Binding = UniqueRole(Bindings, Patch.Role);
            if (!Binding) return FailSystemicInteraction(Error, TEXT("Presentation patch role must bind exactly one canonical participant."));
            if (Patch.SelectedSkinId.IsSet() && !Patch.SelectedSkinId.GetValue().IsEmpty() && !Patch.SelectedSkinId.GetValue().IsValid())
                return FailSystemicInteraction(Error, TEXT("Presentation patch skin must be an authored content ID or an explicit empty selection."));
            if (!ReadStateJson(Patch.OutfitMergeJson, Object, Error, true) || !ReadStateJson(Patch.VariantMergeJson, Object, Error, true)) return false;
            for (const auto& Record : Consequences.Presentation)
                if (Record.ManifestationId == Binding->Character.EntityId)
                    return FailSystemicInteraction(Error, TEXT("Do not mix full presentation replacement and a sparse patch for the same participant."));
        }
        for (const auto& Patch : Consequences.AdultContextPatches)
        {
            if (!UniqueRole(Bindings, Patch.Role)) return FailSystemicInteraction(Error, TEXT("Context patch role must bind exactly one canonical participant."));
            if (Patch.CurrentProfileVariantId.IsSet() && !Patch.CurrentProfileVariantId.GetValue().IsEmpty() && !Patch.CurrentProfileVariantId.GetValue().IsValid())
                return FailSystemicInteraction(Error, TEXT("Context profile must be an authored content ID or an explicit empty selection."));
            if (!ReadStateJson(Patch.MutableContextMergeJson, Object, Error, true)) return false;
        }
        // Full record consequences remain source compatible and deliberately
        // retain their original explicit-replacement semantics.
        for (const auto& Record : Consequences.Presentation)
            if (!ReadStateJson(Record.OutfitStateJson, Object, Error) || !ReadStateJson(Record.PresentationVariantStateJson, Object, Error)) return false;
        for (const auto& Record : Consequences.Memories)
            if (!ReadStateJson(Record.StateJson, Object, Error)) return false;
        for (const auto& Record : Consequences.Knowledge)
            if (!ReadStateJson(TEXT("{\"value\":") + Record.ValueJson + TEXT("}"), Object, Error)) return false;
        return true;
    }
}

FOGSystemicInteractionRuntime::FOGSystemicInteractionRuntime(IOGWorldStore& InStore, const FOGEntityId& InRuler,
    FOGOptionalPackageHost* OptionalPackageHost)
    : Store(InStore), RulerId(InRuler), Characters(InStore), OptionalAssets(InStore, OptionalPackageHost), BoundPackageHost(OptionalPackageHost) {}
FOGSystemicInteractionRuntime::~FOGSystemicInteractionRuntime()
{
    if (bActive)
    {
        FString Ignored;
        if (!Suspend(FName(TEXT("runtime_teardown")),LastWorldTick,Ignored) && bActive)
        {
            UE_LOG(LogTemp,Error,TEXT("Interaction teardown could not retain suspension: %s"),*Ignored);
            RestoreGameplay(LastWorldTick,Ignored);
        }
    }
    ReleaseLiveSession();
}

const FOGInteractionActionNode* FOGSystemicInteractionRuntime::FindNode(FName Id) const
{
    return Graph.Nodes.FindByPredicate([Id](const auto& Node) { return Node.NodeId == Id; });
}

TArray<FName> FOGSystemicInteractionRuntime::GetAvailableActions() const
{
    TArray<FName> Result;
    if (!bActive) return Result;
    const FName Previous = CurrentNode.IsNone() ? LastCompletedNode : CurrentNode;
    if (Previous.IsNone()) Result.Add(Graph.StartNode);
    else if (const auto* Node = FindNode(Previous))
        for (const FName Next : Node->NextNodes) Result.AddUnique(Next);
    Result.RemoveAll([&](FName Id)
    {
        const auto* Node=FindNode(Id); bool Available=false; FString Error;
        return !Node || !EvaluateActionRequirements(*Node,LastWorldTick,Available,Error) || !Available;
    });
    return Result;
}

bool FOGSystemicInteractionRuntime::Enter(const FOGInteractionEntry& Request,
    const FOGInteractionActionGraph& Definition, int64 Tick, FString& Error)
{
    if (bActive || bStagingNativePresentation) return FailSystemicInteraction(Error, TEXT("An interaction is already active."));
    if (bCommittingEvent || Store.IsWriteTransactionActive())
        return FailSystemicInteraction(Error, TEXT("Interaction entry requires its own canonical transaction."));
    if (!RulerId.IsValid() || Tick < 0 || !Definition.GraphId.IsValid() || Request.Participants.IsEmpty())
        return FailSystemicInteraction(Error, TEXT("A canonical Ruler, clock, graph and participants are required."));
    if (!ValidateCombatAvailability(Request,Error)) return false;
    TGuardValue<bool> NativeStaging(bStagingNativePresentation,true);
    TSet<FOGEntityId> Entities;
    TSet<AActor*> Actors;
    int32 PlayerCount = 0;
    TSet<FName> Roles;
    for (const auto& Participant : Request.Participants)
    {
        if (!Participant.Character.EntityId.IsValid() || Participant.Role.IsNone() || Entities.Contains(Participant.Character.EntityId))
            return FailSystemicInteraction(Error, TEXT("Each participant requires a unique persistent entity and bound role."));
        Entities.Add(Participant.Character.EntityId); Roles.Add(Participant.Role);
        if (Participant.Role == PlayerRole)
        {
            ++PlayerCount;
            if (Participant.Character.EntityId != RulerId)
                return FailSystemicInteraction(Error, TEXT("The physical player role belongs to the canonical Ruler."));
        }
        else if (Participant.Character.EntityId == RulerId)
            return FailSystemicInteraction(Error, TEXT("The canonical Ruler must occupy the player role."));
        if (auto* Actor = Participant.Actor.Get())
        {
            if (!Request.World.IsValid() || Actors.Contains(Actor) || Actor->GetWorld() != Request.World.Get())
                return FailSystemicInteraction(Error, TEXT("Embodied participant bindings must be distinct actors in the staging world."));
            Actors.Add(Actor);
        }
    }
    if (PlayerCount != 1) return FailSystemicInteraction(Error, TEXT("Exactly one canonical Ruler player-side participant is required."));
    TSet<FName> NodeIds;
    for (const auto& Node : Definition.Nodes)
    {
        if (Node.NodeId.IsNone() || NodeIds.Contains(Node.NodeId) || !Node.ActionId.IsValid() ||
            !FMath::IsFinite(Node.DurationSeconds) || Node.DurationSeconds <= 0)
            return FailSystemicInteraction(Error, TEXT("Graph nodes require unique IDs, action IDs and finite positive durations."));
        NodeIds.Add(Node.NodeId);
        if (!ValidatePatches(Node.Consequences, Request.Participants, Error)) return false;
        if (!FOGStrategicRuleExecution::ValidatePredicate(Node.ConditionJson,Error)) return false;
        TSet<FName> RequirementRoles;
        for (const auto& Requirement:Node.PhysicalRequirements)
        {
            if (!Requirement.Validate(Error) || !UniqueRole(Request.Participants,Requirement.Role) || RequirementRoles.Contains(Requirement.Role))
            { if (Error.IsEmpty()) Error=TEXT("Physical requirements must bind distinct actual participant roles."); return false; }
            RequirementRoles.Add(Requirement.Role);
        }
        TSet<FName> PlacedRoles;
        for (const auto& Placement : Node.RolePlacements)
        {
            if (!UniqueRole(Request.Participants, Placement.Role) || PlacedRoles.Contains(Placement.Role) ||
                Placement.RelativeToAnchor.ContainsNaN() || !Placement.RelativeToAnchor.GetRotation().IsNormalized())
                return FailSystemicInteraction(Error, TEXT("Authored placements require unique individual roles and finite normalized transforms."));
            PlacedRoles.Add(Placement.Role);
        }
        for (FName Role : Node.RequiredRoles) if (!Roles.Contains(Role))
            return FailSystemicInteraction(Error, TEXT("A graph role has no bound participant."));
        if (!Node.ValidateNativePerformance(Roles,false,Error)) return false;
        for (const auto& Constraint : Node.Constraints)
            if (!Roles.Contains(Constraint.ParticipantRole) ||
                (!Constraint.bEnvironment && !Roles.Contains(Constraint.TargetRole)) ||
                !Constraint.TargetOffset.IsFinite() ||
                (Constraint.IsNative() && (!UniqueRole(Request.Participants,Constraint.ParticipantRole) ||
                    (!Constraint.bEnvironment && !UniqueRole(Request.Participants,Constraint.TargetRole)))))
                return FailSystemicInteraction(Error, TEXT("Constraints require exact bound roles and finite target offsets."));
        for (const auto& Face:Node.FaceLayers)
            if (!UniqueRole(Request.Participants,Face.ParticipantRole) ||
                (!Face.Gaze.IsEmpty() && !UniqueRole(Request.Participants,Face.LookAtRole)))
                return FailSystemicInteraction(Error,TEXT("A performed face or gaze must resolve to one exact participant."));
        if (Node.SharedSceneAction.IsNone() != Node.SharedSceneContext.IsNone())
            return FailSystemicInteraction(Error, TEXT("A shared scene requires both authored semantic action and context."));
        for (const auto& Binding : Node.AnimationBindings)
        {
            if (!Roles.Contains(Binding.Role))
                return FailSystemicInteraction(Error, TEXT("Animation bindings must reference an existing participant role."));
            if (!Binding.ValidateExpressionTracks(Node.DurationSeconds,Error)) return false;
        }
    }
    if (!NodeIds.Contains(Definition.StartNode)) return FailSystemicInteraction(Error, TEXT("Graph start node is missing."));
    for (const auto& Node : Definition.Nodes) for (FName Next : Node.NextNodes)
        if (!NodeIds.Contains(Next)) return FailSystemicInteraction(Error, TEXT("Graph transition references a missing node."));
    LastWorldTick = Tick;
    Entry = Request; Graph = Definition; SessionId = FOGEntityId::NewId();
    SessionFrontier={}; SessionJournalSequence=-1; ActionOccurrence=0;
    CurrentNode = NAME_None; LastCompletedNode = NAME_None;
    Elapsed = 0; Pacing = 1; bCompletionRefreshPending = false; LastPresentationError.Reset(); Sequence.Reset(); Participants.Reset(); Restore.Reset();
    for (const auto& Binding : Entry.Participants)
    {
        FOGInteractionParticipantState State; State.Binding = Binding;
        Participants.Add(MoveTemp(State));
    }
    if (!RefreshCharacters(Error) || !ValidateActualParticipants(Error)) { Participants.Reset(); return false; }
    if (Entry.World.IsValid() && !Graph.SourceContractHash.IsEmpty())
        for (auto& Participant:Participants)
        {
            if (!Participant.Character.bHasManifestation) continue;
            bool Found=false;
            if (!FOGCombatVitalityService::TryReadCurrentLife(Store,Participant.Binding.Character.EntityId,
                Found,Participant.AdmittedLife,Error) || !Found)
            { if (Error.IsEmpty()) Error=TEXT("A participant lost its current life witness."); Participants.Reset(); return false; }
        }
    const bool Recovering=PendingRecovery.IsValid();
    if (Recovering && !RestoreSavedCursor(PendingRecovery,Error)) { Participants.Reset(); return false; }
    const auto* Start=FindNode(Recovering?CurrentNode:Graph.StartNode);
    bool Available=false;
    if ((!Recovering && !Start) || (Start && (!EvaluateActionRequirements(*Start,Tick,Available,Error) || !Available ||
        !ValidateSynchronizedSourceRoles(*Start,Participants,Error))) || !SolveStaging(Entry.PreferredLocation,Start,Error))
    { if (Error.IsEmpty()) Error=TEXT("This action's physical requirements are not currently satisfied."); Participants.Reset(); return false; }
    if (Start && !PrepareOriginalPerformance(*Start,Error))
    { Participants.Reset(); return false; }
    if (!ClaimLiveSession(Error)) { Participants.Reset(); return false; }
    // Admission/resumption and role claims precede native control changes.
    if (!CommitEvent(Recovering?FName(TEXT("interaction.resumed")):FName(TEXT("interaction.entered")),Entry.Context,Tick,nullptr,Error))
    { ReleaseLiveSession(); Participants.Reset(); return false; }
    // A committed entry may itself cause an encounter through ordinary World
    // event consumers. Do not stage bodies after that canonical takeover.
    bActive=true;
    // Admission has reached a committed boundary. Let any newly committed
    // battle claim its handoff before touching movement or input.
    bStagingNativePresentation=false;
    bool HandedOff=false;
    if (!ReconcileCurrentCombat(Tick,HandedOff,Error)) return false;
    if (HandedOff) { Error=TEXT("Interaction admission was suspended by its participant's committed combat encounter."); return false; }
    TArray<FTransform> Before;
    if (!AcquireStagingControls(Error) || !PlaceStagingBodies(Before,false,Error))
    {
        FString Release;
        if (!IsHandingOffToCombat()) RollbackStagingBodies(Before);
        if (!Suspend(TEXT("native_staging_waits"),Tick,Release) && Error.IsEmpty()) Error=Release;
        if (Error.IsEmpty()) Error=TEXT("The interaction is waiting for its actual bodies.");
        return false;
    }
    if (auto* Controller = Entry.ReturnController.Get())
    {
        ReturnControllerPawn = Controller->GetPawn();
        ReturnViewTarget = Controller->GetViewTarget(); ReturnControlRotation = Controller->GetControlRotation();
        // SetIgnore* uses a counter; only undo the suppression owned here.
        Controller->SetIgnoreMoveInput(true); Controller->SetIgnoreLookInput(true);
        bMoveSuppressed = true; bLookSuppressed = true; bInputSuppressed = true;
    }
    SetPrivacyPresentation(Entry.bPrivacyPresentation);
    if (!ValidateStagingControls(Error) || (Start && !StartNode(Start->NodeId,Error,Recovering,true)))
    { FString Ignored; if (Recovering || IsHandingOffToCombat()) Suspend(TEXT("source_recovery_waits"),Tick,Ignored); else Exit(TEXT("entry_failed"),Tick,Ignored); return false; }
    return true;
}

bool FOGSystemicInteractionRuntime::RefreshCharacters(FString& Error)
{
    TArray<FOGFoundationCharacterProjection> Projections;
    for (const auto& Participant : Participants)
    {
        FOGFoundationCharacterProjection Projection;
        if (!Characters.Project(Participant.Binding.Character, Projection, Error)) return false;
        Projections.Add(MoveTemp(Projection));
    }
    for (int32 Index = 0; Index < Participants.Num(); ++Index)
    {
        Participants[Index].Character = MoveTemp(Projections[Index]);
        // Entry projection is read-only until staging and entry persistence succeed.
        // StartNode refreshes after activation before presentation takes ownership.
        if (Presentation && bActive) Presentation->ApplyCharacter(Participants[Index]);
    }
    return true;
}

bool FOGSystemicInteractionRuntime::SolveStaging(const FVector& Preferred, const FOGInteractionActionNode* Node, FString& Error, bool bPreferAuthoredAnchor)
{
    if (Preferred.ContainsNaN()) return FailSystemicInteraction(Error, TEXT("Staging position is not finite."));
    UWorld* World = Entry.World.Get();
    const FName AnchorTag = Node ? Node->EnvironmentAnchorTag : NAME_None;
    constexpr int32 StagingRings=4;
    constexpr double RingStep=350.0;
    struct FStagingFrame
    {
        FTransform Transform;
        TWeakObjectPtr<AActor> Actor;
        TSharedPtr<const FOGInteractionSupportWitness> Support;
    };
    const bool Supported=Node && Node->UsesSupportFrame();
    if (Supported && !World) return FailSystemicInteraction(Error,TEXT("This action requires an actual loaded support frame."));
    const bool NeedsEnvironment=Supported || (World && Node &&
        Node->Constraints.ContainsByPredicate([](const auto& C){return C.bEnvironment;}));
    const auto* Retained=Supported && Node->NodeId==CurrentNode && !Participants.IsEmpty()
        ? Participants[0].StagingSupport.Get():nullptr;
    TSet<FString> Sources;
    TArray<FStagingFrame> Anchors, Nearby;
    if (World)
    {
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            if (!It->ActorHasTag(FName(TEXT("OGInteractionAnchor"))) ||
                (!AnchorTag.IsNone() && !It->ActorHasTag(AnchorTag)) || !It->GetActorTransform().IsValid() ||
                It->IsActorBeingDestroyed() || Participants.ContainsByPredicate([&](const auto& P){return P.Binding.Actor.Get()==*It;}))
                continue;
            if (NeedsEnvironment && Node->Constraints.ContainsByPredicate([&](const auto& C)
                {return C.bEnvironment && !C.ResolveEnvironment(*It,AnchorTag);})) continue;
            if (Supported)
            {
                auto Support=FOGInteractionSupportWitness::Bind(*Node,Entry,**It);
                if (!Support || (Retained && (Retained->Identity!=Support->Identity ||
                    (!Retained->Component.IsExplicitlyNull() && Retained->Component!=Support->Component)))) continue;
                if (Sources.Contains(Support->Identity))
                    return FailSystemicInteraction(Error,TEXT("Two visible supports claim the same original physical frame."));
                Sources.Add(Support->Identity);
                Nearby.Add({Support->Frame,*It,Support});
            }
            else Nearby.Add({FTransform(It->GetActorQuat(), It->GetActorLocation()),*It,nullptr});
        }
        Nearby.Sort([Preferred](const auto& A,const auto& B)
        {
            const auto DA=FVector::DistSquared(A.Transform.GetLocation(),Preferred);
            const auto DB=FVector::DistSquared(B.Transform.GetLocation(),Preferred);
            return DA!=DB?DA<DB:A.Actor->GetPathName()<B.Actor->GetPathName();
        });
    }
    int32 PreferredCount=0;
    if (bPreferAuthoredAnchor && !AnchorTag.IsNone())
    {
        // Honor an authored nearby environment before a generic placement,
        // without expanding the established local search or requiring an
        // optional anchor to be loaded. Explicit user restaging is unchanged.
        while (PreferredCount<Nearby.Num() &&
            FVector::DistSquared(Nearby[PreferredCount].Transform.GetLocation(),Preferred)<=FMath::Square(StagingRings*RingStep))
            ++PreferredCount;
        if (PreferredCount>0) Anchors.Append(Nearby.GetData(), PreferredCount);
    }
    if (!NeedsEnvironment) Anchors.Add({FTransform(FQuat::Identity,Preferred),nullptr,nullptr});
    for (int32 Index = PreferredCount; Index < Nearby.Num(); ++Index) Anchors.Add(Nearby[Index]);
    if (World && !NeedsEnvironment)
    {
        // Bounded geometry search budget does not bound logical participant arity.
        for (int32 Ring = 1; Ring <= StagingRings; ++Ring) for (int32 Sector = 0; Sector < 8; ++Sector)
        {
            const double Angle = Sector * UE_DOUBLE_PI / 4.0;
            Anchors.Add({FTransform(FQuat::Identity,Preferred + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0) * (Ring * RingStep)),nullptr,nullptr});
        }
    }
    FComponentQueryParams Params;
    Params.TraceTag=TEXT("OGInteractionStaging");
    TArray<FOGInteractionStagingVolume> Bodies;
    Bodies.SetNum(Participants.Num());
    double LargestRadius=0.;
    for (int32 Index=0;Index<Participants.Num();++Index)
    {
        auto* Actor=Participants[Index].Binding.Actor.Get();
        if (!Actor) continue;
        if (!World || !Bodies[Index].Capture(*Actor,*World,Error)) return false;
        Params.AddIgnoredActor(Actor);
        LargestRadius=FMath::Max(LargestRadius,Bodies[Index].Radius);
    }
    const double Spacing = LargestRadius * 2.0 + 35.0;
    double AuthoredExtent = 0;
    if (Node) for (const auto& Placement : Node->RolePlacements)
        AuthoredExtent = FMath::Max(AuthoredExtent, Placement.RelativeToAnchor.GetTranslation().Size2D());
    const double CircleRadius = FMath::Max(AuthoredExtent + Spacing,
        FMath::Max(Spacing, Participants.Num() * Spacing / (2.0 * UE_DOUBLE_PI)));
    for (const auto& Candidate : Anchors)
    {
        const auto& Anchor=Candidate.Transform;
        TArray<FTransform> Placements;
        TArray<bool> Authored;
        TArray<double> SupportDeltas;
        bool bFits = true;
        double GroupLift = -TNumericLimits<double>::Max();
        for (int32 Index = 0; Index < Participants.Num(); ++Index)
        {
            const auto& Participant = Participants[Index];
            const double Angle = Index * 2.0 * UE_DOUBLE_PI / Participants.Num();
            const auto* Source = Node ? Node->RolePlacements.FindByPredicate([&Participant](const auto& Placement)
                { return Placement.Role == Participant.Binding.Role; }) : nullptr;
            FTransform Placement;
            if (Source) Placement = Source->RelativeToAnchor * Anchor;
            else
            {
                const FVector Position = Anchor.TransformPosition(FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0) * CircleRadius);
                FRotator Facing = (Anchor.GetLocation() - Position).Rotation(); Facing.Pitch = 0; Facing.Roll = 0;
                Placement = FTransform(Facing, Position);
            }
            // Source scale never resizes the current canonical body.
            Placement.SetScale3D(Participant.Binding.Actor.IsValid() ? Participant.Binding.Actor->GetActorScale3D() : FVector::OneVector);
            if (!Placement.IsValid()) { bFits = false; break; }
            double SupportDelta=0.;
            if (Candidate.Support && Source && !Participant.Binding.Actor.IsValid()) { bFits=false; break; }
            if (World && Participant.Binding.Actor.IsValid() && (!Candidate.Support || !Source))
            {
                if (!Bodies[Index].FitSupport(*World,Placement,Params,SupportDelta)) { bFits=false; break; }
                if (Source) GroupLift=FMath::Max(GroupLift,SupportDelta);
            }
            Placements.Add(Placement); Authored.Add(Source != nullptr); SupportDeltas.Add(SupportDelta);
        }
        if (!bFits) continue;
        if (GroupLift == -TNumericLimits<double>::Max()) GroupLift = 0;
        for (int32 Index = 0; Index < Participants.Num(); ++Index)
        {
            const auto& Participant = Participants[Index];
            FVector Position = Placements[Index].GetLocation();
            // One shared vertical correction retains every source-role offset,
            // including relative height. Observers retain independent floor fit.
            if (Authored[Index]) Position.Z += GroupLift;
            else Position.Z+=SupportDeltas[Index];
            Placements[Index].SetLocation(Position);
            if (World && Participant.Binding.Actor.IsValid() && !Bodies[Index].Clear(*World,Placements[Index],Params,false))
            { bFits=false; break; }
        }
        if (bFits)
        {
            for (int32 Index = 0; Index < Participants.Num(); ++Index)
            {
                Participants[Index].StagingTransform=Placements[Index];
                Participants[Index].StagingAnchor=Candidate.Actor;
                Participants[Index].StagingSupport=Candidate.Support;
            }
            return true;
        }
    }
    return FailSystemicInteraction(Error, TEXT("No collision-safe nearby staging solution found; ordinary gameplay is preserved."));
}

namespace
{
bool ValidateParticipantContinuity(IOGWorldStore& Store, const FOGInteractionParticipantState& Participant,
    int64 Tick, bool& Found, FOGCharacterManifestationRecord& Current, FString& Error)
{
    if (!Store.TryReadCharacterManifestation(Participant.Binding.Character.EntityId, Found, Current, Error)) return false;
    const FOGEntityId Entity=Participant.Binding.Character.EntityId;
    bool EntityFound=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Entity,EntityFound,Kind,State,Revision,Error)) return false;
    if (!EntityFound || Kind!=Participant.Character.EntityKind)
    {
        Error=TEXT("An admitted interaction participant no longer has the same canonical entity.");
        return false;
    }
    // Staging is presentation only. A real location change during
    // playback cannot witness a local action at the old location.
    if (Participant.Character.bHasPresence)
    {
        bool bPresent=false; FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(Entity,bPresent,Presence,Error)) return false;
        if (!bPresent || Presence.LocationId!=Participant.Character.Presence.LocationId ||
            Presence.UpdatedWorldTick>Tick)
        {
            Error=TEXT("An admitted interaction participant's canonical presence changed locations or is not effective yet.");
            return false;
        }
    }
    const auto& Admitted = Participant.Character.Manifestation;
    if (Found != (Kind==TEXT("character_manifestation")) ||
        Found != Participant.Character.bHasManifestation ||
        (Found && (!Current.IsLiveLifecycle() || Current.AcquisitionWorldTick<0 || Current.AcquisitionWorldTick>Tick ||
            Current.ManifestationId != Admitted.ManifestationId ||
            Current.OwningRulerId != Admitted.OwningRulerId || Current.IdentityId != Admitted.IdentityId ||
            Current.ActiveVersionId != Admitted.ActiveVersionId)))
    {
        Error = TEXT("An admitted interaction participant changed its canonical Manifestation or Version.");
        return false;
    }
    return !Found || FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Current,Tick,Error);
}
}

bool FOGSystemicInteractionRuntime::Restage(const FVector& Location, FString& Error)
{
    if (!bActive) return FailSystemicInteraction(Error, TEXT("No active interaction."));
    if (bStagingNativePresentation || bCommittingEvent || Store.IsWriteTransactionActive())
        return FailSystemicInteraction(Error, TEXT("Interaction restaging requires committed canonical state."));
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    // Do not move an old staged actor after its current canonical body has
    // left the interaction. Use the same proof as the completion boundary.
    for (const auto& Participant : Participants)
    {
        bool Found = false; FOGCharacterManifestationRecord Current;
        if (!ValidateParticipantContinuity(Store,Participant,LastWorldTick,Found,Current,Error)) return false;
    }
    const auto* Node = FindNode(CurrentNode);
    const auto Previous=Participants;
    if (!SolveStaging(Location, Node, Error, false)) return false;
    TArray<FTransform> Before;
    const auto Rebind=[&](FString& Why)
    {
        if (!Node || !Presentation || Entry.bPrivacyPresentation) return true;
        for (const auto& Constraint:Node->Constraints) Presentation->ApplyConstraint(Constraint,Participants);
        return Presentation->AdvanceActionPresentation(*Node,Participants,Elapsed,false,Why);
    };
    const bool Placed=PlaceStagingBodies(Before,false,Error);
    if (!Placed || (Node && !ValidatePerformedStaging(*Node,Error)) || !Rebind(Error) || !ValidateStagingControls(Error))
    {
        RollbackStagingBodies(Before);
        Participants=Previous;
        if (Placed && !IsHandingOffToCombat() && !Rebind(LastPresentationError) && LastPresentationError.IsEmpty())
            LastPresentationError=TEXT("The prior staging contacts could not be restored.");
        return false;
    }
    Entry.PreferredLocation = Location;
    return true;
}

bool FOGSystemicInteractionRuntime::SetSequence(const TArray<FName>& Requested, FString& Error)
{
    if (!bActive || bStagingNativePresentation) return FailSystemicInteraction(Error, TEXT("No settled active interaction."));
    FName Previous = CurrentNode.IsNone() ? LastCompletedNode : CurrentNode;
    for (FName Id : Requested)
    {
        if (!FindNode(Id)) return FailSystemicInteraction(Error, TEXT("Requested action is not in the current authored graph."));
        if (Previous.IsNone())
        {
            if (Id != Graph.StartNode) return FailSystemicInteraction(Error, TEXT("Sequence must begin at the graph start."));
        }
        else if (!FindNode(Previous)->NextNodes.Contains(Id))
            return FailSystemicInteraction(Error, TEXT("Requested contextual transition is absent from the graph."));
        Previous = Id;
    }
    const auto Before=Sequence;
    Sequence=Requested;
    if (CurrentNode.IsNone() && !Sequence.IsEmpty())
    {
        const auto Next=Sequence[0]; Sequence.RemoveAt(0);
        if (!StartNode(Next,Error)) { Sequence=Before; return false; }
        return true;
    }
    if (!CommitEvent(TEXT("interaction.sequence_changed"),TEXT("player_sequence"),LastWorldTick,nullptr,Error))
    { Sequence=Before; return false; }
    return true;
}

bool FOGSystemicInteractionRuntime::SelectAction(FName Id, FString& Error)
{
    if (!bActive || !CurrentNode.IsNone()) return FailSystemicInteraction(Error, TEXT("Finish or interrupt the current action before selecting another."));
    TArray<FName> Requested; Requested.Add(Id); return SetSequence(Requested, Error);
}

bool FOGSystemicInteractionRuntime::StartNode(FName Id,FString& Error,bool RestoreOccurrence,bool AdmittedPlacement)
{
    const auto* Node = FindNode(Id);
    if (!Node) return false;
    if (bStagingNativePresentation || bCommittingEvent || Store.IsWriteTransactionActive())
        return FailSystemicInteraction(Error, TEXT("Interaction transition requires committed canonical state."));
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    // Do not refresh away the last admitted body/location before checking
    // it. Authored committed consequences already refresh that baseline
    // explicitly; an unrelated move while the scene waits does not.
    for (const auto& Participant : Participants)
    {
        bool Found=false; FOGCharacterManifestationRecord Current;
        if (!ValidateParticipantContinuity(Store,Participant,LastWorldTick,Found,Current,Error)) return false;
    }
    bool Available=false;
    if (!ValidateActualParticipants(Error) || !RefreshCharacters(Error) ||
        !EvaluateActionRequirements(*Node,LastWorldTick,Available,Error) || !Available ||
        !ValidateSynchronizedSourceRoles(*Node,Participants,Error))
    { if (Error.IsEmpty()) Error=TEXT("This action's physical requirements are not currently satisfied."); return false; }
    const auto PreviousParticipants=Participants;
    if (!AdmittedPlacement && !SolveStaging(Entry.PreferredLocation,Node,Error)) return false;
    if (!RestoreOccurrence)
        for (auto& Participant:Participants)
        {
            Participant.OriginalMotion={}; Participant.bRetargetOriginal=false; Participant.VerifiedVersionTransition={};
        }
    if (!PrepareOriginalPerformance(*Node,Error))
    { Participants=PreviousParticipants; return false; }
    if (!RestoreOccurrence && ActionOccurrence==MAX_int64)
    { Participants=PreviousParticipants; return FailSystemicInteraction(Error,TEXT("Interaction action occurrence is exhausted.")); }
    const FName PreviousNode=CurrentNode; const double PreviousElapsed=Elapsed;
    const int64 PreviousOccurrence=ActionOccurrence;
    TArray<FTransform> Before;
    if (!ValidateStagingControls(Error) || (!AdmittedPlacement && !PlaceStagingBodies(Before,false,Error)))
    { RollbackStagingBodies(Before); Participants=PreviousParticipants; return false; }
    bCompletionRefreshPending=false; CurrentNode=Id;
    if (!RestoreOccurrence) { Elapsed=0; ++ActionOccurrence; }
    LastPresentationError.Reset();
    UpdatePresentation(*Node);
    // UpdatePresentation already restores the exact source phase. A resumed
    // action must not reacquire its channels or dispatch its first frame twice.
    const bool Ready=LastPresentationError.IsEmpty() && ValidateStagingControls(Error) &&
        ValidateActualParticipants(Error) && ValidatePerformedStaging(*Node,Error);
    if (!Ready || (!RestoreOccurrence && !CommitEvent(TEXT("interaction.action_started"),Id,LastWorldTick,nullptr,Error)))
    {
        if (!LastPresentationError.IsEmpty()) Error=LastPresentationError;
        StopActionPresentation();
        RollbackStagingBodies(Before);
        Participants=PreviousParticipants; CurrentNode=PreviousNode; Elapsed=PreviousElapsed; ActionOccurrence=PreviousOccurrence; return false;
    }
    return true;
}

bool FOGSystemicInteractionRuntime::SetPacing(double Rate, FString& Error)
{
    if (!bActive || bStagingNativePresentation || !FMath::IsFinite(Rate) || Rate < 0) return FailSystemicInteraction(Error, TEXT("Pacing must be finite and nonnegative for a settled interaction."));
    const double Previous=Pacing; Pacing=Rate;
    if (!CommitEvent(TEXT("interaction.pacing_changed"),TEXT("player_pacing"),LastWorldTick,nullptr,Error))
    { Pacing=Previous; return false; }
    for (const auto& Pair : PlayedMontages)
        if (auto* Anim=Pair.Value.Animation.Get())
            if (auto* Montage=Pair.Value.Montage.Get())
                if (const auto* Instance=Anim->GetActiveInstanceForMontage(Montage);
                    Instance && Instance->GetInstanceID()==Pair.Value.InstanceId)
                    Anim->Montage_SetPlayRate(Montage,static_cast<float>(FMath::Min(Rate,static_cast<double>(MAX_flt))));
    return true;
}

bool FOGSystemicInteractionRuntime::Advance(double Delta, int64 Tick, FString& Error)
{
    if (!bActive) return true;
    if (bStagingNativePresentation || bCommittingEvent || Store.IsWriteTransactionActive())
        return FailSystemicInteraction(Error, TEXT("Interaction advancement requires committed canonical state."));
    if (!FMath::IsFinite(Delta) || Delta < 0 || Tick < 0 || Tick < LastWorldTick) return FailSystemicInteraction(Error, TEXT("Invalid frame duration or backward canonical tick."));
    LastWorldTick = Tick;
    bool HandedOff=false;
    if (!ReconcileCurrentCombat(Tick,HandedOff,Error)) return false;
    if (HandedOff) return true;
    if (!LastPresentationError.IsEmpty()) { Error=LastPresentationError; return false; }
    if (!ValidateActualParticipants(Error)) return false;
    for (const auto& Saved : Restore)
        if (!Saved.Actor.IsValid()) return Suspend(FName(TEXT("participant_unloaded")), Tick, Error);
    if (!ValidateStagingControls(Error)) return false;
    if (bCompletionRefreshPending)
    {
        if (!RefreshCharacters(Error)) return false;
        bCompletionRefreshPending = false;
    }
    if (CurrentNode.IsNone() && !Sequence.IsEmpty())
    {
        const auto Next=Sequence[0]; Sequence.RemoveAt(0);
        if (!StartNode(Next,Error)) { Sequence.Insert(Next,0); return false; }
        // This call recovers a previously failed transition only; its frame
        // duration must not be charged to a newly started action.
        return true;
    }
    if (const auto* ActiveNode = FindNode(CurrentNode)) UpdateSignificance(*ActiveNode);
    if (CurrentNode.IsNone()) return true;
    const auto* Node = FindNode(CurrentNode);
    if (!Node) return FailSystemicInteraction(Error, TEXT("Current action no longer exists."));
    for (const auto& Participant:Participants)
    {
        bool Found=false; FOGCharacterManifestationRecord Current;
        if (!ValidateParticipantContinuity(Store,Participant,Tick,Found,Current,Error)) return false;
    }
    bool Available=false;
    if (!EvaluateActionRequirements(*Node,Tick,Available,Error) || !Available)
    { if (Error.IsEmpty()) Error=TEXT("An action participant's authored physical/context requirements changed."); return false; }
    if (!FollowSupportFrame(*Node,Error) || !ValidatePerformedStaging(*Node,Error)) return false;
    const double Progress = Delta * Pacing;
    if (!FMath::IsFinite(Progress)) return FailSystemicInteraction(Error, TEXT("Pacing duration overflow."));
    // At most one completion per call. Surplus duration is discarded; the host
    // continues advancing world time independently of action pacing/progress.
    const double NextElapsed=FMath::Min(Node->DurationSeconds,Elapsed+Progress);
    if (Presentation)
    {
        TGuardValue<bool> Stage(bStagingNativePresentation,true);
        if (!Presentation->AdvanceActionPresentation(*Node,Participants,NextElapsed,Entry.bPrivacyPresentation,Error) ||
            !ValidateStagingControls(Error) || !ValidatePerformedStaging(*Node,Error)) return false;
    }
    Elapsed=NextElapsed;
    if (Elapsed < Node->DurationSeconds || Pacing==0) return true;
    if (!CommitEvent(FName(TEXT("interaction.action_completed")), Node->NodeId, Tick, &Node->Consequences, Error)) return false;
    LastCompletedNode = CurrentNode; CurrentNode = NAME_None; Elapsed = 0;
    for (auto& Participant:Participants)
    { Participant.OriginalMotion={}; Participant.bRetargetOriginal=false; Participant.VerifiedVersionTransition={}; }
    bCompletionRefreshPending = true;
    StopActionPresentation();
    if (!RefreshCharacters(Error)) return false;
    bCompletionRefreshPending = false;
    if (!Sequence.IsEmpty())
    {
        const FName Next = Sequence[0]; Sequence.RemoveAt(0);
        if (!StartNode(Next,Error)) { Sequence.Insert(Next,0); return false; }
    }
    return true;
}

bool FOGSystemicInteractionRuntime::LoadOptional(const FOGOptionalAssetReference& Reference, UObject*& Asset, FString& Reason)
{
    Asset = nullptr;
    if (!Reference.AssetPath.IsValid()) { Reason = TEXT("Optional presentation reference absent."); return false; }
    const FString Key = Reference.PackageId.ToString() + TEXT("|") + Reference.AssetPath.ToString();
    if (const auto* Existing = SessionAssets.Find(Key); Existing && Existing->IsValid())
    {
        UObject* Cached=Existing->Get();
        if (!OptionalAssets.ValidateResident(Reference,Cached,Reason)) return false;
        Asset=Cached;
        return true;
    }
    if (!OptionalAssets.ActivateAndLoad(Reference, Asset, Reason)) return false;
    SessionAssets.Add(Key, Asset);
    return true;
}

void FOGSystemicInteractionRuntime::StopActionPresentation()
{
    TGuardValue<bool> NativeStaging(bStagingNativePresentation,true);
    for (const auto& Pair : PlayedMontages)
        if (auto* Anim=Pair.Value.Animation.Get())
            if (auto* Montage=Pair.Value.Montage.Get())
                if (const auto* Instance=Anim->GetActiveInstanceForMontage(Montage);
                    Instance && Instance->GetInstanceID()==Pair.Value.InstanceId)
                    Anim->Montage_Stop(0.1f,Montage);
    PlayedMontages.Reset();
    // Never let a previous scene continue into a different authored action
    // (including a privacy-masked or non-scene node).
    if (Presentation) { Presentation->StopSharedScene(); Presentation->EndAction(); }
    for (auto& Participant : Participants)
    {
        Participant.bHasOptionalPresentation = false;
        Participant.bActionRelevant = false;
        if (Presentation && bActive)
            Presentation->SetSignificance(Participant.Binding.Character.EntityId, false, Participant.bCameraRelevant);
    }
}

void FOGSystemicInteractionRuntime::UpdatePresentation(const FOGInteractionActionNode& Node)
{
    TGuardValue<bool> NativeStaging(bStagingNativePresentation,true);
    StopActionPresentation();
    // Apply the original multi-actor action as a single synchronized native
    // scene. The presentation bridge verifies all compatible source roles,
    // approved clips and active actor rigs BEFORE any participant plays.
    const bool bSharedSceneStarted = Presentation &&
        !Entry.bPrivacyPresentation &&
        !Node.SharedSceneAction.IsNone() &&
        !Node.SharedSceneContext.IsNone() &&
        Presentation->PlaySharedScene(Node, Participants);
    for (auto& Participant : Participants)
    {
        Participant.bAnimationCompatible = false; Participant.bHasOptionalPresentation = false; Participant.PresentationReason.Reset();
        const FOGInteractionAnimationBinding* Binding=nullptr;
        if (!Node.ResolveAnimationBinding(Participant,Binding,Participant.PresentationReason)) continue;
        if (!Binding) { Participant.PresentationReason = TEXT("No compatible optional rig binding; current character state retained."); continue; }
        Participant.bAnimationCompatible = true;
        if (Entry.bPrivacyPresentation) { Participant.PresentationReason = TEXT("Privacy framing uses the same logical action and consequences."); continue; }
        // A declared shared scene is atomic: never fall back to a solo clip
        // for one participant when another role/rig failed to preflight.
        const bool bSceneRole = !Node.SharedSceneAction.IsNone();
        const bool bNativePlayed = bSceneRole ? bSharedSceneStarted :
            (Presentation && !Binding->SharedGameplayAction.IsNone() &&
             !Binding->SharedGameplayContext.IsNone() &&
             Presentation->PlaySharedAction(Participant.Binding.Character.EntityId,
                 Binding->SharedGameplayAction, Binding->SharedGameplayContext));
        if (bNativePlayed) Participant.bHasOptionalPresentation = true;
        // Never play only one participant of a failed synchronized scene.
        // Standalone source clips and existing optional-asset behavior remain
        // available when this node does not request an authored scene.
        UObject* Animation = nullptr;
        if (!bSceneRole && !bNativePlayed &&
            LoadOptional(Binding->Animation, Animation, Participant.PresentationReason))
        {
            if (auto* Character = Cast<ACharacter>(Participant.Binding.Actor.Get()))
            {
                auto* Mesh = Character->GetMesh();
                if (auto* Montage = Cast<UAnimMontage>(Animation))
                {
                    if (Mesh && Mesh->GetAnimInstance() && Mesh->GetSkeletalMeshAsset() && Montage->GetSkeleton() == Mesh->GetSkeletalMeshAsset()->GetSkeleton())
                    {
                        const float MontageRate = static_cast<float>(FMath::Min(Pacing, static_cast<double>(MAX_flt)));
                        if (Mesh->GetAnimInstance()->Montage_Play(Montage, FMath::Max(0.01f, MontageRate)) > 0)
                        {
                            Mesh->GetAnimInstance()->Montage_SetPlayRate(Montage, MontageRate);
                            if (const auto* Instance=Mesh->GetAnimInstance()->GetActiveInstanceForMontage(Montage))
                            {
                                FMontagePlayback Owned; Owned.Animation=Mesh->GetAnimInstance();
                                Owned.Montage=Montage; Owned.InstanceId=Instance->GetInstanceID();
                                PlayedMontages.Add(Participant.Binding.Actor,Owned);
                            }
                            Participant.bHasOptionalPresentation = true;
                        }
                    }
                }
                // Sequences are handed to the character's ordinary animation bridge
                // rather than replacing its AnimInstance or its current body.
            }
            if (Presentation) Presentation->ApplyAnimation(Participant.Binding.Character.EntityId, Animation);
        }
        UObject* Expression = nullptr; UObject* Reaction = nullptr; FString Ignored;
        LoadOptional(Binding->Expression, Expression, Ignored);
        LoadOptional(Binding->Reaction, Reaction, Ignored);
        if (Presentation) Presentation->ApplyReaction(Participant.Binding.Character.EntityId, Expression, Reaction);
    }
    UpdateSignificance(Node);
    if (Presentation && !Entry.bPrivacyPresentation) for (const auto& Constraint : Node.Constraints) Presentation->ApplyConstraint(Constraint, Participants);
    LastPresentationError.Reset();
    if (Presentation && !Presentation->AdvanceActionPresentation(Node,Participants,Elapsed,Entry.bPrivacyPresentation,LastPresentationError) &&
        LastPresentationError.IsEmpty())
        LastPresentationError=TEXT("The action's required native presentation is unavailable.");
}

void FOGSystemicInteractionRuntime::UpdateSignificance(const FOGInteractionActionNode& Node)
{
    for (auto& Participant : Participants)
    {
        Participant.bActionRelevant = Participant.Binding.Role == PlayerRole || Node.RequiredRoles.Contains(Participant.Binding.Role);
        Participant.bCameraRelevant = false;
        if (auto* Controller = Entry.ReturnController.Get()) if (auto* Actor = Participant.Binding.Actor.Get())
        {
            FVector CameraLocation; FRotator CameraRotation; Controller->GetPlayerViewPoint(CameraLocation, CameraRotation);
            const FVector Direction = (Actor->GetActorLocation() - CameraLocation).GetSafeNormal();
            Participant.bCameraRelevant = FVector::DotProduct(Direction, CameraRotation.Vector()) > 0.4f;
        }
        if (Presentation) Presentation->SetSignificance(Participant.Binding.Character.EntityId,
            Participant.bActionRelevant, Participant.bCameraRelevant);
    }
}

bool FOGSystemicInteractionRuntime::SetCamera(const FTransform& Transform,FString& Error,TOptional<float> FieldOfView)
{
    if (FieldOfView.IsSet() && (!FMath::IsFinite(FieldOfView.GetValue()) || FieldOfView.GetValue()<=0 || FieldOfView.GetValue()>=179))
        return FailSystemicInteraction(Error,TEXT("Interaction camera requires a finite native lens."));
    if (!bActive || !Entry.World.IsValid() || !Entry.ReturnController.IsValid() || !Transform.IsValid())
        return FailSystemicInteraction(Error, TEXT("Camera requires an active embodied interaction and finite transform."));
    auto* Controller=Entry.ReturnController.Get();
    const auto OriginalSession=SessionId;
    const TWeakObjectPtr<AActor> ExpectedView=CameraActor.IsValid()?CameraActor:ReturnViewTarget;
    const auto StillOwnsView=[&]()
    {
        return bActive && SessionId==OriginalSession && Entry.ReturnController.Get()==Controller && IsValid(Controller) &&
            Controller->GetPawn()==ReturnControllerPawn.Get() && Controller->GetViewTarget()==ExpectedView.Get();
    };
    if (!StillOwnsView())
        return FailSystemicInteraction(Error, TEXT("Another current World view owns the interaction camera."));
    AActor* Camera=CameraActor.Get();
    const bool bNewCamera=!IsValid(Camera);
    if (!CameraActor.IsValid())
    {
        Camera=Entry.World->SpawnActor<ACameraActor>(Transform.GetLocation(), Transform.Rotator());
        if (!Camera) return FailSystemicInteraction(Error, TEXT("Unable to create interaction camera."));
    }
    if (!StillOwnsView() || !Camera->SetActorTransform(Transform) || !StillOwnsView())
    {
        if (bNewCamera && IsValid(Camera)) Camera->Destroy();
        return FailSystemicInteraction(Error,TEXT("The World view changed before the interaction camera was placed."));
    }
    CameraActor=Camera;
    if (FieldOfView.IsSet())
        if (auto* Native=Cast<ACameraActor>(CameraActor.Get());Native && Native->GetCameraComponent())
            Native->GetCameraComponent()->SetFieldOfView(FieldOfView.GetValue());
    Controller->SetViewTarget(CameraActor.Get());
    if (const auto* Node = FindNode(CurrentNode)) UpdateSignificance(*Node);
    return true;
}

void FOGSystemicInteractionRuntime::SetPrivacyPresentation(bool Privacy)
{
    if (bStagingNativePresentation || bCommittingEvent || IsHandingOffToCombat()) return;
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    const bool Changed=Privacy!=Entry.bPrivacyPresentation;
    Entry.bPrivacyPresentation = Privacy;
    const auto* Node=bActive && Changed?FindNode(CurrentNode):nullptr;
    if (Node)
    {
        LastPresentationError.Reset();
        // Do not unmask even for one callback while the original is absent.
        if (!Privacy && (!ValidateStagingControls(LastPresentationError) ||
            !PrepareOriginalPerformance(*Node,LastPresentationError)))
        {
            Entry.bPrivacyPresentation=true;
            if (LastPresentationError.IsEmpty()) LastPresentationError=TEXT("The original presentation could not be resumed.");
            return;
        }
    }
    // Mask only presentation. Runtime state, participant binding and consequences
    // are untouched, even when optional assets are missing.
    for (auto& Saved : Restore) if (auto* Actor = Saved.Actor.Get())
    {
        if (Privacy && !Actor->IsHidden())
        {
            Saved.bOwnsPrivacyMask=true;
            Actor->SetActorHiddenInGame(true);
        }
        else if (!Privacy && Saved.bOwnsPrivacyMask)
        {
            Saved.bOwnsPrivacyMask=false;
            if (Actor->IsHidden()) Actor->SetActorHiddenInGame(Saved.bHidden);
        }
    }
    if (Presentation) Presentation->SetPrivacy(Privacy);
    // Enter/Resume applies the mask before StartNode, which owns the only
    // playback start for this occurrence.
    if (Node) UpdatePresentation(*Node);
}

bool FOGSystemicInteractionRuntime::ApplyStatePatches(const FOGInteractionAuthoredConsequences& Consequences,
    int64 Tick, FString& Error)
{
    // Called only inside CommitEvent's transaction. Never derive a replacement
    // from Participants[].Character, which is a presentation cache.
    auto Resolve = [&](FName Role, FOGEntityId& Entity, FName& Kind, FString& Json, bool& bManifestation)
    {
        const auto* Binding = UniqueRole(Entry.Participants, Role);
        if (!Binding) return FailSystemicInteraction(Error, TEXT("State patch role is missing or ambiguous."));
        Entity = Binding->Character.EntityId;
        bool Found = false; int64 Revision = 0;
        if (!Store.TryReadEntity(Entity, Found, Kind, Json, Revision, Error)) return false;
        if (!Found) return FailSystemicInteraction(Error, TEXT("State patch participant no longer exists canonically."));
        FOGCharacterManifestationRecord Current;
        if (!Store.TryReadCharacterManifestation(Entity, bManifestation, Current, Error)) return false;
        const auto& Context = Binding->Character;
        if (Context.ManifestationId.IsValid() && (Context.ManifestationId != Entity || !bManifestation))
            return FailSystemicInteraction(Error, TEXT("State patch canonical Manifestation binding changed."));
        if (Context.OwnerEntityId.IsValid() && Context.OwnerEntityId !=
            (bManifestation ? Current.OwningRulerId : Entity))
            return FailSystemicInteraction(Error, TEXT("State patch canonical ownership changed; rebind the participant."));
        return true;
    };
    for (const auto& Patch : Consequences.PresentationPatches)
    {
        FOGEntityId Entity; FName Kind; FString EntityJson; bool bManifestation = false;
        if (!Resolve(Patch.Role, Entity, Kind, EntityJson, bManifestation)) return false;
        FOGManifestationPresentationStateRecord Record;
        Record.ManifestationId = Entity;
        TSharedPtr<FJsonObject> EntityState, PresentationState;
        if (bManifestation)
        {
            bool Found = false;
            if (!Store.TryReadManifestationPresentationState(Entity, Found, Record, Error)) return false;
            Record.ManifestationId = Entity;
        }
        else
        {
            if (!ReadStateJson(EntityJson, EntityState, Error)) return false;
            const auto* Value = EntityState->Values.Find(TEXT("foundation_presentation"));
            if (Value)
            {
                if ((*Value)->Type != EJson::Object) return FailSystemicInteraction(Error, TEXT("NPC foundation presentation must be an object."));
                PresentationState = (*Value)->AsObject();
            }
            else PresentationState = MakeShared<FJsonObject>();
            auto ReadString = [&](const TCHAR* Key, FString& Out)
            {
                if (!PresentationState->HasField(Key)) return true;
                const auto* Field = PresentationState->Values.Find(Key);
                return ((*Field)->Type == EJson::String && PresentationState->TryGetStringField(Key, Out)) ||
                    FailSystemicInteraction(Error, TEXT("NPC foundation presentation fields must retain their canonical string types."));
            };
            FString Skin, WorldTick;
            if (!ReadString(TEXT("skin_id"), Skin) || !ReadString(TEXT("outfit_state_json"), Record.OutfitStateJson) ||
                !ReadString(TEXT("variant_state_json"), Record.PresentationVariantStateJson) ||
                !ReadString(TEXT("updated_world_tick"), WorldTick)) return false;
            Record.SelectedSkinId = FOGContentId(Skin);
            if (!WorldTick.IsEmpty() && (!LexTryParseString(Record.UpdatedWorldTick, *WorldTick) ||
                Record.UpdatedWorldTick < 0 || LexToString(Record.UpdatedWorldTick) != WorldTick))
                return FailSystemicInteraction(Error, TEXT("NPC presentation has an invalid canonical tick."));
        }
        if (Record.UpdatedWorldTick > Tick) return FailSystemicInteraction(Error, TEXT("Presentation patch cannot backdate newer canonical state."));
        if (!Record.SelectedSkinId.IsEmpty() && !Record.SelectedSkinId.IsValid())
            return FailSystemicInteraction(Error, TEXT("Canonical presentation skin is invalid; preserving state."));
        if (!MergeStateJson(Record.OutfitStateJson, Patch.OutfitMergeJson, Error) ||
            !MergeStateJson(Record.PresentationVariantStateJson, Patch.VariantMergeJson, Error)) return false;
        if (Patch.SelectedSkinId.IsSet()) Record.SelectedSkinId = Patch.SelectedSkinId.GetValue();
        Record.UpdatedWorldTick = Tick;
        if (bManifestation)
        {
            if (!Store.UpsertManifestationPresentationState(Record, Error)) return false;
        }
        else
        {
            // Preserve unknown presentation metadata and every entity sibling.
            PresentationState->SetStringField(TEXT("skin_id"), Record.SelectedSkinId.ToString());
            PresentationState->SetStringField(TEXT("outfit_state_json"), Record.OutfitStateJson);
            PresentationState->SetStringField(TEXT("variant_state_json"), Record.PresentationVariantStateJson);
            PresentationState->SetStringField(TEXT("updated_world_tick"), LexToString(Tick));
            EntityState->SetObjectField(TEXT("foundation_presentation"), PresentationState);
            if (!Store.UpsertEntity(Entity, Kind, Tick, StateJson(EntityState), Error)) return false;
        }
    }
    for (const auto& Patch : Consequences.AdultContextPatches)
    {
        FOGEntityId Entity; FName Kind; FString Json; bool bManifestation = false;
        if (!Resolve(Patch.Role, Entity, Kind, Json, bManifestation)) return false;
        bool Found = false; FOGCharacterAdultRuntimeStateRecord Record;
        if (!Store.TryReadCharacterAdultRuntimeState(Entity, Found, Record, Error)) return false;
        if (Record.UpdatedWorldTick > Tick) return FailSystemicInteraction(Error, TEXT("Context patch cannot backdate newer canonical state."));
        if (!Record.CurrentProfileVariantId.IsEmpty() && !Record.CurrentProfileVariantId.IsValid())
            return FailSystemicInteraction(Error, TEXT("Canonical context profile is invalid; preserving state."));
        if (!MergeStateJson(Record.MutableContextStateJson, Patch.MutableContextMergeJson, Error)) return false;
        Record.CharacterEntityId = Entity; Record.UpdatedWorldTick = Tick;
        if (Patch.CurrentProfileVariantId.IsSet()) Record.CurrentProfileVariantId = Patch.CurrentProfileVariantId.GetValue();
        if (!Store.UpsertCharacterAdultRuntimeState(Record, Error)) return false;
    }
    return true;
}

bool FOGSystemicInteractionRuntime::CommitEvent(FName Type, FName Reason, int64 Tick,
    const FOGInteractionAuthoredConsequences* Consequences, FString& Error)
{
    if (bCommittingEvent || Store.IsWriteTransactionActive() || Tick<0 || Tick<LastWorldTick)
        return FailSystemicInteraction(Error, TEXT("An interaction event must own its canonical transaction and current World clock."));
    TGuardValue<bool> CommitGuard(bCommittingEvent, true);
    if (!Store.BeginTransaction(Error)) return false;
    auto Abort = [&]() { FString RollbackError; if (!Store.RollbackTransaction(RollbackError)) Error += TEXT("; rollback: ") + RollbackError; return false; };
    if (Consequences && !ValidatePatches(*Consequences, Entry.Participants, Error)) return Abort();
    const bool bEntering = Type == TEXT("interaction.entered");
    if (!ValidateSessionFrontier(bEntering,Error)) return Abort();
    if ((bEntering || Type==TEXT("interaction.resumed")) && !ValidateCombatAvailability(Entry,Error)) return Abort();
    TSharedPtr<FJsonObject> PhysicalEvidence;
    if (Consequences)
    {
        const auto* Node=FindNode(CurrentNode); bool Available=false;
        if (!Node || !ValidateStagingControls(Error) || !ValidatePerformedStaging(*Node,Error) ||
            !ValidateCombatAvailability(Entry,Error) ||
            !EvaluateActionRequirements(*Node,Tick,Available,Error,&PhysicalEvidence) || !Available)
        { if (Error.IsEmpty()) Error=TEXT("The actual completion no longer satisfies its authored physical requirements."); return Abort(); }
    }
    if (Consequences)
    {
        // A live staging session is not authority after save restoration or
        // removal of its entry. Prove the actual admission before effects.
        bool Found = false;
        FOGWorldEvent Admission;
        TSharedPtr<FJsonObject> AdmissionPayload;
        FString AdmittedSession, AdmittedGraph;
        if (!Store.TryReadWorldEvent(SessionId, Found, Admission, Error)) return Abort();
        if (!Found || Admission.EventId != SessionId || Admission.EventType != TEXT("interaction.entered") ||
            Admission.PrimaryEntity != RulerId || Admission.WorldTick < 0 || Admission.WorldTick > Tick ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Admission.PayloadJson), AdmissionPayload) ||
            !AdmissionPayload || !AdmissionPayload->TryGetStringField(TEXT("session_id"), AdmittedSession) ||
            AdmittedSession != SessionId.ToString() ||
            !AdmissionPayload->TryGetStringField(TEXT("graph_id"), AdmittedGraph) ||
            AdmittedGraph != Graph.GraphId.ToString())
        {
            Error = TEXT("An interaction consequence requires its own committed canonical entry.");
            return Abort();
        }
    }
    if (bEntering && Entry.ContextEventId.IsValid())
    {
        bool bFound = false;
        FOGWorldEvent Context;
        if (!Store.TryReadWorldEvent(Entry.ContextEventId, bFound, Context, Error)) return Abort();
        if (!bFound || Context.WorldTick < 0 || Context.WorldTick > Tick)
        {
            Error = TEXT("Interaction context must refer to an existing event in canonical history.");
            return Abort();
        }
    }
    // A supplied location is causal evidence for this action, not an
    // eligibility category. Keep location optional and let staging adapt.
    if ((bEntering || Consequences) && Entry.LocationId.IsValid())
    {
        bool LocationFound=false;
        FOGLocationRecord Location;
        if (!Store.TryReadLocation(Entry.LocationId, LocationFound, Location, Error)) return Abort();
        if (!LocationFound || Location.LocationId != Entry.LocationId || Location.LatestGeometryWorldTick > Tick)
        {
            Error = TEXT("The interaction's recorded Location is not established at this tick.");
            return Abort();
        }
    }
    FOGWorldEvent Event;
    Event.EventId = bEntering ? SessionId : SessionEventId(SessionId,SessionJournalSequence+1);
    Event.EventType = Type; Event.WorldTick = Tick; Event.PrimaryEntity = RulerId;
    for (const auto& Participant : Participants) Event.RelatedEntities.Add(Participant.Binding.Character.EntityId);
    if ((bEntering || Consequences) && Entry.LocationId.IsValid())
        Event.RelatedEntities.AddUnique(Entry.LocationId);
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("session_id"), SessionId.ToString());
    Payload->SetStringField(TEXT("journal_sequence_exact"),LexToString(SessionJournalSequence+1));
    Payload->SetStringField(TEXT("action_occurrence_exact"),LexToString(ActionOccurrence));
    Payload->SetStringField(TEXT("current_node"),CurrentNode.ToString());
    Payload->SetNumberField(TEXT("elapsed_seconds"),Elapsed);
    if (Consequences) Payload->SetStringField(TEXT("entry_event_id"), SessionId.ToString());
    Payload->SetStringField(TEXT("graph_id"), Graph.GraphId.ToString());
    Payload->SetStringField(TEXT("source_contract_hash"),Graph.SourceContractHash);
    if (!Graph.SourceRevision.IsEmpty())
        Payload->SetStringField(TEXT("graph_source_revision"), Graph.SourceRevision);
    Payload->SetStringField(TEXT("context"), Entry.Context.ToString());
    Payload->SetStringField(TEXT("context_event_id"), Entry.ContextEventId.ToString());
    Payload->SetStringField(TEXT("location_id"), Entry.LocationId.ToString());
    Payload->SetStringField(TEXT("reason"), Reason.ToString());
    const auto Cursor=MotionCursor(Type);
    Payload->SetObjectField(TEXT("motion_cursor"),Cursor);
    TArray<TSharedPtr<FJsonValue>> Bindings;
    for (const auto& Participant : Participants)
    {
        auto Binding = MakeShared<FJsonObject>();
        Binding->SetStringField(TEXT("entity_id"), Participant.Binding.Character.EntityId.ToString());
        Binding->SetStringField(TEXT("role"), Participant.Binding.Role.ToString());
        bool Found = false; FOGCharacterManifestationRecord Current;
        if (bEntering || Consequences || Type==TEXT("interaction.resumed") || Type==TEXT("interaction.action_started"))
        {
            if (!ValidateParticipantContinuity(Store,Participant,Tick,Found,Current,Error)) return Abort();
            if (Participant.AdmittedLife.IsValid())
            {
                bool Present=false; FOGEntityId Life;
                if (!Found || !FOGCombatVitalityService::TryReadCurrentLife(Store,Current.ManifestationId,Present,Life,Error) ||
                    !Present || Life!=Participant.AdmittedLife)
                { if (Error.IsEmpty()) Error=TEXT("The original participant's life changed before this action."); return Abort(); }
                if (Participant.VerifiedVersionTransition.IsValid())
                {
                    FOGWorldEvent Receipt;
                    if (!Store.TryReadWorldEvent(Participant.VerifiedVersionTransition,Present,Receipt,Error) ||
                        !Present || Receipt.WorldTick>Tick || !OGCharacterVersionReceipts::IsCurrent(Store,
                            Current.ManifestationId,Participant.VerifiedVersionTransition,Receipt.WorldTick,Error)) return Abort();
                }
            }
        }
        else if (!Store.TryReadCharacterManifestation(Participant.Binding.Character.EntityId, Found, Current, Error))
            return Abort();
        if (Found) Binding->SetStringField(TEXT("manifestation_id"), Current.ManifestationId.ToString());
        Bindings.Add(MakeShared<FJsonValueObject>(Binding));
    }
    Payload->SetArrayField(TEXT("participants"), Bindings);
    if (PhysicalEvidence) Payload->SetObjectField(TEXT("physical_evidence"),PhysicalEvidence);
    if (!AppendCombatHandoffEvidence(Event,Payload,Tick,Error)) return Abort();
    TArray<FOGKnowledgeFactRecord> PreparedKnowledge;
    TArray<TSharedPtr<FJsonValue>> KnowledgeProofs;
    if (Consequences)
        for (auto Record:Consequences->Knowledge)
        {
            bool PreviouslyLearned=false; FOGKnowledgeFactRecord Previous;
            if (!Store.TryReadKnowledgeFact(Record.OwnerEntityId,Record.FactKey,Record.SubjectEntityId,
                PreviouslyLearned,Previous,Error)) return Abort();
            Record.LearnedWorldTick=PreviouslyLearned?Previous.LearnedWorldTick:Event.WorldTick;
            Record.UpdatedWorldTick=Event.WorldTick; Record.SourceEventId=Event.EventId;
            Record.bHasEvidenceWorldTick=true; Record.EvidenceWorldTick=Event.WorldTick;
            PreparedKnowledge.Add(Record);
            auto Proof=MakeShared<FJsonObject>();
            Proof->SetStringField(TEXT("owner_id"),Record.OwnerEntityId.ToString());
            Proof->SetStringField(TEXT("fact_key"),Record.FactKey.ToString());
            Proof->SetStringField(TEXT("subject_id"),Record.SubjectEntityId.ToString());
            Proof->SetStringField(TEXT("value_json"),Record.ValueJson);
            Proof->SetStringField(TEXT("belief_state"),Record.BeliefState.ToString());
            Proof->SetNumberField(TEXT("confidence_bps"),Record.ConfidenceBps);
            Proof->SetStringField(TEXT("source_entity_id"),Record.SourceEntityId.ToString());
            Proof->SetStringField(TEXT("learned_tick"),LexToString(Record.LearnedWorldTick));
            Proof->SetStringField(TEXT("updated_tick"),LexToString(Record.UpdatedWorldTick));
            Proof->SetStringField(TEXT("evidence_tick"),LexToString(Record.EvidenceWorldTick));
            Proof->SetStringField(TEXT("language_id"),Record.LanguageContextId.ToString());
            Proof->SetBoolField(TEXT("accessible"),true);
            KnowledgeProofs.Add(MakeShared<FJsonValueObject>(Proof));
            Event.RelatedEntities.AddUnique(Record.OwnerEntityId);
            if (Record.SubjectEntityId.IsValid()) Event.RelatedEntities.AddUnique(Record.SubjectEntityId);
        }
    if (!KnowledgeProofs.IsEmpty()) Payload->SetArrayField(TEXT("knowledge_facts"),KnowledgeProofs);
    // Privacy and installed asset availability deliberately never enter canonical payload.
    if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error = TEXT("Unable to serialize interaction event."); return Abort(); }
    // Persist the causal event before authored consequences that may reference it by
    // source_event_id. The surrounding transaction keeps event + consequences atomic.
    if (!Store.AppendWorldEvent(Event, Error)) return Abort();
    if (Consequences)
    {
        if (!ApplyStatePatches(*Consequences, Tick, Error)) return Abort();
        for (const auto& Record : PreparedKnowledge)
        {
            if (!Store.UpsertKnowledgeFact(Record, Error)) return Abort();
        }
        for (auto Record : Consequences->Memories)
        {
            if (!Record.MemoryId.IsValid()) Record.MemoryId = FOGEntityId::NewId();
            Record.SourceEventId = Event.EventId;
            if (!FOGCharacterWorldStateService(Store).RecordSemanticMemory(Record, Tick, Error)) return Abort();
        }
        for (auto Record : Consequences->Presentation)
        {
            Record.UpdatedWorldTick = Tick;
            if (!Store.UpsertManifestationPresentationState(Record, Error)) return Abort();
        }
        for (auto Record : Consequences->Presence)
        {
            Record.UpdatedWorldTick = Tick;
            if (!Store.UpsertWorldPresence(Record, Error)) return Abort();
        }
    }
    if (!FOGIndividualAutonomyService(Store).ObserveReceipt(Event.EventId,Tick,Error,BoundPackageHost) ||
        !WriteSessionSnapshot(Event,Cursor,Error)) return Abort();
    if (!Store.CommitTransaction(Error)) return Abort();
    SessionFrontier=Event.EventId; ++SessionJournalSequence; LastWorldTick=Tick;
    return true;
}

void FOGSystemicInteractionRuntime::RestoreGameplay(int64 Tick, FString& Error)
{
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    StopActionPresentation();
    for (const auto& Saved : Restore) if (auto* Actor = Saved.Actor.Get())
    {
        const auto* Original=Participants.FindByPredicate([&](const auto& P){return P.Binding.Actor==Saved.Actor;});
        if (Original && IsCombatTakeoverBody(Original->Binding.Character.EntityId))
        {
            // The same actual body remains where combat admitted it. Release
            // only interaction-owned freezing/masking, never old placement,
            // velocity or a later combat/party owner's native controls.
            const auto* Party=Actor->GetWorld()?Actor->GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>():nullptr;
            const bool Parked=Party && Party->OwnsParkedBody(Actor,Original->Binding.Character.EntityId);
            const auto* Binding=Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
            const auto* Motion=Binding?Binding->GetMotionController():nullptr;
            const bool PlayingCombat=Motion && (Motion->GetActiveCombatReceipt().IsValid() || Motion->GetFinishingCombatReceipt().IsValid());
            if (!Parked && !PlayingCombat)
            {
                if (Saved.bOwnsPrivacyMask && Actor->IsHidden()) Actor->SetActorHiddenInGame(Saved.bHidden);
                if (auto* Character=Cast<ACharacter>(Actor))
                    if (auto* Movement=Character->GetCharacterMovement(); Saved.bOwnsMovementFreeze && Movement &&
                        Saved.FrozenMovement.Get()==Movement && Movement->MovementMode==MOVE_None)
                        Movement->SetMovementMode(static_cast<EMovementMode>(Saved.MovementMode),Saved.CustomMovementMode);
            }
            continue;
        }
        FTransform ReturnTransform = Saved.Transform;
        bool bRelocated=false, bRestorePlacement=true;
        for (const auto& Participant : Participants)
        {
            if (Participant.Binding.Actor != Saved.Actor) continue;
            // Exit always releases controls, even if restoring one actor's
            // projection failed. Its physical return still needs a fresh
            // exact presence read rather than the scene's stale projection.
            FOGWorldPresenceRecord Current;
            bool Found=false;
            FString PresenceError;
            if (!Store.TryReadWorldPresence(Participant.Binding.Character.EntityId,Found,Current,PresenceError) ||
                (!Found && Saved.bHasPresence) ||
                (Found && (Current.EntityId!=Participant.Binding.Character.EntityId ||
                    Current.UpdatedWorldTick<0 || Current.UpdatedWorldTick>Tick)))
            {
                bRestorePlacement=false; bRelocated=true;
                if (Error.IsEmpty())
                    Error=TEXT("Interaction controls restored; current World placement could not be verified.");
                break;
            }
            if (!Found) break;
            bRelocated=!Saved.bHasPresence || Current.LocationId!=Saved.Presence.LocationId;
            const bool bMovedWithinLocation=!bRelocated && !Current.LocalPosition.Equals(Saved.Presence.LocalPosition);
            const auto* Body=Actor->FindComponentByClass<UOGWorldSimulationReceiver>();
            const bool bUseCanonicalFrame=Body && (bRelocated || bMovedWithinLocation);
            if (bRelocated || bUseCanonicalFrame)
            {
                // Use the canonical frame even for a same-Location move
                // when a native frame owns the actual local axes.
                UOGWorldSimulationLocationComponent* Frame=nullptr;
                FString FrameError;
                bRestorePlacement=false;
                if (Body && Actor->GetWorld() && Body->ResolveUniqueLocationFrame(Current.LocationId,Frame,FrameError))
                {
                    const FVector Position=Frame->GetComponentTransform().TransformPosition(Current.LocalPosition);
                    if (Position.IsFinite())
                    {
                        ReturnTransform.SetLocation(Position);
                        bRestorePlacement=true;
                    }
                }
                if (!bRestorePlacement && Error.IsEmpty())
                    Error=TEXT("Interaction controls restored; current World placement awaits its exact location frame.");
            }
            else if (bMovedWithinLocation)
                ReturnTransform.AddToTranslation(Current.LocalPosition - Saved.Presence.LocalPosition);
            break;
        }
        // The scene owns only the transform it published, not a later
        // relocation, a replacement movement component or a party/vehicle.
        const auto* Party=Actor->GetWorld()?Actor->GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>():nullptr;
        if (Original && Party && Party->OwnsParkedBody(Actor,Original->Binding.Character.EntityId)) continue;
        const bool Owns=Saved.StillOwnsPose(Entry.World.Get());
        const bool Returned=bRestorePlacement && Owns && (ReturnTransform.Equals(Saved.OwnedTransform) ||
            Actor->SetActorTransform(ReturnTransform,false,nullptr,ETeleportType::TeleportPhysics));
        if (!Saved.Actor.IsValid() || Actor->IsActorBeingDestroyed() ||
            (Original && IsCombatTakeoverBody(Original->Binding.Character.EntityId))) continue;
        if (Saved.bOwnsPrivacyMask && Actor->IsHidden()) Actor->SetActorHiddenInGame(Saved.bHidden);
        if (auto* Character = Cast<ACharacter>(Actor))
        {
            auto* Movement = Character->GetCharacterMovement();
            if (!Saved.bOwnsMovementFreeze || !Movement || Saved.FrozenMovement.Get()!=Movement ||
                Movement->MovementMode!=MOVE_None || Movement->UpdatedComponent!=Saved.NativeRoot.Get()) continue;
            Movement->SetMovementMode(static_cast<EMovementMode>(Saved.MovementMode), Saved.CustomMovementMode);
            if (Returned && Saved.FrozenMovement.IsValid() && Saved.Actor.IsValid() &&
                Character->GetCharacterMovement()==Movement && Character->GetActorTransform().Equals(ReturnTransform) &&
                static_cast<uint8>(Movement->MovementMode)==Saved.MovementMode && !IsHandingOffToCombat())
                Movement->Velocity=bRelocated?FVector::ZeroVector:Saved.Velocity;
        }
    }
    if (auto* Controller = Entry.ReturnController.Get(); Controller && bInputSuppressed)
    {
        if (bMoveSuppressed) Controller->SetIgnoreMoveInput(false);
        if (bLookSuppressed) Controller->SetIgnoreLookInput(false);
        // The controller may have switched body or view while gameplay
        // advanced. Restore the camera only if the scene still owns it.
        if (CameraActor.IsValid() && Controller->GetPawn()==ReturnControllerPawn.Get() &&
            Controller->GetViewTarget()==CameraActor.Get())
        {
            if (ReturnViewTarget.IsValid()) Controller->SetViewTarget(ReturnViewTarget.Get());
            if (!IsHandingOffToCombat()) Controller->SetControlRotation(ReturnControlRotation);
        }
    }
    if (CameraActor.IsValid()) CameraActor->Destroy();
    CameraActor.Reset(); ReturnControllerPawn.Reset(); ReturnViewTarget.Reset(); Restore.Reset(); PlayedMontages.Reset();
    bMoveSuppressed = false; bLookSuppressed = false; bInputSuppressed = false;
    if (Presentation && bActive) Presentation->RestoreGameplay();
    // Presentation clears its actual optional clip/material references before residency leases.
    SessionAssets.Reset();
    OptionalAssets.ReleaseAll();
    ReleaseLiveSession();
    bActive = false; CurrentNode = NAME_None; bCompletionRefreshPending = false; Sequence.Reset();
}

bool FOGSystemicInteractionRuntime::Exit(FName Reason, int64 Tick, FString& Error)
{
    if (bCommittingEvent || bStagingNativePresentation)
        return FailSystemicInteraction(Error, TEXT("Finish the canonical interaction event before exiting."));
    if (!bActive) return true;
    bool HandedOff=false;
    if (!ReconcileCurrentCombat(Tick,HandedOff,Error)) return false;
    if (HandedOff)
        // The explicit exit still closes the saved session, after combat-safe
        // release. It cannot replay the old placement or complete this action.
        return AbandonSavedSession(SessionId,LastWorldTick,Error);
    bool Persisted=false;
    if (Tick>=LastWorldTick && Tick>=0)
    {
        FString Interrupted;
        InterruptCurrentAction(Reason,Tick,Interrupted);
        // Closing releases claims even when a participant disappeared after
        // admission. It never completes the interrupted action's consequences.
        Persisted=CommitEvent(FName(TEXT("interaction.exited")),Reason,Tick,nullptr,Error);
    }
    if (Tick < 0 || Tick < LastWorldTick) Error = TEXT("Exit restored gameplay but canonical clock was unavailable or stale.");
    // Refresh actual consequences before returning actors to ordinary presentation.
    FString RefreshError;
    if (!RefreshCharacters(RefreshError) && Persisted) { Error = RefreshError; Persisted = false; }
    // Persistence failure must not trap ordinary controls in staged mode.
    FString PlacementWarning;
    RestoreGameplay(Tick, PlacementWarning);
    if (!PlacementWarning.IsEmpty()) Error += (Error.IsEmpty() ? FString() : FString(TEXT(" "))) + PlacementWarning;
    return Persisted && PlacementWarning.IsEmpty();
}

FOGInteractionActionGraph FOGSystemicInteractionRuntime::MakeNeutralDiagnosticGraph()
{
    FOGInteractionActionGraph Graph;
    Graph.GraphId = FOGContentId(TEXT("foundation:interaction.diagnostic")); Graph.StartNode = FName(TEXT("align"));
    FOGInteractionActionNode Align; Align.NodeId = Graph.StartNode;
    Align.ActionId = FOGContentId(TEXT("foundation:action.align")); Align.DurationSeconds = 1.0;
    Align.RequiredRoles.Add(PlayerRole); Align.NextNodes.Add(FName(TEXT("handoff"))); Align.NextNodes.Add(Align.NodeId);
    FOGInteractionActionNode Handoff; Handoff.NodeId = FName(TEXT("handoff"));
    Handoff.ActionId = FOGContentId(TEXT("foundation:action.handoff")); Handoff.DurationSeconds = 2.0;
    Handoff.RequiredRoles.Add(PlayerRole); Handoff.NextNodes.Add(Align.NodeId); Handoff.NextNodes.Add(Handoff.NodeId);
    Graph.Nodes.Add(Align); Graph.Nodes.Add(Handoff); return Graph;
}

bool FOGInteractionActionNode::ResolveAnimationBinding(const FOGInteractionParticipantState& Participant,
    const FOGInteractionAnimationBinding*& Out,FString& Error) const
{
    Out=nullptr; Error.Reset(); int32 Best=-1; bool Ambiguous=false;
    const auto Manifestation=Participant.Character.bHasManifestation?Participant.Character.Manifestation.ManifestationId:
        Participant.Binding.Character.ManifestationId;
    for (const auto& Binding:AnimationBindings)
    {
        const bool Shared=!Binding.SharedGameplayAction.IsNone() || !Binding.SharedSceneRole.IsNone() || !Binding.ExpressionTracks.IsEmpty();
        if (Binding.Role!=Participant.Binding.Role ||
            (Binding.RigFamilyId.IsValid()?Binding.RigFamilyId!=Participant.Binding.RigFamilyId:!Shared) ||
            (Binding.ManifestationId.IsValid() && Binding.ManifestationId!=Manifestation) ||
            (!Binding.VersionId.IsEmpty() && (!Participant.Character.bHasManifestation ||
                Binding.VersionId!=Participant.Character.Manifestation.ActiveVersionId))) continue;
        const int32 Specificity=(Binding.ManifestationId.IsValid()?4:0)+(!Binding.VersionId.IsEmpty()?2:0)+(Binding.RigFamilyId.IsValid()?1:0);
        if (Specificity==Best) Ambiguous=true;
        if (Specificity>Best) { Out=&Binding; Best=Specificity; Ambiguous=false; }
    }
    if (Ambiguous) { Out=nullptr; Error=TEXT("Original motion selectors are ambiguous for this actual role/rig."); return false; }
    return true;
}

bool FOGInteractionAnimationBinding::ValidateExpressionTracks(double Duration,FString& Error) const
{
    TSet<FString> Channels;
    for (const auto& Track:ExpressionTracks)
    {
        const FString Key=Track.Layer.ToString()+TEXT("|")+Track.Morph.ToString();
        if (Track.Layer.IsNone() || Track.Morph.IsNone() || Track.Keys.IsEmpty() || Channels.Contains(Key))
            return FailSystemicInteraction(Error,TEXT("Original expression channels require distinct layers/morphs and actual source keys."));
        Channels.Add(Key); double Previous=-1;
        for (const auto& Frame:Track.Keys)
        {
            if (!FMath::IsFinite(Frame.TimeSeconds) || !FMath::IsFinite(Frame.Weight) ||
                Frame.TimeSeconds<0 || Frame.TimeSeconds<=Previous || Frame.TimeSeconds>Duration ||
                Frame.Weight < -1.f || Frame.Weight>1.f)
                return FailSystemicInteraction(Error,TEXT("Original expression keys must be ordered, finite and within the action's source clock."));
            Previous=Frame.TimeSeconds;
        }
    }
    return true;
}
