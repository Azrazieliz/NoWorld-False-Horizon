#include "UI/OGNativeDomainConceptPresentation.h"
#include "UI/OGNativeUiContent.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGSovereigntyService.h"
#include "../World/OGSovereigntyJson.h"

namespace
{
FText SourceLabel(FName Kind,const FOGContentId& Id,const TCHAR* Unavailable)
{
    FOGNativeUiLabel Label;
    return UOGNativeUiContentDefinition::FindLabel(Kind,Id,Label)?Label.Label:FText::FromString(Unavailable);
}
FString StatName(EOGNativeEffectStat Stat)
{
    switch (Stat)
    {
    case EOGNativeEffectStat::Attack:return TEXT("Attack");
    case EOGNativeEffectStat::Defense:return TEXT("Defense");
    case EOGNativeEffectStat::Speed:return TEXT("Speed");
    case EOGNativeEffectStat::CritRate:return TEXT("Critical chance");
    case EOGNativeEffectStat::CritDamage:return TEXT("Critical damage");
    case EOGNativeEffectStat::CritRateResistance:return TEXT("Critical chance resistance");
    case EOGNativeEffectStat::CritDamageResistance:return TEXT("Critical damage resistance");
    case EOGNativeEffectStat::Hit:return TEXT("Hit chance");
    case EOGNativeEffectStat::Dodge:return TEXT("Dodge chance");
    case EOGNativeEffectStat::BlockRate:return TEXT("Block chance");
    case EOGNativeEffectStat::BlockReduction:return TEXT("Block reduction");
    case EOGNativeEffectStat::DefensePenetration:return TEXT("Defense penetration");
    case EOGNativeEffectStat::DamageDealt:return TEXT("Damage dealt");
    case EOGNativeEffectStat::DamageTaken:return TEXT("Damage taken");
    case EOGNativeEffectStat::TrueDamageResistance:return TEXT("True damage resistance");
    }
    return TEXT("Attribute unavailable");
}
FString SignedAmount(int32 Value,bool Percent)
{
    FNumberFormattingOptions Format; Format.SetMaximumFractionalDigits(Percent?2:0);
    return (Value>0?FString(TEXT("+")):FString())+FText::AsNumber(Percent?Value/100.0:Value,&Format).ToString();
}
}

const FOGNativeDomainConceptChoice* FOGNativeDomainConceptSource::Find(const FOGContentId& Id) const
{ return Concepts.FindByPredicate([&](const auto& Value){return Value.Id==Id;}); }

