#include "Narrative/OGNarrativeFingerprint.h"
#include "Misc/SecureHash.h"

namespace OGNarrative
{
FString Digest(const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text); FMD5 Hash; Hash.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    uint8 Result[16]; Hash.Final(Result); return BytesToHex(Result,16).ToLower();
}
void AppendNarrativeFingerprintPart(FString& Out, const FString& Value) { Out += FString::Printf(TEXT("%d:"),Value.Len()) + Value; }
// Preserve the existing canonical fingerprint encoding for narrative callers.
void Part(FString& Out, const FString& Value) { AppendNarrativeFingerprintPart(Out, Value); }
namespace
{
void Branches(FString& S, const TArray<FOGNarrativeBranch>& B)
{
    AppendNarrativeFingerprintPart(S,LexToString(B.Num())); for (const auto& V : B) { AppendNarrativeFingerprintPart(S,V.BranchId.Value); AppendNarrativeFingerprintPart(S,V.ValueId.Value); }
}
void Subject(FString& S, const FOGNarrativeSubjectRule& R)
{
    for (const FString& V : {R.EntityKind.ToString(),R.ActorId.Value,R.IdentityId.Value,R.LifecycleState.ToString()}) AppendNarrativeFingerprintPart(S,V);
    TArray<FString> Keys; R.StateEquals.GetKeys(Keys); Keys.Sort(); AppendNarrativeFingerprintPart(S,LexToString(Keys.Num()));
    for (const auto& Key : Keys) { AppendNarrativeFingerprintPart(S,Key); AppendNarrativeFingerprintPart(S,R.StateEquals.FindRef(Key)); }
}
void SubjectFacts(FString& S, const TCHAR* Label, const TArray<FOGNarrativeSubjectFact>& Facts)
{
    if (Facts.IsEmpty()) return;
    Part(S,Label);
    Part(S,LexToString(Facts.Num()));
    for (const auto& Fact : Facts)
    {
        Part(S,Fact.FactId.Value);
        Part(S,Fact.ValueId.Value);
    }
}
void EventPayload(FString& S,const FOGNarrativeEventRule& Event)
{
    if (Event.bRequirePrimarySubject) Part(S,TEXT("event_primary_subject.v1"));
    if (Event.PayloadStringEquals.IsEmpty()) return;
    Part(S,TEXT("event_payload_string_equals.v1"));
    TArray<FString> Keys;
    Event.PayloadStringEquals.GetKeys(Keys); Keys.Sort();
    Part(S,LexToString(Keys.Num()));
    for (const FString& Key:Keys) { Part(S,Key); Part(S,Event.PayloadStringEquals.FindChecked(Key)); }
}
void Conditions(FString& S, const FOGNarrativeConditions& C)
{
    if (!C.PredicateJson.IsEmpty()) { Part(S,TEXT("canonical_predicate.v1")); Part(S,C.PredicateJson); }
    SubjectFacts(S,TEXT("required_subject_facts.v1"),C.RequiredSubjectFacts);
    if (!C.RequiredLanguages.IsEmpty())
    {
        Part(S,TEXT("required_languages.v1"));
        Part(S,LexToString(C.RequiredLanguages.Num()));
        for (const auto& Language:C.RequiredLanguages)
        {
            Part(S,Language.LanguageId.ToString());
            Part(S,Language.bWritten?TEXT("written"):TEXT("spoken"));
            Part(S,LexToString(Language.MinimumProficiencyBps));
        }
    }
    AppendNarrativeFingerprintPart(S,LexToString(C.CompletedQuests.Num())); for (const auto& Id : C.CompletedQuests) AppendNarrativeFingerprintPart(S,Id.Value);
    for (const auto* List : {&C.RequiredEvents,&C.ExcludedEvents})
    {
        AppendNarrativeFingerprintPart(S,LexToString(List->Num()));
        for (const auto& E : *List)
        {
            AppendNarrativeFingerprintPart(S,E.EventType.ToString());
            AppendNarrativeFingerprintPart(S,E.bSubjectIsRuler ? TEXT("ruler") : TEXT("subject"));
            EventPayload(S,E);
        }
    }
    Branches(S,C.RequiredBranches);
    if (!C.RequiredDiscoveries.IsEmpty())
    {
        Part(S,TEXT("required_discoveries.v1"));
        Part(S,LexToString(C.RequiredDiscoveries.Num()));
        for (const FOGContentId& Id : C.RequiredDiscoveries) Part(S,Id.Value);
    }
    if (!C.InteractorStateEquals.IsEmpty())
    {
        Part(S,TEXT("interactor_state_equals.v1"));
        TArray<FString> Keys;
        C.InteractorStateEquals.GetKeys(Keys);
        Keys.Sort();
        Part(S,LexToString(Keys.Num()));
        for (const FString& Key : Keys)
        {
            Part(S,Key);
            Part(S,C.InteractorStateEquals.FindChecked(Key));
        }
    }
}
void Effects(FString& S, const FOGNarrativeEffects& E)
{
    if (!E.GameplayEffects.IsEmpty() || E.RequestedIrreversibleLossBps!=0 || E.MaximumOfflineLossBps!=0 || E.bProtectedCatastrophicOutcome)
    {
        Part(S,TEXT("canonical_gameplay_effects.v1")); Part(S,LexToString(E.GameplayEffects.Num()));
        for (const auto& Effect:E.GameplayEffects) { Part(S,Effect.Kind.ToString()); Part(S,Effect.PayloadJson); }
        Part(S,LexToString(E.RequestedIrreversibleLossBps)); Part(S,LexToString(E.MaximumOfflineLossBps)); Part(S,LexToString(E.bProtectedCatastrophicOutcome));
    }
    SubjectFacts(S,TEXT("witnessed_facts.v1"),E.WitnessedFacts);
    if (!E.LanguageTeaching.IsEmpty())
    {
        Part(S,TEXT("language_teaching.v1"));
        Part(S,LexToString(E.LanguageTeaching.Num()));
        for (const auto& Lesson:E.LanguageTeaching)
        {
            Part(S,Lesson.LanguageId.ToString());
            Part(S,LexToString(Lesson.AuthoredSpokenBps)); Part(S,LexToString(Lesson.AuthoredWrittenBps));
        }
    }
    for (const auto* List : {&E.Costs,&E.Rewards})
    {
        AppendNarrativeFingerprintPart(S,LexToString(List->Num())); for (const auto& R : *List) { AppendNarrativeFingerprintPart(S,R.ResourceId.Value); AppendNarrativeFingerprintPart(S,R.DisplayName); AppendNarrativeFingerprintPart(S,LexToString(R.Amount)); }
    }
    Branches(S,E.BranchLocks);
    // Existing definitions without discoveries retain their persisted fingerprint.
    if (!E.Discoveries.IsEmpty())
    {
        Part(S,TEXT("codex_discoveries.v1"));
        Part(S,LexToString(E.Discoveries.Num()));
        for (const FOGNarrativeDiscovery& Discovery : E.Discoveries)
        {
            Part(S,Discovery.EntryId.Value);
            Part(S,Discovery.Category.ToString());
            Part(S,Discovery.DisplayName);
            Part(S,Discovery.Summary);
            Part(S,Discovery.BeliefState.ToString());
            Part(S,LexToString(Discovery.ConfidenceBps));
        }
    }
}
}
FString DefinitionHash(const FOGNarrativeQuestDefinition& Q)
{
    FString S; AppendNarrativeFingerprintPart(S,TEXT("quest.v1"));
    for (const auto& V : {Q.QuestId.Value,Q.DisplayName,Q.Description,LexToString(Q.bAllowRemoteCompletion)}) AppendNarrativeFingerprintPart(S,V);
    Subject(S,Q.Subject); Conditions(S,Q.Conditions); Effects(S,Q.AcceptEffects); Effects(S,Q.CompletionEffects);
    if (Q.bAutomaticProgress || Q.bAutomaticCompletion || Q.AutomaticReviewWorldTicks!=0 || Q.DeadlineWorldTicks!=0 ||
        !Q.Outcomes.IsEmpty() || Q.bAllowAbandon)
    {
        Part(S,TEXT("quest_execution.v1")); Part(S,LexToString(Q.bAutomaticProgress)); Part(S,LexToString(Q.bAutomaticCompletion));
        Part(S,LexToString(Q.AutomaticReviewWorldTicks)); Part(S,LexToString(Q.DeadlineWorldTicks)); Part(S,Q.DeadlineOutcomeId.ToString());
        Part(S,LexToString(Q.bAllowAbandon)); Effects(S,Q.AbandonEffects); Part(S,LexToString(Q.Outcomes.Num()));
        for (const auto& Outcome:Q.Outcomes)
        {
            Part(S,Outcome.OutcomeId.ToString()); Part(S,Outcome.Status.ToString()); Part(S,Outcome.Summary);
            Part(S,LexToString(Outcome.Priority)); Part(S,LexToString(Outcome.bAutomatic)); Part(S,LexToString(Outcome.bRequireMandatoryObjectives));
            Conditions(S,Outcome.Conditions); Effects(S,Outcome.Effects);
            if (!Outcome.ChoiceText.IsEmpty()) { Part(S,TEXT("public_quest_choice.v1")); Part(S,Outcome.ChoiceText); }
        }
    }
    if (!Q.bAllowStandardCompletion) Part(S,TEXT("alternative_only_endings.v1"));
    if (!Q.ExpirationEvent.EventType.IsNone())
    {
        Part(S,TEXT("expires_on.v1"));
        Part(S,Q.ExpirationEvent.EventType.ToString());
        Part(S,LexToString(Q.ExpirationEvent.bSubjectIsRuler));
        if (Q.bWorldResolvesOnExpiration) Part(S,TEXT("resolved_by_world"));
        EventPayload(S,Q.ExpirationEvent);
    }
    if (Q.Guidance.ExactLocationId.IsValid())
    {
        Part(S,TEXT("guidance.v1"));
        Part(S,Q.Guidance.ExactLocationId.ToString());
        Part(S,Q.Guidance.ExactLocationLabel);
        Part(S,Q.Guidance.Clue);
    }
    AppendNarrativeFingerprintPart(S,LexToString(Q.Objectives.Num()));
    for (const auto& O : Q.Objectives)
    {
        for (const auto& V : {O.ObjectiveId.Value,O.DisplayName,O.Event.EventType.ToString(),
            LexToString(O.Event.bSubjectIsRuler),LexToString(O.RequiredCount),LexToString(O.bAllowHistoricalEvents)}) AppendNarrativeFingerprintPart(S,V);
        EventPayload(S,O.Event);
        if (O.bOptional || !O.RequiredEarlierObjectives.IsEmpty() || !O.EligibilityJson.IsEmpty())
        {
            Part(S,TEXT("objective_execution.v1")); Part(S,LexToString(O.bOptional)); Part(S,O.EligibilityJson);
            Part(S,LexToString(O.RequiredEarlierObjectives.Num())); for (const auto& Prior:O.RequiredEarlierObjectives) Part(S,Prior.ToString());
        }
    }
    return Digest(S);
}
FString DefinitionHash(const FOGNarrativeDialogueDefinition& D)
{
    FString S; AppendNarrativeFingerprintPart(S,TEXT("dialogue.v1")); AppendNarrativeFingerprintPart(S,D.DialogueId.Value); AppendNarrativeFingerprintPart(S,D.DisplayName); Subject(S,D.Subject);
    Conditions(S,D.Conditions); AppendNarrativeFingerprintPart(S,D.EntryNodeId.Value); AppendNarrativeFingerprintPart(S,LexToString(D.Nodes.Num()));
    if (!D.InterruptedWhenJson.IsEmpty() || D.AutomaticReviewWorldTicks!=0)
    {
        Part(S,TEXT("dialogue_execution.v1")); Part(S,D.InterruptedWhenJson); Part(S,LexToString(D.AutomaticReviewWorldTicks)); Effects(S,D.InterruptionEffects);
    }
    for (const auto& N : D.Nodes)
    {
        AppendNarrativeFingerprintPart(S,N.NodeId.Value); AppendNarrativeFingerprintPart(S,N.Text); AppendNarrativeFingerprintPart(S,LexToString(N.bTerminal)); AppendNarrativeFingerprintPart(S,LexToString(N.Choices.Num()));
        if (N.bSubjectDecides)
        { Part(S,TEXT("subject_decision.v1")); Part(S,LexToString(N.DecisionDelayWorldTicks)); Part(S,LexToString(N.RetryDecisionWorldTicks)); }
        for (const auto& C : N.Choices)
        {
            AppendNarrativeFingerprintPart(S,C.ChoiceId.Value); AppendNarrativeFingerprintPart(S,C.Text); AppendNarrativeFingerprintPart(S,C.NextNodeId.Value); Conditions(S,C.Conditions); Effects(S,C.Effects);
            if (!C.AutonomousWhenJson.IsEmpty())
            { Part(S,TEXT("autonomous_choice.v1")); Part(S,C.AutonomousWhenJson); Part(S,LexToString(C.AutonomousPriority)); }
        }
    }
    return Digest(S);
}
FString CommandHash(const FOGNarrativeCommand& C)
{
    FString S;
    for (const auto& V : {C.Context.RulerId.ToString(),C.Context.InteractorEntityId.ToString(),C.Context.SubjectId.ToString(),
        C.Context.LocationId.ToString(),LexToString(static_cast<int32>(C.Kind)),C.ContentId.Value,C.ChoiceId.Value,LexToString(C.EvidenceEventIds.Num())}) AppendNarrativeFingerprintPart(S,V);
    for (const auto& Id : C.EvidenceEventIds) AppendNarrativeFingerprintPart(S,Id.ToString());
    return Digest(S);
}
}
