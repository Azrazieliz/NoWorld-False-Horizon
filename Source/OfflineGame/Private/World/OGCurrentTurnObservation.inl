// Included with the knowledge writer so this exceptional perception cannot
// bypass profile custody, belief policy, forgetting, or the real WorldStore.
bool FOGCharacterWorldStateService::ObserveCurrentTurn(UOGGameCoreSubsystem& Core,
    const FOGEntityId& ExpectedReceipt,int64 Tick,FString& Error)
{
    if (!IsInGameThread() || Core.GetWorldStore()!=&Store || !Store.IsWriteTransactionActive() ||
        Tick<0 || !ExpectedReceipt.IsValid())
    { Error=TEXT("Turn perception requires its own live post-publication action."); return false; }
    const auto* Battle=Core.GetOwnedNativeEncounter();
    if (!Battle || Core.IsNativeCombatHandoffPending() || Core.GetLastNativeBattleReceipt()!=ExpectedReceipt ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn) return true;
    const auto& Current=Battle->GetState();
    const int32 ActorIndex=Battle->SelectNextActingUnitIndex();
    if (!Current.Units.IsValidIndex(ActorIndex) || !Current.Units[ActorIndex].IsLivingFieldTarget()) return true;
    const auto Owner=Current.Units[ActorIndex].UnitEntityId;
    if (!Owner.IsValid() || !Current.BattleId.IsValid()) return true;
    FOGWorldEvent Event;
    if (!Source(Store,ExpectedReceipt,Tick,Event,Error)) return false;
    if (Event.EventId!=ExpectedReceipt || Event.PrimaryEntity!=Core.GetOwnedBattleRulerId() ||
        !Event.RelatedEntities.Contains(Current.BattleId) || !OGKnowledge::TurnBoundary(Event.EventType)) return true;

    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<UDataAsset*> Profiles;
    Library->List(UOGKnowledgeProfileDefinition::SystemId(),UOGKnowledgeProfileDefinition::StaticClass(),Profiles);
    Profiles.Sort([](const UDataAsset& A,const UDataAsset& B){return A.GetPathName()<B.GetPathName();});
    // Lookup is indexed per acting individual. There is no population scan,
    // battle-wide broadcast or default Ruler/spectator access.
    for (auto* Asset:Profiles)
    {
        const auto* Profile=Cast<UOGKnowledgeProfileDefinition>(Asset);
        if (!Profile || Profile->ObservationRules.IsEmpty()) continue;
        const auto Runtime=Stable(TEXT("knowledge_profile:")+Owner.ToString()+TEXT(":")+Profile->DefinitionId.ToString());
        bool Found=false; TSharedPtr<FJsonObject> State;
        if (!Read(Store,Runtime,TEXT("knowledge_runtime"),Found,State,Error)) return false;
        if (!Found || State->GetStringField(TEXT("status"))!=TEXT("active")) continue;
        int64 Created=0; if (!Integer(State,TEXT("created_tick"),Created,Error)) return false;
        if (Created>Event.WorldTick) continue;
        bool Verified=false,NewEvidence=false;
        for (const auto& Rule:Profile->ObservationRules)
        {
            const auto* D=Definition<UOGKnowledgeObservationDefinition>(Rule,Error); if (!D) return false;
            if (D->CompleteTurnPerceptionCapability.IsNone() || !D->SourceEventTypes.Contains(Event.EventType)) continue;
            const auto Claim=OGKnowledge::TurnClaim(Runtime,Rule,ExpectedReceipt);
            TSharedPtr<FJsonObject> Existing;
            if (!Read(Store,Claim,TEXT("knowledge_claim"),Found,Existing,Error)) return false;
            if (Found)
            {
                if (Id(Existing,TEXT("owner_id"))!=Owner || Id(Existing,TEXT("subject_id"))!=Current.BattleId ||
                    Id(Existing,TEXT("turn_observer_id"))!=Runtime || Id(Existing,TEXT("root_source_event_id"))!=ExpectedReceipt ||
                    Existing->GetStringField(TEXT("rule_id"))!=Rule.ToString())
                { Error=TEXT("The retained Turn observation changed custody."); return false; }
                continue;
            }
            if (!Verified)
            {
                TSharedPtr<FJsonObject> Raw;
                if (!ProfileMatches(Store,Runtime,State,Tick,Core.GetOptionalPackageHost(),Error) ||
                    !Parse(Event.PayloadJson,Raw,Error) || Id(Raw,TEXT("battle_id"))!=Current.BattleId) return false;
                Verified=true;
            }
            // The witness is the individual actually facing this decision,
            // not everyone mentioned in the previous command. Conditions see
            // only the boundary identity, never that command's private log.
            auto Facts=MakeShared<FJsonObject>();
            Facts->SetStringField(TEXT("event_type"),Event.EventType.ToString());
            Facts->SetStringField(TEXT("participant_id"),Owner.ToString());
            Facts->SetStringField(TEXT("battle_id"),Current.BattleId.ToString());
            FOGStrategicRuleContext C;
            if (!Context(Store,Owner,Current.BattleId,Tick,Facts,C,Error)) return false;
            C.PackageHost=Core.GetOptionalPackageHost();
            C.Bindings.Add(TEXT("source"),Owner); C.Bindings.Add(TEXT("receipt"),ExpectedReceipt);
            auto Required=MakeShared<FJsonObject>();
            Required->SetStringField(TEXT("source"),TEXT("capability")); Required->SetStringField(TEXT("entity"),TEXT("actor"));
            Required->SetStringField(TEXT("id"),D->CompleteTurnPerceptionCapability.ToString());
            Required->SetStringField(TEXT("op"),TEXT("gt")); Required->SetNumberField(TEXT("value"),0);
            bool Perceived=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Json(Required),C,Perceived,Error)) return false;
            if (!Perceived) continue;
            if (!FOGStrategicRuleExecution::Evaluate(Store,D->PerceptionEligibilityJson,C,Perceived,Error)) return false;
            if (!Perceived) continue;

            FOGCombatCandidateGrant Grant;
            if (D->TurnObservationBytes>0) Grant.MaximumModelBytes=D->TurnObservationBytes;
            if (D->TurnObservationExpansionUnits>0) Grant.MaximumExpansionUnits=D->TurnObservationExpansionUnits;
            FString Model,Detail; EOGCombatCandidateAvailability Availability;
            if (!FOGCombatCandidateEvaluation::CaptureObservation(*Battle,Grant,Model,Availability,Detail))
            { Error=Detail; return false; }
            if (Availability!=EOGCombatCandidateAvailability::Available) continue;
            TSharedPtr<FJsonObject> Value,PolicyState;
            if (!Parse(Model,Value,Error) || Id(Value,TEXT("battle_id"))!=Current.BattleId ||
                Value->GetStringField(TEXT("schema"))!=TEXT("noworld.known-combat-model.v1") ||
                !Policy(Store,D->BeliefPolicyId,C.PackageHost,PolicyState,Error)) return false;
            if (Core.GetLastNativeBattleReceipt()!=ExpectedReceipt || Core.GetOwnedNativeEncounter()!=Battle ||
                Core.IsNativeCombatHandoffPending() || Battle->SelectNextActingUnitIndex()!=ActorIndex)
            { Error=TEXT("The active decision changed before perception committed."); return false; }
            bool Changed=false;
            if (!AddClaim(Store,Owner,Current.BattleId,D->FactKey,Owner,ExpectedReceipt,ExpectedReceipt,Rule,Value,
                D->BeliefState,D->ConfidenceBps,D->EvidencePriority,D->CurrentEvidenceWorldTicks,PolicyState,
                D->MemoryTypeId,D->MemorySalienceBps,FOGContentId(),Tick,Changed,Error,Runtime)) return false;
            NewEvidence|=Changed;
        }
        if (NewEvidence && !State->GetArrayField(TEXT("consolidation_rules")).IsEmpty() &&
            !FReviewCauses(Store,Runtime,State,Tick,Error).Append(ExpectedReceipt)) return false;
    }
    return true;
}