bool FOGNativeDomainConceptPresentation::ReadSource(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGDomainConceptConstructionRequest& Request,int64 Tick,
    TSharedPtr<FOGNativeDomainConceptSource>& Out,FString& Error)
{
    Out.Reset(); Error.Reset(); FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || Tick<0 || Store.IsWriteTransactionActive() || !Request.ActorId.IsValid() ||
        !Request.CoreId.IsValid() || !Request.OperationId.IsValid() || !Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("The Concept editor requires actual current Core authority and source identities."); return false; }
    bool Found=false; FOGDomainCoreRecord Core;
    if (!Store.TryReadDomainCore(Request.CoreId,Found,Core,Error)) return false;
    if (!Found || Core.CoreId!=Request.CoreId || Core.CreatedWorldTick<0 || Core.CreatedWorldTick>Tick || !Core.ControllerRulerId.IsValid())
    { Error=TEXT("The selected Core is unavailable at the current chronology."); return false; }
    FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Core.TerritoryId,Tick,Control,Error)) return false;
    bool Allowed=Control.EffectiveRulerIds.Contains(Core.ControllerRulerId) && Core.ControllerRulerId==Request.ActorId;
    if (!Allowed && Control.EffectiveRulerIds.Contains(Core.ControllerRulerId) &&
        !FOGSovereigntyService(Store).HasDelegatedPermission(Request.ActorId,Core.ControllerRulerId,
            Core.TerritoryId,TEXT("domain"),Tick,Allowed,Error)) return false;
    if (!Allowed) { Error=TEXT("The selected Core is outside current Domain construction authority."); return false; }
    FOGDomainCoreInspection Inspection;
    if (!FOGDomainManagement::Inspect(Store,Host,Request.ActorId,Request.CoreId,Tick,Inspection,Error)) return false;
    const auto* Operation=Inspection.Operations.FindByPredicate([&](const auto& Value){return Value.OperationId==Request.OperationId;});
    if (!Operation || Operation->ConceptSynthesis.System!=UOGDomainConceptSynthesisDefinition::SystemId() ||
        !Operation->ConceptSynthesis.Id.IsValid() || Operation->bAutonomous || Operation->Kind!=EOGDomainOperationKind::TransformConcept)
    { Error=TEXT("The selected action has no explicit Concept construction source."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Profile=Library?Cast<UOGDomainProfileDefinition>(Library->Resolve(UOGDomainProfileDefinition::SystemId(),Inspection.ProfileId)):nullptr;
    auto* Constructor=Library?Cast<UOGDomainConceptSynthesisDefinition>(Library->Resolve(Operation->ConceptSynthesis.System,Operation->ConceptSynthesis.Id)):nullptr;
    if (!Profile || !Constructor || !Profile->ValidateDefinition(Error) || !Constructor->ValidateDefinition(Error) ||
        !Constructor->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error))
    { if (Error.IsEmpty()) Error=TEXT("The construction's exact installed source is unavailable."); return false; }
    auto Candidate=MakeShared<FOGNativeDomainConceptSource>(); TSharedPtr<FJsonObject> ProfileProof,ConstructorProof;
    TUniquePtr<FOGDefinitionConsumerLease> ProfileConsumer,ConstructorConsumer;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Profile,Host,ProfileProof,Error,&ProfileConsumer) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Constructor,Host,ConstructorProof,Error,&ConstructorConsumer)) return false;
    Candidate->Consumers.Add(MoveTemp(ProfileConsumer)); Candidate->Consumers.Add(MoveTemp(ConstructorConsumer));
    Candidate->ActorId=Request.ActorId; Candidate->CoreId=Request.CoreId; Candidate->TargetId=Request.TargetId;
    Candidate->TerritoryId=Core.TerritoryId; Candidate->OperationId=Request.OperationId;
    Candidate->ProfileId=Inspection.ProfileId; Candidate->ConstructorId=Constructor->DefinitionId;
    Candidate->OperationTitle=SourceLabel(TEXT("domain_operation"),Request.OperationId,TEXT("Concept construction · name unavailable"));
    Candidate->ProfileTitle=SourceLabel(TEXT("domain_profile"),Inspection.ProfileId,TEXT("Profile name unavailable"));
    Candidate->ConstructorTitle=SourceLabel(UOGDomainConceptSynthesisDefinition::SystemId(),Constructor->DefinitionId,TEXT("Construction source name unavailable"));
    FOGNativeUiLabel ConstructorLabel;
    if (UOGNativeUiContentDefinition::FindLabel(UOGDomainConceptSynthesisDefinition::SystemId(),Constructor->DefinitionId,ConstructorLabel))
        Candidate->Description=ConstructorLabel.Description;
    Candidate->GradeGroup=Constructor->GradeSourceGroup; Candidate->GradeOccurrence=Constructor->GradeSourceOccurrence;
    Candidate->InputResultState=Constructor->InputResultState; Candidate->MaximumInputs=Constructor->MaximumConceptInputs;
    for (const auto& Concept:Inspection.Concepts)
    {
        TSharedPtr<FJsonObject> State;
        if (Concept.CoreId!=Request.CoreId || !Concept.ConceptId.IsValid() || Concept.Grade<0 ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Concept.StateJson,Error) || !OGSovereigntyJson::Read(Concept.StateJson,State,Error)) return false;
        FString Status=TEXT("active");
        if (State->HasField(TEXT("state")) && !State->TryGetStringField(TEXT("state"),Status)) return false;
        if (Status!=TEXT("active")) continue;
        if (State->HasField(TEXT("updated_world_tick")))
        {
            FString Text; int64 Updated=0;
            if (!State->TryGetStringField(TEXT("updated_world_tick"),Text) || !LexTryParseString(Updated,*Text) ||
                Updated<0 || Text!=LexToString(Updated)) return false;
            if (Updated>Tick) continue;
        }
        FOGNativeDomainConceptChoice Choice; Choice.Id=Concept.ConceptId; Choice.Grade=Concept.Grade;
        FOGNativeUiLabel Label;
        if (UOGNativeUiContentDefinition::FindLabel(TEXT("concept"),Concept.ConceptId,Label))
        { Choice.Title=Label.Label; Choice.Description=Label.Description; Choice.bHasTitle=true; }
        else for (const TCHAR* Field:{TEXT("display_name"),TEXT("name")})
        {
            FString Name;
            if (State->TryGetStringField(Field,Name) && !Name.TrimStartAndEnd().IsEmpty() && Name!=Concept.ConceptId.ToString())
            { Choice.Title=FText::FromString(Name.TrimStartAndEnd()); Choice.bHasTitle=true; break; }
        }
        Candidate->Concepts.Add(MoveTemp(Choice));
    }
    Candidate->Concepts.Sort([](const auto& A,const auto& B)
    { const int32 Order=A.Title.CompareTo(B.Title); return Order?Order<0:A.Id.ToString()<B.Id.ToString(); });
    for (int32 Index=0;Index<Constructor->Groups.Num();++Index)
    {
        const auto& Rule=Constructor->Groups[Index]; FOGNativeDomainConceptGroup Group;
        Group.Name=Rule.Name; Group.Minimum=Rule.MinimumInputs; Group.Maximum=Rule.MaximumInputs;
        Group.bStats=Rule.bIncludeStatEffects; Group.bRules=Rule.bIncludeRuleEffects;
        Group.bCapabilities=Rule.bIncludeCapabilities; Group.bCommands=Rule.bIncludeRulerCommands;
        // A source-specific display address; no group identifier is fallback text.
        const FOGContentId LabelId(Constructor->DefinitionId.ToString()+TEXT("/groups/")+Rule.Name.ToString().ToLower());
        FOGNativeUiLabel Label;
        if (UOGNativeUiContentDefinition::FindLabel(TEXT("domain_concept_group"),LabelId,Label))
        { Group.Title=Label.Label; Group.Description=Label.Description; }
        else Group.Title=FText::FromString(FString::Printf(TEXT("Input group %d · name unavailable"),Index+1));
        for (const auto& Concept:Candidate->Concepts)
            if (Rule.AllowedConcepts.IsEmpty() || Rule.AllowedConcepts.Contains(Concept.Id)) Group.Choices.Add(Concept.Id);
        Candidate->Groups.Add(MoveTemp(Group));
    }
    auto Witness=MakeShared<FJsonObject>(); Witness->SetStringField(TEXT("core"),Inspection.SourceWitness);
    Witness->SetObjectField(TEXT("profile"),ProfileProof); Witness->SetObjectField(TEXT("constructor"),ConstructorProof);
    const FString Json=OGSovereigntyJson::Write(Witness); const FTCHARToUTF8 Bytes(*Json); uint8 Digest[20];
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest); Candidate->Witness=BytesToHex(Digest,20).ToLower();
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("The selected Core or construction source changed during inspection."); return false; }
    Out=MoveTemp(Candidate); return true;
}

