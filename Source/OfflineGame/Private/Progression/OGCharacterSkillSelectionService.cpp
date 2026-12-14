#include "Progression/OGCharacterSkillSelectionService.h"
#include "OGCharacterAdvancementInternal.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "Misc/SecureHash.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGCombatResourceDefinition.h"

using namespace OGAdvancement;

namespace
{
TSharedPtr<FJsonObject> SelectionRequest(const FOGCharacterSkillSelectionRequest& Request)
{
    auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("actor_id"),Request.ActorId.ToString());
    Value->SetStringField(TEXT("subject_id"),Request.SubjectId.ToString());
    TArray<FOGContentId> Keys; Request.Selections.GetKeys(Keys);
    Keys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> Selections;
    for (const auto& Key:Keys)
    {
        auto Selection=MakeShared<FJsonObject>(); Selection->SetStringField(TEXT("skill_id"),Key.ToString());
        Selection->SetBoolField(TEXT("selected"),Request.Selections.FindChecked(Key));
        Selections.Add(MakeShared<FJsonValueObject>(Selection));
    }
    Value->SetArrayField(TEXT("selections"),Selections); return Value;
}
bool Learner(IOGWorldStore& Store,const FOGEntityId& Actor,const FOGEntityId& Subject,int64 Tick,FString& Error)
{
    if (!Actor.IsValid() || !Subject.IsValid() || Tick<0)
    { Error=TEXT("Skill selection requires an actual directing actor, learner and current chronology."); return false; }
    FOGCharacterAdvancementRequest Request; Request.ActorId=Actor; Request.SubjectId=Subject; FName Kind;
    if (!CurrentIndividual(Store,Request,Tick,Kind,Error)) return false;
    if (Kind!=TEXT("ruler") && Kind!=TEXT("protagonist") && Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation"))
    { Error=TEXT("Only an actual independently existing character can select learned techniques."); return false; }
    return true;
}
bool InstalledNative(const FOGNativeLearnedSkillIntegration& Integration,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) { Error=TEXT("Skill selection requires the published native definition library."); return false; }
    if (Integration.Role==TEXT("passive"))
    {
        const auto* Passive=Cast<UOGNativeCombatPassive>(Library->Resolve(Integration.Definition.System,Integration.Definition.Id));
        if (Integration.Definition.System!=TEXT("passive") || !Passive || !Passive->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("The learned passive has no installed executable source."); return false; }
    }
    else
    {
        const auto* Ability=Cast<UOGNativeCombatAbility>(Library->Resolve(Integration.Definition.System,Integration.Definition.Id));
        if ((Integration.Role!=TEXT("active") && Integration.Role!=TEXT("ultimate")) ||
            Integration.Definition.System!=TEXT("ability") || !Ability || !Ability->ValidateInstalled(Error))
        { if (Error.IsEmpty()) Error=TEXT("The learned active technique has no installed executable source."); return false; }
    }
    for (const auto& Reference:Integration.Resources)
    {
        const auto* Resource=Cast<UOGCombatResourceDefinition>(Library->Resolve(Reference.System,Reference.Id));
        if (Reference.System!=TEXT("combat_resource") || !Resource || !Resource->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("The selected learned technique lacks its actual native resource."); return false; }
    }
    return true;
}
}

bool FOGCharacterSkillSelectionService::ListChoices(const FOGEntityId& Actor,const FOGEntityId& Subject,int64 Tick,
    TArray<FOGCharacterSkillSelectionChoice>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!Learner(Store,Actor,Subject,Tick,Error)) return false;
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Subject,Skills,Error)) return false;
    Skills.Sort([](const auto& A,const auto& B){return A.SkillId.ToString()<B.SkillId.ToString();});
    for (const auto& Skill:Skills)
    {
        FOGCharacterSkillSelectionChoice Choice; Choice.SkillId=Skill.SkillId; Choice.LearnedState=Skill.CurrentState;
        Choice.bSynthesized=FOGCharacterSkillSynthesisService::IsSynthesisRecord(Skill);
        if (Choice.bSynthesized)
        {
            if (!FOGCharacterSkillSynthesisService::ReadRecord(Store,Skill,Tick,Host,Choice.Synthesized,Error)) return false;
            if (!Choice.Synthesized.GetSkillId().IsValid()) continue;
        }
        else
        {
            if (!FOGCharacterAdvancementService::ReadNativeSkillIntegration(Store,Skill,Tick,Choice.Integration,Error)) return false;
            if (!Choice.Integration.Definition.Id.IsValid()) continue;
            if (!InstalledNative(Choice.Integration,Error)) return false;
        }
        Out.Add(MoveTemp(Choice));
    }
    return true;
}

