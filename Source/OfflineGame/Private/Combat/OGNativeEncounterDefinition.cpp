#include "Combat/OGNativeEncounterDefinition.h"
#include "Progression/OGGrandCompetition.h"
#include "Combat/OGCanonicalRematch.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "EngineUtils.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGContentCharacterActors.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGWorldPartyExecution.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Kismet/GameplayStatics.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Koikatsu/OGLuminousV3PlayableCharacter.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool HasAuthoredTurnPhase(EOGCombatExecutionMode OpeningMode,const TArray<FOGEncounterCombatPhaseEdge>& Edges)
{
    return OpeningMode==EOGCombatExecutionMode::Turn || Edges.ContainsByPredicate([OpeningMode](const auto& Edge)
    { return Edge.From==OpeningMode && Edge.To==EOGCombatExecutionMode::Turn; });
}

bool RankBandPairOverlaps(const FOGEncounterRankBand& A,const FOGEncounterRankBand& B,
                          const TArray<FOGContentId>& OrderedRanks)
{
    if ((!A.SourceRankId.IsEmpty() && !B.SourceRankId.IsEmpty() && A.SourceRankId!=B.SourceRankId) ||
        (!A.TargetRankId.IsEmpty() && !B.TargetRankId.IsEmpty() && A.TargetRankId!=B.TargetRankId))
        return false;
    const auto& SourceId=A.SourceRankId.IsEmpty()?B.SourceRankId:A.SourceRankId;
    const auto& TargetId=A.TargetRankId.IsEmpty()?B.TargetRankId:A.TargetRankId;
    const int32 Source=OrderedRanks.IndexOfByKey(SourceId),Target=OrderedRanks.IndexOfByKey(TargetId);
    const int32 Last=OrderedRanks.Num()-1;
    const int32 MinimumGap=(Target==INDEX_NONE?0:Target)-(Source==INDEX_NONE?Last:Source);
    const int32 MaximumGap=(Target==INDEX_NONE?Last:Target)-(Source==INDEX_NONE?0:Source);
    return FMath::Max(MinimumGap,FMath::Max(A.MinimumRankGap,B.MinimumRankGap))<=
           FMath::Min(MaximumGap,FMath::Min(A.MaximumRankGap,B.MaximumRankGap));
}
}