bool FOGNativeDomainConceptPresentation::ValidateSelection(const FOGNativeDomainConceptSource& Source,
    const TMap<FName,TArray<FOGContentId>>& Inputs,FString& PlayerReason)
{
    PlayerReason.Reset(); TSet<FOGContentId> Chosen; int64 Count=0;
    for (const auto& Pair:Inputs) if (!Source.Groups.ContainsByPredicate([&](const auto& Group){return Group.Name==Pair.Key;}))
    { PlayerReason=TEXT("The input groups changed. Clear the inputs and choose from the current groups."); return false; }
    for (const auto& Group:Source.Groups)
    {
        const auto* Values=Inputs.Find(Group.Name); const int32 Number=Values?Values->Num():0;
        if (Number<Group.Minimum || Number>Group.Maximum)
        { PlayerReason=TEXT("Choose the required number of inputs in each group."); return false; }
        Count+=Number;
        if (Count>Source.MaximumInputs) { PlayerReason=TEXT("This selection exceeds the current construction's supported input allowance."); return false; }
        if (!Values) continue;
        for (const auto& Id:*Values)
        {
            const auto* Choice=Source.Find(Id);
            if (!Choice || !Choice->bHasTitle || !Group.Choices.Contains(Id))
            { PlayerReason=TEXT("A selected Concept or its display source is no longer available. Remove it and choose a current input."); return false; }
            if (Chosen.Contains(Id)) { PlayerReason=TEXT("Each Concept can be selected once across all groups."); return false; }
            Chosen.Add(Id);
        }
    }
    const auto* Grade=Inputs.Find(Source.GradeGroup);
    if (!Grade || !Grade->IsValidIndex(Source.GradeOccurrence))
    { PlayerReason=TEXT("Select the input that supplies the resulting grade."); return false; }
    return true;
}
FString FOGNativeDomainConceptPresentation::InputFate(FName State)
{
    if (State==TEXT("active")) return TEXT("The contributing Concepts remain active.");
    if (State==TEXT("suppressed")) return TEXT("The contributing Concepts become suppressed; their history is retained.");
    if (State==TEXT("lost")) return TEXT("The contributing Concepts become lost; their history is retained.");
    return TEXT("The effect on contributing Concepts is unavailable.");
}
void FOGNativeDomainConceptPresentation::DescribeResult(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
    const FOGDomainConstructionReview& Review,TArray<FString>& Lines)
{
    Lines.Reset();
    if (!Review.bMayRequest || !Review.Construction.Power || !Review.Construction.Power->Definition.Get()) return;
    const auto* Power=Review.Construction.Power->Definition.Get(); auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return;
    const auto DescribeEffect=[&](const FOGDefinitionReference& Ref,bool Stats)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Library->Resolve(Ref.System,Ref.Id)); FOGNativeUiLabel Label;
        FString Title;
        if (UOGNativeUiContentDefinition::FindLabel(TEXT("effect"),Ref.Id,Label)) Title=Label.Label.ToString();
        else if (Effect && !Effect->Specification.DisplayName.IsEmpty()) Title=Effect->Specification.DisplayName.ToString();
        if (Title.IsEmpty()) { Lines.Add(Stats?TEXT("Attribute effect name unavailable"):TEXT("Domain rule name unavailable")); return; }
        Lines.Add(Title); if (!Label.Description.IsEmpty()) Lines.Add(Label.Description.ToString());
        if (!Effect || !Stats) return;
        for (const auto& Modifier:Effect->Specification.Modifiers)
        {
            const bool Percent=Modifier.Stat!=EOGNativeEffectStat::Attack && Modifier.Stat!=EOGNativeEffectStat::Defense && Modifier.Stat!=EOGNativeEffectStat::Speed;
            if (Modifier.Flat) Lines.Add(StatName(Modifier.Stat)+TEXT(" · ")+SignedAmount(Modifier.Flat,Percent)+(Percent?TEXT(" percentage points"):TEXT("")));
            if (Modifier.AdditiveMultiplierBps) Lines.Add(StatName(Modifier.Stat)+TEXT(" · ")+SignedAmount(Modifier.AdditiveMultiplierBps,true)+TEXT("% of its base value"));
        }
    };
    for (const auto& Effect:Power->StatEffects) DescribeEffect(Effect,true);
    for (const auto& Effect:Power->RuleEffects) DescribeEffect(Effect,false);
    for (FName Capability:Power->GrantedCapabilities)
    {
        FOGContentId Id(Capability.ToString()); if (!Id.IsValid()) Id=FOGContentId(TEXT("capability:")+Capability.ToString().ToLower());
        Lines.Add(SourceLabel(TEXT("capability"),Id,TEXT("Capability name unavailable")).ToString());
    }
    for (const auto& Ref:Power->RulerCommands)
    {
        const auto* Command=Cast<UOGRulerTurnCommand>(Library->Resolve(Ref.System,Ref.Id)); bool Known=false; FString Error;
        if (!Command || !Command->IsKnownTo(Store,Ruler,Tick,Known,Error) || !Known)
        { Lines.Add(TEXT("Ruler command details unavailable")); continue; }
        FOGNativeUiLabel Label;
        if (UOGNativeUiContentDefinition::FindLabel(TEXT("ruler_turn_command"),Ref.Id,Label))
        { Lines.Add(Label.Label.ToString()); if (!Label.Description.IsEmpty()) Lines.Add(Label.Description.ToString()); }
        else Lines.Add(Command->DisplayName.IsEmpty()?TEXT("Ruler command name unavailable"):Command->DisplayName.ToString());
    }
    Lines.Add(TEXT("These powers retain their recipient and Authority conditions. Availability is checked when they are used."));
}