bool FOGCharacterSkillSelectionService::ReadPlayerReview(const FOGEntityId& Actor,const FOGEntityId& Subject,
    int64 Tick,FOGPlayerTechniqueReview& Out,FString& Error) const
{
    Out={}; Error.Reset();
    bool Found=false;
    FOGEntityId Local,Controlled;
    FOGCharacterManifestationRecord Copy;
    auto* Library=UOGDefinitionLibrary::Get();
    if (!IsInGameThread() || !Library || !Actor.IsValid() || !Subject.IsValid() || Tick<0 ||
        !FOGGate12LocalRulerBootstrap::TryLoad(Store,Found,Local,Error,&Controlled) || !Found ||
        Local!=Actor || Controlled!=Subject ||
        !FOGGate12LocalRulerBootstrap::ReadSelectableWorldManifestation(Store,Actor,{},Subject,Tick,Copy,Error) ||
        Copy.OwningRulerId!=Actor)
    {
        if (Error.IsEmpty()) Error=TEXT("Technique review requires the current local Ruler and selected owned body.");
        return false;
    }

    FOGPlayerTechniqueReview Review;
    Review.Actor=Actor; Review.Subject=Subject; Review.Identity=Copy.IdentityId; Review.Version=Copy.ActiveVersionId;
    Review.LibraryRevision=Library->GetRevision();
    TArray<FOGCharacterSkillSelectionChoice> Sources;
    FOGCharacterEffectiveKitProjection Kit;
    if (!ListChoices(Actor,Subject,Tick,Sources,Error) ||
        !FOGCharacterEffectiveKit::Resolve(Store,Subject,Copy.IdentityId,Copy.ActiveVersionId,Tick,Host,Kit,Error)) return false;
    Review.Active=Kit.Skills.ActiveSkills;
    Review.Passive=Kit.Skills.PassiveSkills;
    Review.Ultimates=Kit.Skills.GetUltimateSkills();

    // Do not store a second kit. Compare the effective-kit service's own
    // retained source evidence, omitting only the advancing observation time.
    // The fingerprint detects review drift, never grants selection authority.
    TSharedPtr<FJsonObject> Evidence;
    FString Observed;
    if (!Read(Kit.AuthorityJson,Evidence,Error) ||
        !Evidence->TryGetStringField(TEXT("world_tick_exact"),Observed) || Observed!=LexToString(Tick))
    { Error=TEXT("The current kit has no matching observation."); return false; }
    Evidence->RemoveField(TEXT("world_tick_exact"));
    Evidence->SetStringField(TEXT("actor"),Actor.ToString());
    Evidence->SetStringField(TEXT("build_name"),Copy.BuildLabel);
    Evidence->SetStringField(TEXT("source_revision"),LexToString(Review.LibraryRevision));
    auto BindRole=[&](const TCHAR* Field,const TArray<FOGContentId>& Ordered)
    {
        TArray<TSharedPtr<FJsonValue>> Ids;
        for (const auto& Skill:Ordered) Ids.Add(MakeShared<FJsonValueString>(Skill.ToString()));
        Evidence->SetArrayField(Field,Ids);
    };
    BindRole(TEXT("active"),Review.Active);
    BindRole(TEXT("passive"),Review.Passive);
    BindRole(TEXT("ultimates"),Review.Ultimates);
    TArray<TSharedPtr<FJsonValue>> Options;
    TSet<FOGContentId> Learned;
    for (const auto& Source:Sources)
    {
        FOGPlayerTechniqueChoice Choice;
        Choice.SkillId=Source.SkillId; Choice.LearnedState=Source.LearnedState;
        Choice.bInvented=Source.bSynthesized;
        FOGEntityId Receipt;
        if (Source.bSynthesized)
        {
            const auto& Item=Source.Synthesized;
            Choice.NativeId=Item.GetSkillId(); Choice.Role=Item.Role; Choice.Replaces=Item.ReplacesSkillId;
            Choice.bSelected=Item.bSelected; Choice.bSelectable=Item.bOwnerSelectable;
            Choice.InventedName=Item.DisplayName; Choice.InventedDescription=Item.Description;
            Receipt=Item.ReceiptId;
        }
        else
        {
            const auto& Item=Source.Integration;
            Choice.NativeId=Item.Definition.Id; Choice.Role=Item.Role; Choice.Replaces=Item.ReplacesSkillId;
            Choice.bSelected=Item.bSelected; Choice.bSelectable=Item.bOwnerSelectable;
            Receipt=Item.SourceReceiptId;
        }
        if (!Choice.SkillId.IsValid() || !Choice.NativeId.IsValid() || !Receipt.IsValid() ||
            Learned.Contains(Choice.SkillId))
        { Error=TEXT("A learned option is not bound to one exact issued skill."); return false; }
        Learned.Add(Choice.SkillId);
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("skill"),Choice.SkillId.ToString());
        Row->SetStringField(TEXT("native"),Choice.NativeId.ToString());
        Row->SetStringField(TEXT("state"),Choice.LearnedState.ToString());
        Row->SetStringField(TEXT("role"),Choice.Role.ToString());
        Row->SetStringField(TEXT("replaces"),Choice.Replaces.ToString());
        Row->SetStringField(TEXT("learning"),Receipt.ToString());
        Row->SetBoolField(TEXT("selected"),Choice.bSelected);
        Row->SetBoolField(TEXT("selectable"),Choice.bSelectable);
        Row->SetBoolField(TEXT("invented"),Choice.bInvented);
        Options.Add(MakeShared<FJsonValueObject>(Row));
        Review.Choices.Add(MoveTemp(Choice));
    }
    Evidence->SetArrayField(TEXT("options"),Options);
    if (UOGDefinitionLibrary::Get()!=Library || Library->GetRevision()!=Review.LibraryRevision)
    { Error=TEXT("Technique sources changed while reading the current kit."); return false; }
    const FString Json=Write(Evidence);
    if (Json.IsEmpty()) { Error=TEXT("Could not retain the current kit evidence."); return false; }
    const FTCHARToUTF8 Bytes(*Json);
    uint8 Digest[20];
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
    Review.Witness=BytesToHex(Digest,20).ToLower();
    Out=MoveTemp(Review);
    return true;
}