bool FOGEncounterRankRules::Validate(FString& Error) const
{
    Error.Reset(); TSet<FOGContentId> Seen;
    if (OrderedRanks.IsEmpty() || Bands.IsEmpty()) { Error=TEXT("Rank rules require original ordering and explicit channel bands."); return false; }
    for (const auto& Rank:OrderedRanks)
    { if (!Rank.IsValid() || Seen.Contains(Rank)) { Error=TEXT("Rank ordering contains invalid or duplicate source IDs."); return false; } Seen.Add(Rank); }
    for (const auto& B:Bands)
        if (B.Channel.IsNone() ||
            (!B.SourceRankId.IsEmpty() && !Seen.Contains(B.SourceRankId)) ||
            (!B.TargetRankId.IsEmpty() && !Seen.Contains(B.TargetRankId)) ||
            B.MinimumRankGap>B.MaximumRankGap || B.MultiplierBps<0 || B.MultiplierBps>10000 ||
            B.MinimumSourceLevel<1 || B.MaximumSourceLevel<B.MinimumSourceLevel ||
            B.MinimumTargetLevel<1 || B.MaximumTargetLevel<B.MinimumTargetLevel)
        { Error=TEXT("Rank channel bands require bounded source intervals and explicit multipliers."); return false; }
    for (int32 I=0;I<Bands.Num();++I) for (int32 J=I+1;J<Bands.Num();++J)
    {
        const auto& A=Bands[I]; const auto& B=Bands[J];
        if (A.Channel==B.Channel && A.MultiplierBps!=B.MultiplierBps &&
            RankBandPairOverlaps(A,B,OrderedRanks) &&
            A.MinimumSourceLevel<=B.MaximumSourceLevel && B.MinimumSourceLevel<=A.MaximumSourceLevel &&
            A.MinimumTargetLevel<=B.MaximumTargetLevel && B.MinimumTargetLevel<=A.MaximumTargetLevel)
        { Error=TEXT("Original rank intervals overlap with conflicting channel multipliers."); return false; }
    }
    return true;
}
bool FOGEncounterRankRules::Resolve(const FOGRankSuppressionQuery& Q,int32& Out,FString& Error) const
{
    Out=0; Error.Reset(); const int32 Source=OrderedRanks.IndexOfByKey(Q.SourceRankId),Target=OrderedRanks.IndexOfByKey(Q.TargetRankId);
    if (Source==INDEX_NONE || Target==INDEX_NONE || Q.SourceLevel<1 || Q.TargetLevel<1 || Q.ChannelId.IsNone())
    { Error=TEXT("Rank query does not match installed source ordering."); return false; }
    const int32 Gap=Target-Source; bool Found=false;
    for (const auto& B:Bands)
        if (B.Channel==Q.ChannelId &&
            (B.SourceRankId.IsEmpty() || B.SourceRankId==Q.SourceRankId) &&
            (B.TargetRankId.IsEmpty() || B.TargetRankId==Q.TargetRankId) && Gap>=B.MinimumRankGap && Gap<=B.MaximumRankGap &&
            Q.SourceLevel>=B.MinimumSourceLevel && Q.SourceLevel<=B.MaximumSourceLevel &&
            Q.TargetLevel>=B.MinimumTargetLevel && Q.TargetLevel<=B.MaximumTargetLevel)
        {
            if (Found && Out!=B.MultiplierBps) { Out=0; Error=TEXT("Overlapping rank bands give conflicting source multipliers."); return false; }
            Found=true; Out=B.MultiplierBps;
        }
    if (!Found) { Error=TEXT("No original rank band covers this actual query."); return false; }
    return true;
}
bool UOGEncounterRankDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    return Super::ValidateDefinition_Implementation(Error) && System==TEXT("rank_suppression") &&
        !OriginalSourceReference.TrimStartAndEnd().IsEmpty() && Rules.Validate(Error);
}
bool UOGNativeEncounterDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("encounter") || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Roles.IsEmpty() ||
        CanonicalIdentityField.IsNone() || CanonicalVersionField.IsNone() ||
        static_cast<uint8>(Mode)>static_cast<uint8>(EOGCombatExecutionMode::World))
    { Error=TEXT("Encounter plans require original source, roles, canonical field contracts and a supported mode."); return false; }
    TSet<FOGContentId> PhaseIds;
    for (const auto& Edge:CombatPhaseEdges)
    {
        if (!Edge.EdgeId.IsValid() || PhaseIds.Contains(Edge.EdgeId) || Edge.OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
            Edge.From==Edge.To || static_cast<uint8>(Edge.From)>static_cast<uint8>(EOGCombatExecutionMode::World) ||
            static_cast<uint8>(Edge.To)>static_cast<uint8>(EOGCombatExecutionMode::World) ||
            !Edge.BossIdentityId.IsValid() || !Edge.BossVersionId.IsValid() || !Edge.CompletedSkillId.IsValid())
        { Error=TEXT("Hybrid combat phase edges require unique sourced IDs, exact boss and skill, and distinct modes."); return false; }
        PhaseIds.Add(Edge.EdgeId);
    }
    TSet<FName> Names; TSet<int32> Teams;
    for (const auto& R:Roles)
    {
        if (R.Role.IsNone() || Names.Contains(R.Role) || R.MinimumParticipants<0 ||
            R.MaximumParticipants < -1 || (R.MaximumParticipants>=0 && R.MaximumParticipants<R.MinimumParticipants))
        { Error=TEXT("Encounter roles require distinct names and valid source participant intervals."); return false; }
        Names.Add(R.Role); Teams.Add(R.TeamIndex);
    }
    if (Teams.Num()<2) { Error=TEXT("An encounter needs at least two authored teams."); return false; }
    if (!CanonicalRematch.Id.IsEmpty() && (!CanonicalRematch.Id.IsValid() ||
        CanonicalRematch.System!=UOGCanonicalRematchDefinition::SystemId() || CanonicalRematch.MinimumVersion<1))
    { Error=TEXT("A canonical rematch must reference its installed recurrence law."); return false; }
    if (!GrandCompetition.Id.IsEmpty() && (!GrandCompetition.Id.IsValid() ||
        GrandCompetition.System!=UOGGrandCompetitionDefinition::SystemId() || GrandCompetition.MinimumVersion<1))
    { Error=TEXT("A Grand contest must reference its installed Class succession law."); return false; }
    if (!RankRules.Id.IsEmpty() && (RankRules.System!=TEXT("rank_suppression") || RankRules.MinimumVersion<1))
    { Error=TEXT("Encounter rank rules must reference their shared native subsystem."); return false; }
    if (!HasAuthoredTurnPhase(Mode,CombatPhaseEdges) && !RulerCommands.IsEmpty())
    {
        Error = TEXT("Ruler Commands require an opening or explicitly authored destination Turn phase.");
        return false;
    }
    TSet<FOGContentId> RetreatIds;
    for (const auto& Rule:WorldDisengagementRules)
    {
        if (!Rule.Validate(Error) || RetreatIds.Contains(Rule.RuleId))
        { if (Error.IsEmpty()) Error=TEXT("Encounter retreat rules need distinct source identities."); return false; }
        RetreatIds.Add(Rule.RuleId);
    }
    TSet<FOGContentId> CommandIds;
    for (const auto& Command : RulerCommands)
    {
        if (Command.System != UOGRulerTurnCommand::SystemId() || !Command.Id.IsValid() ||
            Command.MinimumVersion < 1 || CommandIds.Contains(Command.Id))
        {
            Error = TEXT("Each encounter command needs a distinct original definition.");
            return false;
        }
        CommandIds.Add(Command.Id);
    }
    return true;
}
void UOGNativeEncounterDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    if (RankRules.Id.IsValid()) Out.Add(RankRules);
    if (GrandCompetition.Id.IsValid()) Out.Add(GrandCompetition);
    if (CanonicalRematch.Id.IsValid()) Out.Add(CanonicalRematch);
    Out.Append(RulerCommands);
    TArray<FOGContentId> RetreatEffects;
    for (const auto& Rule:WorldDisengagementRules) Rule.Condition.CollectEffectReferences(RetreatEffects);
    for (const auto& Id:RetreatEffects)
    { FOGDefinitionReference Ref; Ref.System=TEXT("effect"); Ref.Id=Id; Out.Add(Ref); }
    if (WorldRulerDefeatContinuationEffect.IsValid())
    { FOGDefinitionReference Ref; Ref.System=TEXT("effect"); Ref.Id=WorldRulerDefeatContinuationEffect; Out.Add(Ref); }
}
bool UOGNativeEncounterDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (CanonicalRematch.Id.IsValid())
    {
        const auto* Rule=Cast<UOGCanonicalRematchDefinition>(Resolve(CanonicalRematch.System,CanonicalRematch.Id));
        if (!Rule || !Rule->ValidateDefinition(Error) || !Rule->ValidateResolvedReferences(Resolve,Error))
        { if (Error.IsEmpty()) Error=TEXT("The encounter has no compatible canonical recurrence law."); return false; }
        for (const auto& Need:Rule->Requirements)
        {
            const auto* Plan=Roles.FindByPredicate([&](const auto& Row){return Row.Role==Need.Role;});
            if (!Plan || (Plan->MaximumParticipants>=0 && Need.RoleOrdinal>=Plan->MaximumParticipants))
            { Error=TEXT("A recurrence law names an unavailable encounter role or role position."); return false; }
        }
    }
    if (GrandCompetition.Id.IsValid())
    {
        const auto* Rule=Cast<UOGGrandCompetitionDefinition>(Resolve(GrandCompetition.System,GrandCompetition.Id));
        if (!Rule || !Rule->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("The encounter has no compatible competitive succession law."); return false; }
        for (const int32 Team:Rule->ContenderTeams)
            if (!Roles.ContainsByPredicate([&](const auto& Role){return Role.TeamIndex==Team;}))
            { Error=TEXT("A competitive succession contender team is absent from the actual encounter."); return false; }
    }
    for (const auto& Ref : RulerCommands)
    {
        const auto* Command = Cast<UOGRulerTurnCommand>(Resolve(Ref.System, Ref.Id));
        if (!Command || !Command->ValidateDefinition(Error))
        {
            if (Error.IsEmpty()) Error = TEXT("An encounter command has no compatible native definition.");
            return false;
        }
    }
    if (!WorldRulerDefeatContinuationEffect.IsEmpty())
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),WorldRulerDefeatContinuationEffect));
        if (!Effect || !Effect->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("Protagonist continuation requires the exact installed native effect."); return false; }
    }
    if (RankRules.Id.IsEmpty()) return true;
    const auto* Rules=Cast<UOGEncounterRankDefinition>(Resolve(RankRules.System,RankRules.Id));
    if (!Rules) { Error=TEXT("Encounter rank rules have no installed native definition."); return false; }
    return Rules->ValidateDefinition(Error);
}
bool UOGNativeEncounterDefinition::Assemble(const TArray<FOGResolvedEncounterParticipant>& Inputs,const FOGEntityId& Id,
    FOGTurnBattleState& Out,FString& Error) const
{
    Out=FOGTurnBattleState(); if (!ValidateDefinition(Error)) return false;
    if (!Id.IsValid()) { Error=TEXT("An encounter requires its own valid session identity."); return false; }
    FOGTurnBattleState Candidate; Candidate.BattleId=Id; Candidate.ExecutionMode=Mode; Candidate.EncounterDefinitionId=DefinitionId;
    if (!RulerCommands.IsEmpty())
    {
        Candidate.RulerCommandSlots.SetNum(UOGRulerTurnCommand::SlotCount);
        for (int32 Slot = 0; Slot < FMath::Min(RulerCommands.Num(), UOGRulerTurnCommand::SlotCount); ++Slot)
            Candidate.RulerCommandSlots[Slot] = RulerCommands[Slot].Id;
    }
    // A native World-only encounter needs no strategic roster. A source
    // hybrid with a Turn destination must keep its actual authored origins.
    const bool bRetainTurnFormation=HasAuthoredTurnPhase(Mode,CombatPhaseEdges);
    TSet<FOGEntityId> Entities; TMap<FName,int32> Counts; TMap<int32,TMap<int32,FOGEntityId>> Formations;
    TMap<int32,int32> Rosters;
    TMap<int32,FOGEntityId> Leaders;
    for (const auto& Input:Inputs)
    {
        const auto* Plan=Roles.FindByPredicate([&](const auto& R){return R.Role==Input.Role;});
        const auto& U=Input.Unit;
        if (!Plan || !U.UnitEntityId.IsValid() || Entities.Contains(U.UnitEntityId) || !U.IdentityId.IsValid() ||
            !U.SkillSet.CurrentForm.IsValid() || U.Stats.MaxHp.GetSign()<=0 || U.CurrentHp.GetSign()<0 ||
            FOGLargeNumber::Compare(U.CurrentHp,U.Stats.MaxHp)>0 || U.DefaultActionDelay<1 || Input.OpeningActionValue<0 ||
            U.Presence==EOGCombatPresence::Removed)
        { Error=TEXT("Encounter participants must be distinct actual resolved units bound to authored roles."); return false; }
        Entities.Add(U.UnitEntityId); ++Counts.FindOrAdd(Input.Role); ++Rosters.FindOrAdd(Plan->TeamIndex);
        auto Unit=U; Unit.TeamIndex=Plan->TeamIndex; Unit.NextActionValue=Input.OpeningActionValue;
        if (bRetainTurnFormation)
        {
            if (Input.FormationIndex<0 || Input.FormationIndex>=FOGTurnTeamState::MaxRosterSize ||
                Formations.FindOrAdd(Plan->TeamIndex).Contains(Input.FormationIndex))
            { Error=TEXT("Turn formation slots must be distinct within the existing 18-unit team contract."); return false; }
            Formations.FindChecked(Plan->TeamIndex).Add(Input.FormationIndex,U.UnitEntityId);
            if (Input.bTeamLeader)
            {
                if (Leaders.Contains(Plan->TeamIndex))
                { Error = TEXT("A Turn formation can name only one Leader."); return false; }
                Leaders.Add(Plan->TeamIndex, U.UnitEntityId);
            }
        }
        if (Mode==EOGCombatExecutionMode::Turn)
        {
            Unit.Presence=Unit.IsAlive()?(Input.FormationIndex<FOGTurnTeamState::MaxActiveSize?
                EOGCombatPresence::Active:EOGCombatPresence::Reserve):EOGCombatPresence::Defeated;
            Unit.OccupiedLaneIndex=Unit.CanAct()?Input.FormationIndex%FOGTurnTeamState::MaxActiveSize:INDEX_NONE;
        }
        else
        {
            Unit.Presence=Unit.IsAlive()?(Input.bWorldActive?EOGCombatPresence::Active:EOGCombatPresence::Reserve):EOGCombatPresence::Defeated;
            Unit.OccupiedLaneIndex=INDEX_NONE;
        }
        Candidate.Units.Add(Unit);
        Candidate.ParticipantRoles.Add(Unit.UnitEntityId,Input.Role);
    }
    for (const auto& Plan:Roles)
    {
        const int32 Count=Counts.FindRef(Plan.Role);
        if (Count<Plan.MinimumParticipants || (Plan.MaximumParticipants>=0 && Count>Plan.MaximumParticipants))
        { Error=TEXT("Actual encounter role counts differ from the source plan."); return false; }
    }
    TArray<int32> Teams; Rosters.GetKeys(Teams); Teams.Sort();
    if (Teams.Num()<2) { Error=TEXT("The actual encounter has fewer than two teams."); return false; }
    for (int32 TeamId:Teams)
    {
        auto& Team=Candidate.Teams.AddDefaulted_GetRef(); Team.TeamIndex=TeamId;
        if (bRetainTurnFormation)
        {
            if (Rosters.FindChecked(TeamId)>FOGTurnTeamState::MaxRosterSize) { Error=TEXT("Turn roster exceeds its canonical team capacity."); return false; }
            Team.LeaderUnitId = Leaders.FindRef(TeamId);
            const auto& Formation=Formations.FindChecked(TeamId);
            for (int32 Lane=0;Lane<FOGTurnTeamState::MaxLaneCount;++Lane)
            {
                FOGTurnSuccessionLane Slot; Slot.LaneIndex=Lane; bool Gap=false;
                for (int32 Depth=0;Depth<FOGTurnTeamState::MaxLaneSize;++Depth)
                {
                    const auto* Unit=Formation.Find(Lane+Depth*FOGTurnTeamState::MaxActiveSize);
                    if (!Unit) { Gap=true; continue; }
                    if (Gap) { Error=TEXT("A succession lane has a missing earlier source slot."); return false; }
                    Slot.OrderedUnitIds.Add(*Unit);
                }
                if (!Slot.OrderedUnitIds.IsEmpty()) Team.Lanes.Add(MoveTemp(Slot));
            }
        }
    }
    Out=MoveTemp(Candidate); return true;
}
bool UOGNativeEncounterReceiver::PrepareDefinition_Implementation(UDataAsset* Asset,const FOGDefinitionBindingContext&,FString& Error)
{
    const auto* D=Cast<UOGNativeEncounterDefinition>(Asset);
    if (!D) { Error=TEXT("Encounter receiver requires its shared native plan."); return false; }
    return D->ValidateDefinition(Error);
}
bool UOGNativeEncounterReceiver::StartEncounter(const TArray<FOGResolvedEncounterParticipant>& Participants,FString& Error)
{
    const auto* D=Cast<UOGNativeEncounterDefinition>(BoundDefinition);
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsActive() || !D || !Core || !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Encounter trigger requires its actual World and stored Ruler session."); Status=Error; return false; }
    const bool Started=Core->StartOwnedNativeEncounter(*D,Participants,Session->BoundRulerId,{},Error);
    if (!Started) { Status=Error; return false; }
    const auto State=Core->GetOwnedLuminousTurnBattle()->GetState(); LastStartedBattle=State.BattleId;
    const int32 Missing=ReconnectParticipantBodies(GetWorld(),State);
    if (State.ExecutionMode==EOGCombatExecutionMode::World)
    {
        auto* Player=UGameplayStatics::GetPlayerController(GetWorld(),0);
        auto* Party=Player && Player->GetPawn()?Player->GetPawn()->FindComponentByClass<UOGWorldPartyRuntimeComponent>():nullptr;
        if (Party && !Party->GetSlots().IsEmpty())
            if (auto* Runtime=GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>();
                !Runtime || !Runtime->EnsureConfigured(*Party,Error))
            { Status=TEXT("Encounter saved; immediate party awaits its actual bodies: ")+Error; return true; }
    }
    Status=Missing
        ? FString::Printf(TEXT("Encounter saved; %d active participant bodies are not connected yet."),Missing)
        : TEXT("Encounter saved; actual participant bodies connected.");
    return true;
}

