#include "Intelligence/OGIntelligenceDefinition.h"
#include "OGKnownInvention.h"
#include "Intelligence/OGAsterionNativeHost.h"
#include "Dom/JsonObject.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Hex(const FString& Text)
{
    if (Text.Len()!=64) return false;
    for (TCHAR C:Text) if (!((C>='0'&&C<='9')||(C>='a'&&C<='f'))) return false;
    return true;
}
bool Source(const FOGIntelligenceSource& S)
{
    FString Path=S.ContentRelativePath; Path.ReplaceInline(TEXT("\\"),TEXT("/"));
    return !Path.IsEmpty() && FPaths::IsRelative(Path) && !Path.Contains(TEXT(":")) &&
        !Path.StartsWith(TEXT("/")) && !Path.Contains(TEXT("..")) &&
        !S.Namespace.IsEmpty() && Hex(S.Revision) && Hex(S.Sha256);
}
bool Object(const FString& Text,FString& Error)
{
    TSharedPtr<FJsonObject> O;
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O) && O.IsValid();
}
}
bool UOGIntelligenceDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (Responsibility.IsNone() || Objective.IsEmpty() || PerspectiveEntityKind.IsNone() ||
        ObservedEventTypes.IsEmpty() || MaximumPlanNodes<=0 || MaximumContextFacts<=0 || MaximumContextContent<=0 ||
        MaximumMemoryJobs<=0 || MaximumContinuityEntries<=0 || MaximumReplansPerContext<0)
    { Error=TEXT("Intelligence requires a grounded responsibility, actual perspective, event subscription and work envelope."); return false; }
    const bool IdentityMapping=PerspectiveEntityKind==TEXT("canonical_identity_link");
    if (PerspectiveEntityKind==TEXT("canonical_identity_local") ||
        ((IdentityMapping || ObservedEventTypes.Contains(TEXT("content.canonical_identity_linked"))) &&
        (!IdentityMapping || Perspective!=EOGIntelligencePerspective::WorldAuthor || Responsibility!=TEXT("independent_content") ||
         !ContextContentSystems.Contains(TEXT("character_identity")) || ObservedEventTypes.Num()!=1 ||
         !ObservedEventTypes.Contains(TEXT("content.canonical_identity_linked")) || !OwnStateFields.IsEmpty() ||
         !Operators.IsEmpty() || !WorldContextScopes.IsEmpty() || !ContextFactKeys.IsEmpty() || !AuthorshipRules.IsEmpty())))
    { Error=TEXT("Character mapping revisions need an isolated reference-only author without a character's powers or private state."); return false; }
    if (!FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(GoalSatisfiedJson,Error)) return false;
    if (!FormalDecisionJson.IsEmpty())
    {
        TSharedPtr<FJsonObject> Policy; FString Schema,Kind;
        const TArray<TSharedPtr<FJsonValue>> *Required=nullptr,*Preferences=nullptr,*OperatorsAllowed=nullptr;
        bool Complete=false,AllowTies=false;
        if (!Object(FormalDecisionJson,Error) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(FormalDecisionJson),Policy) ||
            !Policy->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.formal-decision.v1") ||
            !Policy->TryGetStringField(TEXT("inquiry_kind"),Kind) ||
            !Policy->TryGetArrayField(TEXT("requirements"),Required) || Required->IsEmpty() ||
            !Policy->TryGetArrayField(TEXT("preferences"),Preferences) ||
            !Policy->TryGetArrayField(TEXT("operator_ids"),OperatorsAllowed) || OperatorsAllowed->IsEmpty() ||
            !Policy->TryGetBoolField(TEXT("require_complete_frontier"),Complete) ||
            !Policy->TryGetBoolField(TEXT("allow_equal_alternatives"),AllowTies) ||
            (Kind==TEXT("development")?!bAllowDevelopmentInquiries:Kind==TEXT("domain")?!bAllowDomainInquiries:
                Kind==TEXT("dispatch")?!bAllowDispatchInquiries:true))
        { Error=TEXT("Formal decisions require an actual native inquiry, explicit goals, comparison policy and operator authority."); return false; }
        const TSet<FString> Fields={TEXT("schema"),TEXT("inquiry_kind"),TEXT("requirements"),TEXT("preferences"),
            TEXT("operator_ids"),TEXT("require_complete_frontier"),TEXT("allow_equal_alternatives")};
        for (const auto& Pair:Policy->Values) if (!Fields.Contains(Pair.Key))
        { Error=TEXT("Formal decision policy contains an unsupported field."); return false; }
        TSet<FName> Selected;
        for (const auto& Value:*OperatorsAllowed)
        {
            FString Name;
            if (!Value || !Value->TryGetString(Name) || Name.IsEmpty() || Selected.Contains(FName(*Name)) ||
                !Operators.ContainsByPredicate([&](const auto& Op){return Op.OperatorId==FName(*Name);}))
            { Error=TEXT("Formal decisions must select distinct actual installed operators."); return false; }
            Selected.Add(FName(*Name));
        }
        for (const auto* List:{Required,Preferences}) for (const auto& Value:*List)
        {
            if (!Value || Value->Type!=EJson::Object) { Error=TEXT("Formal criteria must be exact typed evidence comparisons."); return false; }
            const auto Criterion=Value->AsObject(); FString Field,Comparison;
            if (Criterion->Values.Num()!=3 || !Criterion->TryGetStringField(TEXT("field"),Field) || Field.IsEmpty() ||
                !Criterion->TryGetStringField(TEXT("comparison"),Comparison) || !Criterion->HasField(TEXT("value")) ||
                (Comparison!=TEXT("equals") && Comparison!=TEXT("contains")))
            { Error=TEXT("Formal criteria compare actual evidence fields by exact equality or array membership."); return false; }
        }
    }
    TSet<FName> Events;
    for (FName Event:ObservedEventTypes)
    {
        const FString Name=Event.ToString();
        if (Event.IsNone() || Events.Contains(Event) || Name.StartsWith(TEXT("intelligence.")) ||
            Name==TEXT("world_strategic.timer_issued") || Name==TEXT("living_world.observation_completed"))
        { Error=TEXT("Intelligence subscriptions cannot recursively consume their own bookkeeping."); return false; }
        Events.Add(Event);
    }
    TSet<FOGEntityId> Perspectives;
    for (const auto& Id:PerspectiveEntities)
    { if (!Id.IsValid() || Perspectives.Contains(Id)) { Error=TEXT("Invalid intelligence perspective identity."); return false; } Perspectives.Add(Id); }
    if (Perspective!=EOGIntelligencePerspective::WorldAuthor && !WorldContextScopes.IsEmpty())
    { Error=TEXT("An individual intelligence cannot project hidden canonical World state."); return false; }
    if (bIncludeOwnSemanticMemories && (Perspective!=EOGIntelligencePerspective::Individual ||
        MaximumOwnSemanticMemories<=0 || MaximumOwnSemanticMemoryBytes<=0 ||
        (PerspectiveEntityKind!=TEXT("ruler") && PerspectiveEntityKind!=TEXT("protagonist") &&
         PerspectiveEntityKind!=TEXT("npc") && PerspectiveEntityKind!=TEXT("character_manifestation"))))
    { Error=TEXT("Private semantic memory requires an actual individual and bounded own-memory scope."); return false; }
    if (bIncludeOwnLearnedTechniques && (MaximumOwnTechniquesExamined<=0 || MaximumOwnTechniqueEvidenceBytes<=0 ||
        (PerspectiveEntityKind!=TEXT("ruler") && PerspectiveEntityKind!=TEXT("protagonist") &&
            PerspectiveEntityKind!=TEXT("npc") && PerspectiveEntityKind!=TEXT("character_manifestation"))))
    { Error=TEXT("Learned technique operands require the actual character perspective and explicit projection grants."); return false; }
    if (bIncludeOwnedDomainConcepts && (PerspectiveEntityKind!=TEXT("ruler") || MaximumDomainCoresExamined<=0 ||
        MaximumDomainConcepts<=0 || MaximumDomainContextBytes<=0))
    { Error=TEXT("Core Concept operands require the actual Ruler's canonical Domain authority and explicit projection grants."); return false; }
    if (bAllowDomainInquiries && (!bIncludeOwnedDomainConcepts || ExportedOperation.IsEmpty() || MaximumDomainInquiriesPerContext<=0 ||
        MaximumDomainCandidates<=0 || MaximumDomainSelectedInputs<=0 || MaximumDomainEvidenceBytes<=0))
    { Error=TEXT("Domain construction inquiry requires an operational export, actual controlled Concept context and explicit work/evidence grants."); return false; }
    if (!CombatModelFactKeys.IsEmpty())
    {
        if (ExportedOperation.IsEmpty() || MaximumCombatInquiriesPerContext<=0 || MaximumCombatScenarios<=0 ||
            MaximumCombatActions<=0 || MaximumCombatModelBytes<=0 || MaximumCombatExpansionUnits<=0 ||
            MaximumCombatOutcomeBytes<=0 || MaximumCombatLogEvents<=0)
        { Error=TEXT("Combat inquiries require an actual operational export and positive explicit CPU/evidence grants."); return false; }
        TSet<FName> ModelKeys;
        for (const FName Key:CombatModelFactKeys)
        {
            if (Key.IsNone() || ModelKeys.Contains(Key) || !ContextFactKeys.Contains(Key))
            { Error=TEXT("Combat inquiry models must be distinct actual knowledge keys already exposed to the responsibility."); return false; }
            ModelKeys.Add(Key);
        }
    }
    if (bIncludeOwnMilitaryContext && (Perspective!=EOGIntelligencePerspective::Individual ||
        PerspectiveEntityKind!=TEXT("ruler") || MaximumMilitaryArmiesExamined<=0 ||
        MaximumMilitaryArmies<=0 || MaximumMilitaryArmies>MaximumMilitaryArmiesExamined ||
        MaximumMilitaryEvidenceBytes<=0))
    { Error=TEXT("Commanded army context requires an individual Ruler and explicit bounded projection."); return false; }
    if ((bIncludeOwnedDispatchContext || bAllowDispatchInquiries) && PerspectiveEntityKind!=TEXT("ruler"))
    { Error=TEXT("Owned Dispatch reasoning requires the actual Ruler perspective."); return false; }
    if (bIncludeOwnedDispatchContext && (MaximumOwnedDispatchContext<=0 || MaximumOwnedDispatchParticipants<=0))
    { Error=TEXT("Owned Dispatch context requires a positive record projection grant."); return false; }
    if (bAllowDispatchInquiries && (ExportedOperation.IsEmpty() || !ContextContentSystems.Contains(TEXT("gathering_dispatch")) ||
        MaximumDispatchInquiriesPerContext<=0 || MaximumDispatchCandidates<=0 || MaximumDispatchParticipantSelections<=0 ||
        MaximumDispatchEvidenceBytes<=0))
    { Error=TEXT("Dispatch inquiry requires an actual export, projected semantic mission sources and explicit work/evidence grants."); return false; }
    if (bAllowDevelopmentInquiries && (ExportedOperation.IsEmpty() || !bIncludeOwnLearnedTechniques ||
        !ContextContentSystems.Contains(TEXT("character_advancement")) || MaximumDevelopmentInquiriesPerContext<=0 ||
        MaximumDevelopmentCandidates<=0 || MaximumDevelopmentSelectedInputs<=0 || MaximumDevelopmentEvidenceBytes<=0))
    { Error=TEXT("Construction inquiry requires actual own-technique knowledge, admitted development sources, an operational export and explicit work/evidence grants."); return false; }
    TSet<FName> Scopes;
    for (const auto& Scope:WorldContextScopes)
    {
        if (Scope.ScopeId.IsNone() || Scopes.Contains(Scope.ScopeId) || Scope.EntityKind.IsNone() ||
            Scope.EntityKind==TEXT("canonical_identity_link") || Scope.EntityKind==TEXT("canonical_identity_local") ||
            Scope.MaximumExamined<=0 || Scope.MaximumResults<=0 || Scope.MaximumResults>Scope.MaximumExamined ||
            !FOGStrategicRuleExecution::ValidatePredicate(Scope.RequirementsJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("A World context scope needs an actual entity kind, relevance predicate and bounded work grant."); return false; }
        Scopes.Add(Scope.ScopeId);
    }
    TSet<FName> Continuity;
    for (const auto& Rule:ContinuityRules)
    {
        if (Rule.RuleId.IsNone() || Rule.Kind.IsNone() || Rule.Meaning.IsEmpty() || Continuity.Contains(Rule.RuleId) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Rule.SupportedJson,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Rule.ContradictedJson,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Rule.ResolvedJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Continuity rules require distinct identities and actual canonical evidence predicates."); return false; }
        Continuity.Add(Rule.RuleId);
    }
    TSet<FName> Names;
    if (!AuthorshipRules.IsEmpty() && (AuthorshipScope.IsNone() || ExportedOperation.IsEmpty() ||
        MaximumAuthorshipRecords<=0 || MaximumAuthorshipBytes<=0))
    { Error=TEXT("Narrative authorship requires an operational source, shared causal scope and explicit work grants."); return false; }
    TSet<FName> Authorship;
    for (const auto& Rule:AuthorshipRules)
    {
        if (Rule.RuleId.IsNone() || Rule.Meaning.IsEmpty() || Authorship.Contains(Rule.RuleId) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Rule.AdmissionJson,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Rule.DisclosureJson,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Rule.PresentedKnowledgeJson,Error) ||
            (Rule.bTeachPresentedClaims && Rule.DocumentKinds.IsEmpty()))
        { if (Error.IsEmpty()) Error=TEXT("Narrative authority requires distinct installed laws and disclosure predicates."); return false; }
        if (Perspective!=EOGIntelligencePerspective::WorldAuthor &&
            (Rule.bAllowConstructedTruth || !Rule.FoundationValueJson.IsEmpty() || Rule.bAllowMetaphysicalAmbiguity))
        { Error=TEXT("Individual belief cannot establish concealed cosmological truth."); return false; }
        if (!Rule.FoundationValueJson.IsEmpty())
        {
            TSharedPtr<FJsonObject> Foundation;
            if (!Object(Rule.FoundationValueJson,Error) ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Rule.FoundationValueJson),Foundation) ||
                !Foundation || Foundation->Values.Num()!=1 || !Foundation->HasField(TEXT("value")))
            { Error=TEXT("A foundational assertion requires one exact source-owned value."); return false; }
        }
        for (const FName Kind:Rule.DocumentKinds)
            if (Kind!=TEXT("opening") && Kind!=TEXT("dialogue") && Kind!=TEXT("narration") && Kind!=TEXT("chronicle"))
            { Error=TEXT("Narrative document kind has no admitted native presentation consumer."); return false; }
        if (Rule.ClaimPredicates.Contains(NAME_None) || Rule.SubjectKinds.Contains(NAME_None))
        { Error=TEXT("Narrative claim predicates and actual subject kinds must be explicit."); return false; }
        TSet<FName> ChoiceCommands;
        for (const FName Command:Rule.PlayerChoiceCommands)
        {
            if (Rule.DocumentKinds.IsEmpty() || ChoiceCommands.Contains(Command) ||
                (Command!=TEXT("start_dialogue") && Command!=TEXT("choose_dialogue") && Command!=TEXT("accept_quest") &&
                 Command!=TEXT("complete_quest") && Command!=TEXT("resolve_quest_outcome") && Command!=TEXT("abandon_quest")))
            { Error=TEXT("Authored player choices require distinct existing narrative commands with source-owned mechanics."); return false; }
            ChoiceCommands.Add(Command);
        }
        Authorship.Add(Rule.RuleId);
    }
    for (const auto& Op:Operators)
    {
        if (Op.OperatorId.IsNone() || Names.Contains(Op.OperatorId) || Op.Meaning.IsEmpty() || Op.Effects.IsEmpty() ||
            !FOGStrategicRuleExecution::ValidatePredicate(Op.RequirementsJson,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Op.PostconditionsJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Intelligence gameplay operators need distinct IDs, meaning and canonical pre/postconditions."); return false; }
        if (!OGKnownInvention::ValidateTemplate(*this,Op,Error)) return false;
        Names.Add(Op.OperatorId); TSet<FName> Slots;
        for (const auto& Slot:Op.Slots)
        {
            if (Slot.bAllowCommandedArmy && (!bIncludeOwnMilitaryContext || Slot.EntityKind!=TEXT("army") ||
                Slot.bAllowOwnedManifestation || Slot.bAllowControlledCore || Slot.bAllowOwnMemory ||
                Slot.bAllowPerspective || !Slot.KnowledgeFactKeys.IsEmpty()))
            { Error=TEXT("A commanded army role binds only the issuing Ruler's projected directly commanded armies."); return false; }
            if (Slot.bAllowOwnMemory || Slot.EntityKind==TEXT("semantic_memory"))
            { Error=TEXT("Semantic memories require an ordered own-memory party operand."); return false; }
            if (Slot.bAllowOwnedManifestation && !bIncludeOwnedDispatchContext)
            { Error=TEXT("An owned Manifestation role requires the actual current owner command-context projection."); return false; }
            if (Slot.bAllowControlledCore && (!bIncludeOwnedDomainConcepts || Slot.EntityKind!=TEXT("domain_core")))
            { Error=TEXT("A controlled Core role requires the exact current Domain authority projection."); return false; }
            if (Slot.Name.IsNone() || Slot.EntityKind.IsNone() || Slots.Contains(Slot.Name) ||
                Slot.Name==TEXT("actor") || Slot.Name==TEXT("cause"))
            { Error=TEXT("Intelligence participant slots must have distinct typed names outside reserved actor/cause bindings."); return false; }
            Slots.Add(Slot.Name);
        }
        for (const auto& Slot:Op.PartySlots)
        {
            if (Slot.bAllowCommandedArmy && (!bIncludeOwnMilitaryContext || Slot.EntityKind!=TEXT("army") ||
                Slot.bAllowOwnedManifestation || Slot.bAllowControlledCore || Slot.bAllowOwnMemory ||
                Slot.bAllowPerspective || !Slot.KnowledgeFactKeys.IsEmpty()))
            { Error=TEXT("A commanded army role binds only the issuing Ruler's projected directly commanded armies."); return false; }
            if (Slot.bAllowOwnMemory!=(Slot.EntityKind==TEXT("semantic_memory")) ||
                (Slot.bAllowOwnMemory && (!bIncludeOwnSemanticMemories || Slot.bAllowOwnedManifestation ||
                 Slot.bAllowPerspective || !Slot.KnowledgeFactKeys.IsEmpty())))
            { Error=TEXT("A memory selection may only bind this individual's projected accessible semantic memories."); return false; }
            if (Slot.Name.IsNone() || Slot.EntityKind.IsNone() || Slots.Contains(Slot.Name) ||
                Slot.Name==TEXT("actor") || Slot.Name==TEXT("cause") || Slot.bAllowControlledCore ||
                Slot.MinimumSelections<0 || Slot.MaximumSelections<=0 || Slot.MinimumSelections>Slot.MaximumSelections ||
                (Slot.bAllowOwnedManifestation && (!bIncludeOwnedDispatchContext || Slot.EntityKind!=TEXT("character_manifestation"))))
            { Error=TEXT("Party operands require distinct typed roles, current participant authority and explicit ordered selection bounds."); return false; }
            Slots.Add(Slot.Name);
        }
        for (const auto& Slot:Op.ConceptSlots)
        {
            const auto* Core=Op.Slots.FindByPredicate([&](const auto& Value){return Value.Name==Slot.CoreSlot;});
            if (!bIncludeOwnedDomainConcepts || Slot.Name.IsNone() || Slots.Contains(Slot.Name) ||
                Slot.Name==TEXT("actor") || Slot.Name==TEXT("cause") || !Core || !Core->bAllowControlledCore ||
                Slot.MinimumSelections<0 || Slot.MaximumSelections<=0 || Slot.MinimumSelections>Slot.MaximumSelections)
            { Error=TEXT("Concept operands require distinct roles, an actual controlled Core binding and source-owned input bounds."); return false; }
            TSet<FOGContentId> Concepts;
            for (const auto& Id:Slot.AllowedConcepts)
            {
                if (!Id.IsValid() || Concepts.Contains(Id))
                { Error=TEXT("An admitted Concept role requires distinct actual identities."); return false; }
                Concepts.Add(Id);
            }
            Slots.Add(Slot.Name);
        }
        for (const auto& Slot:Op.ContentSlots)
        {
            if (Slot.Name.IsNone() || Slot.DefinitionSystem.IsNone() || Slots.Contains(Slot.Name) ||
                (Slot.bFromCausalAdmissionOnly && Perspective!=EOGIntelligencePerspective::WorldAuthor) ||
                Slot.Name==TEXT("actor") || Slot.Name==TEXT("cause") || !ContextContentSystems.Contains(Slot.DefinitionSystem) ||
                Slot.MinimumSelections<0 || Slot.MaximumSelections<=0 || Slot.MinimumSelections>Slot.MaximumSelections)
            { Error=TEXT("Intelligence content roles require distinct names and an explicitly projected installed definition system."); return false; }
            Slots.Add(Slot.Name);
        }
        for (const auto& Slot:Op.TechniqueSlots)
        {
            if (!bIncludeOwnLearnedTechniques || Slot.Name.IsNone() || Slots.Contains(Slot.Name) ||
                Slot.Name==TEXT("actor") || Slot.Name==TEXT("cause") || Slot.MinimumSelections<0 ||
                Slot.MaximumSelections<=0 || Slot.MinimumSelections>Slot.MaximumSelections)
            { Error=TEXT("Technique roles require explicit own learned context, distinct names and source-owned selection bounds."); return false; }
            TSet<FName> Roles; TSet<FOGContentId> Skills;
            for (FName Role:Slot.NativeRoles)
            {
                if ((Role!=TEXT("active") && Role!=TEXT("ultimate") && Role!=TEXT("passive")) || Roles.Contains(Role))
                { Error=TEXT("A learned technique selector requires distinct actual native roles."); return false; }
                Roles.Add(Role);
            }
            for (const auto& Skill:Slot.AllowedSkills)
            {
                if (!Skill.IsValid() || Skills.Contains(Skill))
                { Error=TEXT("A learned technique selector requires distinct source skill identities."); return false; }
                Skills.Add(Skill);
            }
            Slots.Add(Slot.Name);
        }
        for (const auto& Effect:Op.Effects)
            if (Effect.Kind.IsNone() || !Object(Effect.PayloadJson,Error))
            { if (Error.IsEmpty()) Error=TEXT("Intelligence operator effect is malformed."); return false; }
    }
    for (FName Op:DeterministicFallback)
    {
        const auto* Found=Operators.FindByPredicate([&](const auto& O){return O.OperatorId==Op;});
        if (!Found || !Found->Slots.IsEmpty() || !Found->PartySlots.IsEmpty() || !Found->ContentSlots.IsEmpty() || !Found->TechniqueSlots.IsEmpty() || !Found->ConceptSlots.IsEmpty())
        { Error=TEXT("A deterministic fallback may use only installed operators with unambiguous fixed participants."); return false; }
    }
    if (!ExportedOperation.IsEmpty())
    {
        if (!Source(AsterionSource) || !Object(TrustedKeysJson,Error))
        { Error=TEXT("Asterion intelligence requires exact owned source bytes, namespace, revision and trusted public keys."); return false; }
        TSet<FString> Pins; Pins.Add(AsterionSource.Namespace+TEXT("@")+AsterionSource.Revision);
        for (const auto& S:KnowledgeSources)
        {
            const FString Pin=S.Namespace+TEXT("@")+S.Revision;
            if (!Source(S) || Pins.Contains(Pin)) { Error=TEXT("Asterion knowledge dependency is invalid or duplicated."); return false; }
            Pins.Add(Pin);
        }
        TSet<FName> Roles;
        for (const auto& Role:OperativeRoles)
        {
            if (Role.Role.IsNone() || Roles.Contains(Role.Role) || Role.Operation.IsEmpty() || Role.Interface.IsEmpty() ||
                !KnowledgeSources.ContainsByPredicate([&](const auto& S){return S.Namespace==Role.Namespace && S.Revision==Role.Revision;}))
            { Error=TEXT("An operative competence requires a distinct role and an exact retained external source/export contract."); return false; }
            if (OperativeRoles.ContainsByPredicate([&](const auto& Other)
                { return Other.Role!=Role.Role && Other.Namespace==Role.Namespace && Other.Revision==Role.Revision &&
                    Other.Operation==Role.Operation; }))
            { Error=TEXT("Independent operative roles cannot attest their own result through the same retained export."); return false; }
            Roles.Add(Role.Role);
        }
    }
    else if (DeterministicFallback.IsEmpty() || !OperativeRoles.IsEmpty())
    { Error=TEXT("An intelligence responsibility needs an actual operator or an explicit limited fallback."); return false; }
    TSet<FName> QueryKeys; int64 QueryPhases=1;
    for (const auto& Query:KnowledgeQueries)
    {
        TSharedPtr<FJsonObject> Request; FString Operation,Namespace,Revision;
        if (ExportedOperation.IsEmpty() || Query.Key.IsNone() || QueryKeys.Contains(Query.Key) || Query.MaximumPages<=0 ||
            !Object(Query.RequestJson,Error) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Query.RequestJson),Request) ||
            !Request->TryGetStringField(TEXT("operation"),Operation) ||
            (Operation!=TEXT("get") && Operation!=TEXT("scan") && Operation!=TEXT("traverse")) ||
            (Operation!=TEXT("scan") && Query.MaximumPages!=1))
        { Error=TEXT("Operational knowledge requests must be distinct supported read-only SDK queries with bounded continuation."); return false; }
        if (Request->TryGetStringField(TEXT("namespace"),Namespace) && Namespace!=AsterionSource.Namespace)
        {
            if (!Request->TryGetStringField(TEXT("revision"),Revision) || !KnowledgeSources.ContainsByPredicate(
                [&](const auto& Source){return Source.Namespace==Namespace && Source.Revision==Revision;}))
            { Error=TEXT("Operational knowledge queries require an exact retained root or dependency revision."); return false; }
        }
        QueryKeys.Add(Query.Key); QueryPhases+=Query.MaximumPages;
    }
    if (QueryPhases>ExecutionWork || QueryPhases>ExecutionReadBytes || QueryPhases>ExecutionOutputBytes || QueryPhases>ExecutionBranches)
    { Error=TEXT("The intelligence execution grant cannot cover its admitted query phases."); return false; }
    FOGAsterionExecutionGrant Grant;
    Grant.Work=ExecutionWork; Grant.ReadBytes=ExecutionReadBytes; Grant.OutputBytes=ExecutionOutputBytes;
    Grant.MemoryBytes=ExecutionMemoryBytes; Grant.Depth=ExecutionDepth; Grant.Branches=ExecutionBranches;
    return Grant.Validate(Error);
}