bool FOGCharacterSkillSelectionService::Execute(const FOGCharacterSkillSelectionRequest& Request,int64 Tick,
    bool& Applied,FString& Error)
{
    Applied=false; Error.Reset();
    if (!Request.ActorId.IsValid() || !Request.SubjectId.IsValid() || !Request.RequestId.IsValid() || Tick<0 || Request.Selections.IsEmpty())
    { Error=TEXT("Skill selection requires a nonempty exact command for an actual learner."); return false; }
    for (const auto& Selection:Request.Selections)
        if (!Selection.Key.IsValid()) { Error=TEXT("Skill selection contains an invalid learned technique identity."); return false; }
    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(Request.RequestId,Found,Previous,Error)) return false;
    auto Command=SelectionRequest(Request);
    if (Found)
    {
        TSharedPtr<FJsonObject> Payload; const TSharedPtr<FJsonObject>* Recorded=nullptr;
        if (Previous.EventType!=TEXT("character.skill_selection_changed") || Previous.PrimaryEntity!=Request.SubjectId ||
            !Read(Previous.PayloadJson,Payload,Error) || !Payload->TryGetObjectField(TEXT("request"),Recorded) || Write(*Recorded)!=Write(Command))
        { Error=TEXT("This skill selection request ID already belongs to a different canonical command."); return false; }
        Applied=true; return true;
    }
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    if (!Learner(Store,Request.ActorId,Request.SubjectId,Tick,Error)) return false;
    if (KitBoundary)
    {
        FOGCharacterKitBoundaryReadiness Boundary;
        if (!KitBoundary(Request.SubjectId,Tick,Boundary,Error)) return false;
        if (!Boundary.bAvailable) { Error=Boundary.Reason; return false; }
    }
    else if (!FOGCombatVitalityService(Store).RequireOutsideCommittedEncounter(Request.SubjectId,Error)) return false;
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Request.SubjectId,Skills,Error)) return false;
    TArray<FOGContentId> Keys; Request.Selections.GetKeys(Keys);
    Keys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<FOGEntitySkillRecord> Next;
    TArray<TSharedPtr<FJsonValue>> Outcomes; TArray<FOGEntityId> Related={Request.ActorId};
    for (const auto& SkillId:Keys)
    {
        const auto* Existing=Skills.FindByPredicate([&](const auto& Skill){return Skill.SkillId==SkillId;});
        if (!Existing) { Error=TEXT("Skill selection cannot acquire a technique that this individual has not learned."); return false; }
        FOGEntityId LearningReceipt; bool PreviouslySelected=false; UOGReusableDefinition* Source=nullptr;
        if (FOGCharacterSkillSynthesisService::IsSynthesisRecord(*Existing))
        {
            FOGSynthesizedSkillProjection Synthesis;
            if (!FOGCharacterSkillSynthesisService::ReadRecord(Store,*Existing,Tick,Host,Synthesis,Error)) return false;
            if (!Synthesis.GetSkillId().IsValid() || !Synthesis.bOwnerSelectable)
            { Error=TEXT("The original technique is unavailable or its authored expression is not owner-selectable."); return false; }
            LearningReceipt=Synthesis.ReceiptId; PreviouslySelected=Synthesis.bSelected;
            auto* Library=UOGDefinitionLibrary::Get();
            Source=Library?Cast<UOGSkillSynthesisDefinition>(Library->Resolve(Synthesis.Grammar.System,Synthesis.Grammar.Id)):nullptr;
        }
        else
        {
            FOGNativeLearnedSkillIntegration Integration;
            if (!FOGCharacterAdvancementService::ReadNativeSkillIntegration(Store,*Existing,Tick,Integration,Error)) return false;
            if (!Integration.Definition.Id.IsValid() || !Integration.bOwnerSelectable)
            { Error=TEXT("The technique is unavailable or its authored native expression is not owner-selectable."); return false; }
            if (!InstalledNative(Integration,Error)) return false;
            LearningReceipt=Integration.SourceReceiptId; PreviouslySelected=Integration.bSelected;
            Source=Definition(Integration.SourceDefinitionId,Error);
        }
        TSharedPtr<FJsonObject> Provenance;
        if (!Source || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Source,Host,Provenance,Error)) return false;
        auto Choice=MakeShared<FJsonObject>(); Choice->SetBoolField(TEXT("selected"),Request.Selections.FindChecked(SkillId));
        Choice->SetStringField(TEXT("selection_receipt_id"),Request.RequestId.ToString());
        Choice->SetStringField(TEXT("learning_receipt_id"),LearningReceipt.ToString()); PutInteger(Choice,TEXT("world_tick"),Tick);
        auto Record=*Existing; TSharedPtr<FJsonObject> State;
        if (!DevelopmentObject(Record.DevelopmentStateJson,State,Error)) return false;
        State->SetObjectField(TEXT("native_selection"),Choice); Record.DevelopmentStateJson=Write(State); Next.Add(MoveTemp(Record));
        auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("skill_id"),SkillId.ToString());
        Outcome->SetBoolField(TEXT("previously_selected"),PreviouslySelected); Outcome->SetObjectField(TEXT("selection"),Choice);
        Outcome->SetObjectField(TEXT("learning_source_provenance"),Provenance); Outcomes.Add(MakeShared<FJsonValueObject>(Outcome));
        Related.AddUnique(LearningReceipt);
    }
    auto Result=MakeShared<FJsonObject>(); Result->SetObjectField(TEXT("request"),Command);
    Result->SetStringField(TEXT("actor_id"),Request.ActorId.ToString()); Result->SetStringField(TEXT("subject_id"),Request.SubjectId.ToString());
    Result->SetArrayField(TEXT("selections"),Outcomes);
    // The resulting kit resolves against this exact selection receipt inside the
    // same transaction. Any incompatible composition rolls back every selection.
    if (!Emit(Store,Request.RequestId,TEXT("character.skill_selection_changed"),Request.SubjectId,Tick,Result,Related,Error)) return false;
    for (const auto& Skill:Next)
    {
        FOGSkillProvenanceRecord Proof; Proof.OwnerEntityId=Request.SubjectId; Proof.SkillId=Skill.SkillId;
        Proof.SourceKind=TEXT("native_skill_selection"); Proof.SourceContentOrEntityId=Request.RequestId.ToString(); Proof.SourceWorldTick=Tick;
        if (!FOGCharacterProgressionService(Store,Host).LearnSkill(Skill,{Proof},Error)) return false;
    }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Request.SubjectId,Found,Copy,Error)) return false;
    if (Found)
    {
        FOGCharacterEffectiveKitProjection Kit;
        if (!FOGCharacterEffectiveKit::Resolve(Store,Request.SubjectId,Copy.IdentityId,Copy.ActiveVersionId,Tick,Host,Kit,Error)) return false;
    }
    if (!Transaction.Commit()) return false;
    Applied=true; return true;
}