UOGNativeEncounterReceiver* UOGNativeEncounterReceiver::FindWorldInteraction(AActor* Target,const AActor* Interactor)
{
    const auto* Pawn=Cast<APawn>(Interactor);
    if (!IsValid(Target) || !Pawn || Target==Interactor || Target->GetWorld()!=Pawn->GetWorld() ||
        Target->IsActorBeingDestroyed() || Target->IsHidden() || !Pawn->IsLocallyControlled() ||
        !Cast<APlayerController>(Pawn->GetController())) return nullptr;

    const auto* Roster=Target->FindComponentByClass<UOGWorldEncounterRosterComponent>();
    if (!Roster || Roster->Members.IsEmpty()) return nullptr;
    const auto* Game=Target->GetGameInstance();
    const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Core || !Core->IsCoreReady() || !Session || !Session->IsBoundToStoredRuler() ||
        (Battle && Battle->GetState().Status==EOGTurnBattleStatus::Running)) return nullptr;

    TInlineComponentArray<UOGNativeEncounterReceiver*> Receivers(Target);
    UOGNativeEncounterReceiver* Found=nullptr;
    for (auto* Receiver:Receivers)
    {
        if (!Receiver->IsActive() || !Cast<UOGNativeEncounterDefinition>(Receiver->BoundDefinition)) continue;
        if (Found) return nullptr;
        Found=Receiver;
    }
    return Found;
}

