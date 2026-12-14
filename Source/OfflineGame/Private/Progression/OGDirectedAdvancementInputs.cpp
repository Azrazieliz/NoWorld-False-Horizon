#include "OGDirectedAdvancement.h"
#include "OGCharacterAdvancementInternal.h"
#include "Progression/OGSkillSynthesisDefinition.h"

using namespace OGAdvancement;

namespace OGDirectedInputs
{
using FRole=FOGDirectedRole;
using EKind=FOGDirectedRole::EKind;

bool Intersect(TArray<FRole>& Roles,FRole&& Next,FString& Error)
{
    if (Next.Slot.IsNone()) return false;
    auto* Prior=Roles.FindByPredicate([&](const auto& Role){return Role.Slot==Next.Slot &&
        (Role.Kind==EKind::Constituent)==(Next.Kind==EKind::Constituent);});
    if (!Prior) { Roles.Add(MoveTemp(Next)); return true; }
    if (Prior->Kind!=Next.Kind || Prior->Factor!=Next.Factor)
    { Error=TEXT("Two advancement operations require incompatible inputs in the same role."); return false; }
    Prior->Minimum=FMath::Max(Prior->Minimum,Next.Minimum);
    Prior->Maximum=FMath::Min(Prior->Maximum,Next.Maximum);
    Prior->bAllowRepeat&=Next.bAllowRepeat;
    Prior->Candidates.RemoveAll([&](const auto& A){return !Next.Candidates.ContainsByPredicate(
        [&](const auto& B){return A.Id==B.Id && A.Constituent==B.Constituent;});});
    if (Prior->Maximum<Prior->Minimum)
    { Error=TEXT("Two advancement operations require incompatible group sizes."); return false; }
    return true;
}

bool BuildFactorRole(const TArray<FOGFactorInstanceRecord>& Factors,const FOGEntityId& Subject,int64 Tick,
    const FOGContentId& Factor,const FOGContentId& Substance,FName Name,FRole& Role,FString& Error)
{
    Role.Slot=Name; Role.Factor=Factor;
    for (const auto& Row:Factors)
    {
        if (Row.FactorId!=Factor || Row.OwnerEntityId!=Subject) continue;
        TSharedPtr<FJsonObject> State; int64 Observed=Row.AcquiredWorldTick; FString Existing;
        if (!DevelopmentObject(Row.StateJson,State,Error) ||
            !Integer(State,TEXT("development_observed_world_tick_exact"),Observed,Row.AcquiredWorldTick) ||
            !Row.FactorInstanceId.IsValid() || Row.AcquiredWorldTick<0 || Observed<Row.AcquiredWorldTick || Observed>Tick)
        { if (Error.IsEmpty()) Error=TEXT("A Factor input is not current."); return false; }
        if (Substance.IsValid() && (!State->TryGetStringField(TEXT("substance_id"),Existing) ||
            FOGContentId(Existing)!=Substance)) continue;
        auto& C=Role.Candidates.AddDefaulted_GetRef(); C.Id=Row.FactorId; C.Constituent=Row.FactorInstanceId;
        C.Acquired=Row.AcquiredWorldTick; C.Purity=Row.PurityBps; C.Maturity=Row.MaturityBps;
        C.Completeness=Row.CompletenessBps;
    }
    return true;
}

bool SynthesisRoles(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGContentId& Source,
    int64 Tick,const TArray<FOGEntitySkillRecord>& Skills,TArray<FRole>& Out,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Grammar=Library?Cast<UOGSkillSynthesisDefinition>(Library->Resolve(UOGSkillSynthesisDefinition::SystemId(),Source)):nullptr;
    if (!Grammar || Grammar->DefinitionId!=Source || !Grammar->ValidateDefinition(Error)) return false;
    for (const auto& Slot:Grammar->Slots)
    {
        FRole Role; Role.Slot=Slot.SlotId; Role.Minimum=Slot.MinimumInputs;
        Role.Maximum=Slot.MaximumInputs; Role.bAllowRepeat=Slot.bAllowRepeatedInputs;
        if (Slot.Source==EOGSkillSynthesisInput::InstalledPrimitive)
        {
            Role.Kind=EKind::Primitive;
            for (const auto& Choice:Slot.PrimitiveChoices)
                Role.Candidates.AddDefaulted_GetRef().Id=Choice.Id;
        }
        else
        {
            Role.Kind=EKind::Learned;
            for (const auto& Row:Skills)
            {
                if (!Slot.AllowedLearnedSkills.IsEmpty() && !Slot.AllowedLearnedSkills.Contains(Row.SkillId)) continue;
                if (Row.OwnerEntityId!=Subject || Row.LearnedWorldTick<0 || Row.LearnedWorldTick>Tick ||
                    (!Slot.RequiredLearnedState.IsNone() && Slot.RequiredLearnedState!=Row.CurrentState)) continue;
                bool Earned=false;
                if (!FOGCharacterProgressionService::ReadSkillStateAt(Store,Row,Row.CurrentState,Tick,Earned,Error)) return false;
                if (!Earned) continue;
                auto& C=Role.Candidates.AddDefaulted_GetRef(); C.Id=Row.SkillId; C.Acquired=Row.LearnedWorldTick;
            }
        }
        if (!Intersect(Out,MoveTemp(Role),Error)) return false;
    }
    return true;
}

void BindSkill(const FOGEntitySkillRecord& Row,FJsonObject& Out)
{
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("state"),Row.CurrentState.ToString());
    Data->SetStringField(TEXT("profile"),Row.DevelopmentStateJson);
    PutInteger(Data,TEXT("earned"),Row.LearnedWorldTick);
    if (Row.bHasStateObservedWorldTick) PutInteger(Data,TEXT("observed"),Row.StateObservedWorldTick);
    Out.SetObjectField(Row.SkillId.ToString(),Data);
}