FText UOGNativeEncounterReceiver::GetWorldInteractionPrompt() const
{
    if (const auto* Roster=GetOwner()->FindComponentByClass<UOGWorldEncounterRosterComponent>();
        Roster && !Roster->InteractionPrompt.IsEmpty()) return Roster->InteractionPrompt;
    return NSLOCTEXT("NoWorldEncounter","BeginEncounter","Begin encounter");
}

FText UOGNativeEncounterReceiver::GetWorldInteractionFeedback() const
{
    if (GetWorld() && GetWorld()->GetTimeSeconds()<WorldFeedbackUntil)
        return FText::FromString(Status);
    return FText::GetEmpty();
}

bool UOGNativeEncounterReceiver::StartFromWorldInteraction(AActor& Interactor,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || FindWorldInteraction(GetOwner(),&Interactor)!=this)
    {
        Error=TEXT("This encounter is not available to the controlled World character.");
        return false;
    }

    TArray<FOGResolvedEncounterParticipant> Participants;
    if (!BuildWorldParticipants(Interactor,Participants,Error) || !StartEncounter(Participants,Error))
    {
        Status=Error;
        WorldFeedbackUntil=GetWorld()->GetTimeSeconds()+5.0;
        return false;
    }
    WorldFeedbackUntil=0.0;
    return true;
}

bool UOGNativeEncounterReceiver::BuildWorldParticipants(const AActor& Interactor,
    TArray<FOGResolvedEncounterParticipant>& Out,FString& Error) const
{
    Out.Reset();
    auto* Game=GetWorld()->GetGameInstance();
    auto* Core=Game->GetSubsystem<UOGGameCoreSubsystem>();
    const auto* Session=Game->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    const auto* Definition=CastChecked<UOGNativeEncounterDefinition>(BoundDefinition);
    const auto* Roster=GetOwner()->FindComponentByClass<UOGWorldEncounterRosterComponent>();
    auto* Store=Core->GetWorldStore();
    if (!Store || !Store->IsOpen() || !Roster || !Definition->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("This encounter needs its original plan and saved World."); return false; }

    const FOGEntityId ControlledId=Session->SelectedManifestationId.IsValid()
        ? Session->SelectedManifestationId : Session->BoundRulerId;
    int32 ControlledSlots=0;
    for (const auto& Member:Roster->Members)
    {
        const AActor* Actor=Member.bUseControlledCharacter ? &Interactor
            : (Member.PlacedCharacter.IsNull() ? GetOwner() : Member.PlacedCharacter.Get());
        const auto* Body=IsValid(Actor)?Actor->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
        FOGFoundationCharacterProjection Projection;
        if (!Body || Actor->GetWorld()!=GetWorld() || Actor->IsActorBeingDestroyed() || Actor->IsHidden() ||
            !UOGCanonicalCombatActorBindingComponent::HasNativeSkeletalBody(*Actor) ||
            !Body->GetCurrentProjection(Projection,Error))
        { if (Error.IsEmpty()) Error=TEXT("An authored encounter character is absent or has no connected World body."); return false; }

        FOGResolvedEncounterParticipant Entry;
        auto& Unit=Entry.Unit;
        Unit.UnitEntityId=Body->GetBoundCanonicalEntityId();
        if (!Unit.UnitEntityId.IsValid() || Unit.UnitEntityId!=Projection.Context.EntityId ||
            Member.bUseControlledCharacter!=(Unit.UnitEntityId==ControlledId))
        { Error=TEXT("Encounter assignment does not match the controlled or placed character."); return false; }

        FOGContentId Version;
        if (Projection.bHasManifestation)
        {
            Unit.IdentityId=Projection.Manifestation.IdentityId;
            Version=Projection.Manifestation.ActiveVersionId;
            if (!Projection.Manifestation.IsLiveLifecycle() ||
                (Member.bUseControlledCharacter && Projection.Manifestation.OwningRulerId!=Session->BoundRulerId))
            { Error=TEXT("An encounter Manifestation is inactive or ownership changed."); return false; }
        }
        else
        {
            FString IdentityText,VersionText;
            TSharedPtr<FJsonObject> State;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Projection.EntityStateJson),State) ||
                !State || !State->TryGetStringField(Definition->CanonicalIdentityField.ToString(),IdentityText) ||
                !State->TryGetStringField(Definition->CanonicalVersionField.ToString(),VersionText))
            { Error=TEXT("This World character has no authored canonical combat Identity and Version."); return false; }
            Unit.IdentityId=FOGContentId(IdentityText);
            Version=FOGContentId(VersionText);
        }

        const auto* Kit=UOGCharacterGameplayDefinition::Find(Unit.IdentityId,Version,Error);
        if (!Kit) return false;
        if (Kit->EncounterActionDelay<=0)
        { Error=TEXT("This character Version has no authored encounter statistics and timing."); return false; }
        Unit.SkillSet=Kit->Skills;
        Unit.Stats=Kit->EncounterBaseStats;
        Unit.CurrentHp=Unit.Stats.MaxHp;
        Unit.DefaultActionDelay=Kit->EncounterActionDelay;
        if (!FOGCombatVitalityService(*Store).Project(Unit,Error)) return false;

        if (Member.bUseControlledCharacter)
        {
            ++ControlledSlots;
            if (Projection.bHasManifestation)
            {
                const auto* Original=Cast<AOGLuminousV3PlayableCharacter>(Actor);
                const auto* Content=Cast<AOGContentPlayableCharacter>(Actor);
                FOGResolvedSkillSet OwnedSkills;
                if (!((Original && Original->IsBoundToOwnedLuminousCombatUnit(Session->BoundRulerId,ControlledId,Version)) ||
                      (Content && Content->IsBoundToOwnedCombatUnit(Session->BoundRulerId,ControlledId,Version))) ||
                    !Core->ReadOwnedCharacterSkills(ControlledId,Session->BoundRulerId,OwnedSkills,Error) ||
                    OwnedSkills.CurrentForm!=Kit->DefinitionId)
                { if (Error.IsEmpty()) Error=TEXT("The controlled body does not match the active owned combat Version."); return false; }
                Unit.SkillSet=MoveTemp(OwnedSkills);
            }
        }
        else if (Unit.IsAlive())
        {
            const auto* Pawn=Cast<APawn>(Actor);
            if (Pawn && Cast<APlayerController>(Pawn->GetController()))
            { Error=TEXT("A placed encounter role cannot take control of another player body."); return false; }
            const auto* Agent=Actor->FindComponentByClass<UOGNativeTurnAgentComponent>();
            TUniquePtr<FOGDefinitionConsumerLease> PolicyLease;
            const auto* Policy=UOGNativeTurnPolicy::ResolveOwnedSource(
                Agent?Agent->Policy:TSoftObjectPtr<UOGNativeTurnPolicy>(),Kit,
                Core->GetOptionalPackageHost(),PolicyLease,Error);
            FName Phase;
            if (!Policy || !Policy->MatchesSource(Unit.IdentityId,Version) || !Policy->Validate(Error) ||
                !Policy->ReadCanonicalActorState(*Store,Unit,Session->BoundRulerId,
                    Definition->Mode==EOGCombatExecutionMode::World,Phase,Error))
            { if (Error.IsEmpty()) Error=TEXT("A living encounter character is missing its compatible original AI policy."); return false; }
        }

        Entry.Role=Member.Role;
        Entry.FormationIndex=Member.FormationIndex;
        Entry.bTeamLeader = Member.bTeamLeader;
        Entry.OpeningActionValue=Member.OpeningActionValue;
        Entry.bWorldActive=Member.bWorldActive;
        Out.Add(MoveTemp(Entry));
    }

    if (ControlledSlots!=1)
    { Error=TEXT("An interactive encounter needs one controlled character slot."); return false; }
    FOGTurnBattleState Opening;
    if (!Definition->Assemble(Out,FOGEntityId::NewId(),Opening,Error)) return false;
    const auto* Player=Opening.Units.FindByPredicate([&](const auto& Unit){ return Unit.UnitEntityId==ControlledId; });
    if (!Player || !Player->CanAct())
    { Error=TEXT("The controlled character cannot enter the active formation."); return false; }
    for (const auto& Team:Opening.Teams)
        if (!Opening.Units.ContainsByPredicate([&](const auto& Unit){ return Unit.TeamIndex==Team.TeamIndex && Unit.CanAct(); }))
        { Error=TEXT("An encounter team has no living character in its opening formation."); return false; }
    return true;
}