void BindFactor(const FOGFactorInstanceRecord& Row,FJsonObject& Out)
{
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("factor"),Row.FactorId.ToString());
    Data->SetStringField(TEXT("source"),Row.SourceEntityId.ToString());
    Data->SetStringField(TEXT("profile"),Row.StateJson);
    Data->SetNumberField(TEXT("purity"),Row.PurityBps);
    Data->SetNumberField(TEXT("maturity"),Row.MaturityBps);
    Data->SetNumberField(TEXT("completeness"),Row.CompletenessBps);
    Data->SetNumberField(TEXT("expression"),Row.ExpressionWeightBps);
    PutInteger(Data,TEXT("acquired"),Row.AcquiredWorldTick);
    Out.SetObjectField(Row.FactorInstanceId.ToString(),Data);
}
}

bool FOGDirectedAdvancement::CollectInputs(IOGWorldStore& Store,const UOGCharacterAdvancementDefinition& Rule,
    const FOGCharacterAdvancementRequest& Request,int64 Tick,TArray<FOGDirectedRole>& Out,
    bool& Complete,FJsonObject& Evidence,FString& Error)
{
    using namespace OGDirectedInputs;
    using E=EOGCharacterAdvancementOperation;
    Complete=true; Out.Reset();
    TArray<FOGEntitySkillRecord> Skills; TArray<FOGFactorInstanceRecord> Factors;
    const bool UsesSkills=Rule.Operations.ContainsByPredicate([](const auto& Op)
        {return Op.Kind==E::Skill || Op.Kind==E::SkillInvention;});
    const bool UsesFactors=Rule.Operations.ContainsByPredicate([](const auto& Op){return Op.Kind==E::Factor;});
    if ((UsesSkills && !Store.ListEntitySkills(Request.SubjectId,Skills,Error)) ||
        (UsesFactors && !Store.ListFactorInstancesByOwner(Request.SubjectId,Factors,Error))) return false;

    auto FactorProof=MakeShared<FJsonObject>(),SkillProof=MakeShared<FJsonObject>();
    for (const auto& Op:Rule.Operations)
    {
        if (Op.Kind==E::Factor)
        {
            FRole Product;
            if (!BuildFactorRole(Factors,Request.SubjectId,Tick,Op.Id,Op.SubstanceId,Op.InputSelection,Product,Error)) return false;
            if (!Op.InputSelection.IsNone())
            {
                if (!Intersect(Out,MoveTemp(Product),Error)) return false;
            }
            else
            {
                // The executor has no unreviewed tie-breaker for a target
                // without a selection slot. Do not silently invent one here.
                if (Product.Candidates.Num()>1 || (Op.bRequireExisting && Product.Candidates.IsEmpty())) Complete=false;
                for (const auto& C:Product.Candidates)
                {
                    const auto* Row=Factors.FindByPredicate([&](const auto& F){return F.FactorInstanceId==C.Constituent;});
                    if (!Row) return false;
                    BindFactor(*Row,*FactorProof);
                }
            }
            for (const auto& Parent:Op.ParentFactors)
            {
                FRole Role;
                if (!BuildFactorRole(Factors,Request.SubjectId,Tick,Parent,{},FName(*Parent.ToString()),Role,Error) ||
                    !Intersect(Out,MoveTemp(Role),Error)) return false;
            }
        }
        if (Op.Kind==E::SkillInvention && !SynthesisRoles(Store,Request.SubjectId,Op.NativeDefinition.Id,Tick,Skills,Out,Error)) return false;
        if (Op.Kind==E::Skill)
        {
            const auto* Existing=Skills.FindByPredicate([&](const auto& S){return S.SkillId==Op.Id;});
            if ((Op.bRequireExisting && !Existing) || (!Op.RequiredState.IsNone() &&
                (!Existing || Existing->CurrentState!=Op.RequiredState))) Complete=false;
            if (Existing) BindSkill(*Existing,*SkillProof);
            for (const auto& Id:Op.InputSkills)
                if (const auto* Prior=Skills.FindByPredicate([&](const auto& S){return S.SkillId==Id;}))
                    BindSkill(*Prior,*SkillProof);
        }
    }
    int32 ConsumedFactors=0,ConsumedGroups=0;
    for (auto& Role:Out)
    {
        Role.Candidates.Sort([](const auto& A,const auto& B)
            { return A.Id!=B.Id?A.Id.ToString()<B.Id.ToString():A.Constituent.ToString()<B.Constituent.ToString(); });
        if (Role.Kind==EKind::Constituent)
        {
            if (const auto* Selection=Request.Selections.Find(Role.Slot))
            {
                ++ConsumedFactors;
                const auto Index=Role.Candidates.IndexOfByPredicate([&](const auto& C){return C.Constituent==*Selection;});
                const auto* Row=Factors.FindByPredicate([&](const auto& R){return R.FactorInstanceId==*Selection;});
                if (!Row || Index==INDEX_NONE)
                { Error=TEXT("A selected Factor is no longer owned or compatible."); return false; }
                BindFactor(*Row,*FactorProof); Role.Selected.Add(Index);
            }
        }
        else if (const auto* Selection=Request.SkillInputSequences.Find(Role.Slot))
        {
            ++ConsumedGroups;
            for (const auto& Id:*Selection)
            {
                const int32 Index=Role.Candidates.IndexOfByPredicate([&](const auto& C){return C.Id==Id;});
                if (Index==INDEX_NONE || (!Role.bAllowRepeat && Role.Selected.Contains(Index)) || Role.Selected.Num()>=Role.Maximum)
                { Error=TEXT("A selected technique no longer satisfies its source group."); return false; }
                Role.Selected.Add(Index);
                if (Role.Kind==EKind::Learned)
                {
                    const auto* Learned=Skills.FindByPredicate([&](const auto& Row){return Row.SkillId==Id;});
                    if (!Learned) return false;
                    BindSkill(*Learned,*SkillProof);
                }
            }
        }
        if (Role.Selected.Num()<Role.Minimum || Role.Selected.Num()>Role.Maximum) Complete=false;
    }
    // The touch review uses groups for scalar and variable slots alike.
    // Legacy scalar inputs are still handled by the original command reader.
    if (ConsumedFactors!=Request.Selections.Num() || ConsumedGroups!=Request.SkillInputSequences.Num() ||
        !Request.SkillInputs.IsEmpty())
    { Error=TEXT("The reviewed development cannot accept additional input roles."); return false; }
    Evidence.SetObjectField(TEXT("input_skills"),SkillProof);
    Evidence.SetObjectField(TEXT("input_factors"),FactorProof);
    return true;
}