int32 UOGNativeEncounterReceiver::ReconnectParticipantBodies(UWorld* World,const FOGTurnBattleState& State)
{
    TSet<FOGEntityId> Missing,Wanted;
    for (const auto& Unit:State.Units)
    {
        if (Unit.CanAct() || (Unit.IsAlive() && Unit.Presence==EOGCombatPresence::Reserve)) Wanted.Add(Unit.UnitEntityId);
        if (Unit.CanAct() || (State.ExecutionMode==EOGCombatExecutionMode::World && Unit.IsAlive() &&
            Unit.Presence==EOGCombatPresence::Reserve)) Missing.Add(Unit.UnitEntityId);
    }
    if (!World || !World->IsGameWorld() || State.Status!=EOGTurnBattleStatus::Running)
        return Missing.Num();

    for (TActorIterator<AActor> It(World);It && !Wanted.IsEmpty();++It)
    {
        AActor* Actor=*It;
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) continue;
        auto* Body=Actor->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (Body && Body->GetBoundBattleId()==State.BattleId)
        {
            Missing.Remove(Body->GetBoundUnitId());
            Wanted.Remove(Body->GetBoundUnitId());
            continue;
        }
        const auto* Participant=Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
        if (!Participant) continue;
        const FOGEntityId Id=Participant->GetBoundCanonicalEntityId();
        if (!Wanted.Contains(Id)) continue;
        if (!Body)
        {
            Body=NewObject<UOGCanonicalCombatActorBindingComponent>(Actor);
            Actor->AddInstanceComponent(Body);
            Body->RegisterComponent();
        }
        FString BindingError;
        if (Body->RefreshCanonicalEncounter(BindingError) && Body->IsBoundTo(State.BattleId,Id))
        { Missing.Remove(Id); Wanted.Remove(Id); }
    }
    return Missing.Num();
}
