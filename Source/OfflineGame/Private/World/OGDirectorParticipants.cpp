#include "OGDirectorParticipants.h"
#include "World/OGWorldDirectorService.h"
#include "World/OGCharacterWorldStateService.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "OGIndividualProvenance.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace OGDirectorParticipants
{
namespace
{
constexpr const TCHAR* Algorithm=TEXT("noworld.director.present_roles.v1");
using FObject=TSharedPtr<FJsonObject>;

bool Parse(const FString& Text,FObject& Object,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { if (Error.IsEmpty()) Error=TEXT("Director participation requires an unambiguous object."); return false; }
    return true;
}
bool Predicate(const FObject& Parent,const TCHAR* Key,FObject& Out,FString& Error)
{
    const FObject* Value=nullptr; FString Text;
    if (!Parent->TryGetObjectField(Key,Value) || !Value || !*Value ||
        !FJsonSerializer::Serialize(Value->ToSharedRef(),TJsonWriterFactory<>::Create(&Text)) ||
        !FOGStrategicRuleExecution::ValidatePredicate(Text,Error))
    { if (Error.IsEmpty()) Error=TEXT("Director participation requires an explicit eligibility predicate."); return false; }
    Out=*Value; return true;
}
FOGEntityId Entity(const FObject& O,const TCHAR* Name)
{
    FString Text; FGuid Id;
    if (!O || !O->TryGetStringField(Name,Text) || !FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Id) ||
        FOGEntityId(Id).ToString()!=Text) return {};
    return FOGEntityId(Id);
}
bool ReadRole(const FObject& O,FRole& Out,FString& Error)
{
    FString Content;
    if (!O || !O->TryGetStringField(TEXT("binding"),Out.Name) || Out.Name.Len()>=NAME_SIZE ||
        !Out.Name.StartsWith(TEXT("role_"),ESearchCase::CaseSensitive) || Out.Name.Len()<=5 ||
        !O->TryGetStringField(TEXT("system"),Out.System) ||
        (Out.System!=TEXT("individual_origin") && Out.System!=TEXT("character_version")) ||
        !O->TryGetStringField(TEXT("content_id"),Content) || !FOGContentId(Content).IsValid())
    { Error=TEXT("A live Director role requires a distinct role_ binding and an exact individual origin or character Version."); return false; }
    for (const TCHAR Ch:Out.Name)
        if (!(Ch>=TEXT('a') && Ch<=TEXT('z')) && !(Ch>=TEXT('0') && Ch<=TEXT('9')) && Ch!=TEXT('_'))
        { Error=TEXT("Role bindings use unambiguous lowercase letters, digits and underscores."); return false; }
    Out.Content=FOGContentId(Content);
    return Predicate(O,TEXT("eligible"),Out.Eligible,Error);
}
bool ResolveLocation(IOGWorldStore& Store,FOGStrategicRuleContext& C,FString& Error)
{
    if (C.LocationId.IsValid()) return true;
    bool Found=false; FOGLocationRecord Location;
    if (!Store.TryReadLocation(C.SubjectId,Found,Location,Error)) return false;
    if (Found && Location.LocationId==C.SubjectId) C.LocationId=C.SubjectId;
    return true;
}

struct FParticipant
{
    FOGEntityId Id,Life,Owner;
    FOGContentId Identity;
    FObject Evidence;
};

bool Assess(IOGWorldStore& Store,const FRole& Role,const FOGEntityId& Candidate,
    const FOGStrategicRuleContext& Base,FParticipant& Out,FString& Error)
{
    Out={};
    if (!Candidate.IsValid() || !Base.LocationId.IsValid()) return true;
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Candidate,Found,Presence,Error)) return false;
    if (!Found || Presence.EntityId!=Candidate || Presence.LocationId!=Base.LocationId ||
        Presence.UpdatedWorldTick<0 || Presence.UpdatedWorldTick>Base.WorldTick) return true;
    const bool Origin=Role.System==TEXT("individual_origin");
    const FName Kind=Origin?FName(TEXT("npc")):FName(TEXT("character_manifestation"));
    FName Current; FString Raw; int64 Revision=0;
    if (!Store.TryReadEntity(Candidate,Found,Current,Raw,Revision,Error)) return false;
    if (!Found || Current!=Kind) return true;
    FObject State; if (!Parse(Raw,State,Error)) return false;
    if (State->HasField(TEXT("diagnosticFixture"))) return true;
    FOGWorldIndividualView Person;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Candidate,Base.WorldTick,Person,Error)) return false;
    if (!Person.bAvailable || !Person.LifeId.IsValid() || Person.LocationId!=Base.LocationId) return true;
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    if (Origin)
    {
        if (Person.OriginDefinitionId!=Role.Content ||
            !Cast<UOGWorldIndividualOriginDefinition>(Library->Resolve(UOGWorldIndividualOriginDefinition::SystemId(),Role.Content))) return true;
    }
    else
    {
        FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Candidate,Found,Copy,Error)) return false;
        if (!Found || Copy.ManifestationId!=Candidate || !Copy.OwningRulerId.IsValid() ||
            !Copy.IsLiveLifecycle() || Copy.ActiveVersionId!=Role.Content || Copy.AcquisitionWorldTick<0 ||
            Copy.AcquisitionWorldTick>Base.WorldTick) return true;
        const auto* Version=Cast<UOGCharacterVersionAsset>(Library->Resolve(TEXT("character_version"),Role.Content));
        if (!Version || Version->Version.VersionId!=Role.Content || Version->Version.IdentityId!=Copy.IdentityId) return true;
        if (!Store.ValidateOwnedVersionIdentity(Role.Content,Copy.IdentityId,Error)) return false;
        Out.Identity=Copy.IdentityId;
    }
    // A role is tested independently, with the candidate as 'target'. Joint
    // requirements (including relationships between roles) remain on the phase.
    FOGStrategicRuleContext Trial=Base;
    Trial.TargetId=Candidate; Trial.Bindings.Add(FName(*Role.Name),Candidate); Trial.Evidence=MakeShared<FJsonObject>();
    bool Fits=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Role.Eligible,Trial,Fits,Error)) return false;
    if (!Fits) return true;
    Out.Id=Candidate; Out.Life=Person.LifeId; Out.Owner=Person.ContractRulerId; Out.Evidence=Trial.Evidence;
    Out.Evidence->SetStringField(TEXT("entity_revision"),LexToString(Revision));
    Out.Evidence->SetStringField(TEXT("presence_tick"),LexToString(Presence.UpdatedWorldTick));
    return true;
}

// Walk one complete rotation of the existing UUID keyset. A seed changes
// tie order only. It never gives an ineligible individual a chance to act.
bool VisitCandidates(IOGWorldStore& Store,const FOGEntityId& Location,const FRole& Role,int64 Seed,
    TFunctionRef<bool(const FOGEntityId&,bool&)> Visit,FString& Error)
{
    const auto Key=FString(Algorithm)+TEXT(":")+LexToString(Seed)+TEXT(":")+Role.Name;
    FGuid Guid;
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Guid)) return false;
    const FOGEntityId Pivot(Guid);
    const FName Kind=Role.System==TEXT("individual_origin")?FName(TEXT("npc")):FName(TEXT("character_manifestation"));
    for (int32 Pass=0;Pass<(Pivot.IsValid()?2:1);++Pass)
    {
        FOGEntityId After=Pass==0?Pivot:FOGEntityId();
        for (;;)
        {
            TArray<FOGEntityId> Page; FOGEntityId Next;
            if (!Store.ListPresentEntityIdsPage(Location,Kind,After,128,Page,Next,Error)) return false;
            for (const auto& Person:Page)
            {
                if (Pass==1 && Person.ToString()>Pivot.ToString()) return true;
                bool More=true; if (!Visit(Person,More)) return false;
                if (!More) return true;
            }
            if (!Next.IsValid()) break;
            if (Page.IsEmpty() || Page.Last()!=Next || (After.IsValid() && Next.ToString()<=After.ToString()))
            { Error=TEXT("Director participant cursor failed to advance."); return false; }
            After=Next;
        }
    }
    return true;
}

// Augmenting paths, not a greedy first match: an otherwise unique eligible
// person may have been claimed by an earlier less restrictive role. Search
// retains only occupied roles and one candidate page, not a population graph.
bool Assign(IOGWorldStore& Store,const FPlan& Plan,const FOGStrategicRuleContext& C,int64 Seed,
    TArray<FParticipant>& Assigned,bool& Complete,FString& Error)
{
    Complete=false; Assigned.SetNum(Plan.Roles.Num());
    TMap<FOGEntityId,int32> Occupied;
    for (int32 Root=0;Root<Plan.Roles.Num();++Root)
    {
        TArray<int32> Queue; Queue.Add(Root);
        TMap<int32,int32> Parent; Parent.Add(Root,INDEX_NONE);
        TMap<int32,FParticipant> Incoming;
        int32 FreeFor=INDEX_NONE; FParticipant Free;
        for (int32 Index=0;Index<Queue.Num() && FreeFor==INDEX_NONE;++Index)
        {
            const int32 Slot=Queue[Index];
            if (!VisitCandidates(Store,C.LocationId,Plan.Roles[Slot],Seed,[&](const FOGEntityId& Candidate,bool& More)
            {
                const int32* Taken=Occupied.Find(Candidate);
                if (Taken && Parent.Contains(*Taken)) return true;
                FParticipant Option;
                if (!Assess(Store,Plan.Roles[Slot],Candidate,C,Option,Error)) return false;
                if (!Option.Id.IsValid()) return true;
                if (!Taken)
                {
                    Free=MoveTemp(Option); FreeFor=Slot; More=false;
                }
                else
                {
                    Parent.Add(*Taken,Slot); Incoming.Add(*Taken,MoveTemp(Option)); Queue.Add(*Taken);
                }
                return true;
            },Error)) return false;
        }
        if (FreeFor==INDEX_NONE) return true;
        for (int32 Slot=FreeFor;Slot!=INDEX_NONE;Slot=Parent.FindChecked(Slot))
        {
            Occupied.Add(Free.Id,Slot); Assigned[Slot]=MoveTemp(Free);
            if (Slot!=Root) Free=MoveTemp(Incoming.FindChecked(Slot));
        }
    }
    Complete=true; return true;
}
}

bool ReadPlan(const UOGWorldStrategicEventDefinition& D,FPlan& Plan,FString& Error)
{
    Plan={}; FObject Root;
    if (!Parse(D.EligibilityJson,Root,Error)) return false;
    if (!Root->HasField(TEXT("roles")) && !Root->HasField(TEXT("scope_eligible")))
    {
        Plan.ScopeEligible=Root;
        return FOGStrategicRuleExecution::ValidatePredicate(D.EligibilityJson,Error);
    }
    const TArray<TSharedPtr<FJsonValue>>* Roles=nullptr;
    if (!D.TemplateId.IsValid() || !D.ReleaseContentId.IsEmpty() || Root->Values.Num()!=2 ||
        !Root->TryGetArrayField(TEXT("roles"),Roles) || Roles->IsEmpty() ||
        !Predicate(Root,TEXT("scope_eligible"),Plan.ScopeEligible,Error))
    { if (Error.IsEmpty()) Error=TEXT("Live Director participation is opt-in for admitted systemic templates, not a sealed-content release."); return false; }
    TSet<FName> Names;
    for (const auto& Value:*Roles)
    {
        FRole Role;
        if (!Value || Value->Type!=EJson::Object || Value->AsObject()->Values.Num()!=4 ||
            !ReadRole(Value->AsObject(),Role,Error) || Names.Contains(FName(*Role.Name)) ||
            !D.Participants.ContainsByPredicate([&](const FOGDefinitionReference& Ref)
                { return Ref.System==FName(*Role.System) && Ref.Id==Role.Content; }))
        { if (Error.IsEmpty()) Error=TEXT("Every distinct role must name an exact admitted participant reference."); return false; }
        Names.Add(FName(*Role.Name)); Plan.Roles.Add(MoveTemp(Role));
    }
    return true;
}

bool Select(IOGWorldStore& Store,const FPlan& Plan,int64 Seed,FOGStrategicRuleContext& C,
    bool& Eligible,FObject& Selection,FString& Error)
{
    Selection.Reset(); Eligible=false;
    if (!Plan.Roles.IsEmpty() && !ResolveLocation(Store,C,Error)) return false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Plan.ScopeEligible,C,Eligible,Error)) return false;
    if (!Eligible || Plan.Roles.IsEmpty()) return true;
    if (!C.LocationId.IsValid()) { Eligible=false; return true; }
    TArray<FParticipant> Chosen;
    if (!Assign(Store,Plan,C,Seed,Chosen,Eligible,Error)) return false;
    if (!Eligible) { C.Evidence->SetBoolField(TEXT("roles_satisfied"),false); return true; }
    Selection=MakeShared<FJsonObject>();
    Selection->SetStringField(TEXT("algorithm"),Algorithm);
    Selection->SetStringField(TEXT("seed_i64"),LexToString(Seed));
    Selection->SetStringField(TEXT("scope_id"),C.SubjectId.ToString());
    Selection->SetStringField(TEXT("location_id"),C.LocationId.ToString());
    Selection->SetStringField(TEXT("owner_id"),C.ActorId.ToString());
    Selection->SetObjectField(TEXT("scope_eligible"),Plan.ScopeEligible);
    TArray<TSharedPtr<FJsonValue>> Roles; auto Evidence=MakeShared<FJsonObject>();
    for (int32 I=0;I<Plan.Roles.Num();++I)
    {
        const auto& R=Plan.Roles[I]; const auto& P=Chosen[I];
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("binding"),R.Name);
        Row->SetStringField(TEXT("system"),R.System); Row->SetStringField(TEXT("content_id"),R.Content.ToString());
        Row->SetObjectField(TEXT("eligible"),R.Eligible); Row->SetStringField(TEXT("entity_id"),P.Id.ToString());
        Row->SetStringField(TEXT("life_id"),P.Life.ToString()); Row->SetStringField(TEXT("contract_ruler_id"),P.Owner.ToString());
        if (P.Identity.IsValid()) Row->SetStringField(TEXT("identity_id"),P.Identity.ToString());
        Roles.Add(MakeShared<FJsonValueObject>(Row));
        C.Bindings.Add(FName(*R.Name),P.Id); Evidence->SetObjectField(R.Name,P.Evidence);
    }
    C.Evidence->SetObjectField(TEXT("selected_participants"),Evidence);
    Selection->SetArrayField(TEXT("roles"),Roles);
    return true;
}

bool Recheck(IOGWorldStore& Store,const FObject& Selection,bool FirstPhase,
    FOGStrategicRuleContext& C,bool& Eligible,FString& Error)
{
    Eligible=!Selection;
    if (!Selection) return true;
    if (!ResolveLocation(Store,C,Error)) return false;
    if (Entity(Selection,TEXT("owner_id"))!=C.ActorId || Entity(Selection,TEXT("scope_id"))!=C.SubjectId ||
        !C.LocationId.IsValid() || Entity(Selection,TEXT("location_id"))!=C.LocationId) return true;
    if (FirstPhase)
    {
        FObject Scope; bool StillEligible=false;
        if (!Predicate(Selection,TEXT("scope_eligible"),Scope,Error) ||
            !FOGStrategicRuleExecution::Evaluate(Store,Scope,C,StillEligible,Error)) return false;
        if (!StillEligible) return true;
    }
    const TArray<TSharedPtr<FJsonValue>>* Roles=nullptr;
    if (!Selection->TryGetArrayField(TEXT("roles"),Roles) || Roles->IsEmpty())
    { Error=TEXT("The retained Director selection has no roles."); return false; }
    TMap<FName,FOGEntityId> Bindings; TSet<FOGEntityId> Selected; auto Evidence=MakeShared<FJsonObject>();
    for (const auto& Item:*Roles)
    {
        FRole Role;
        if (!Item || Item->Type!=EJson::Object || !ReadRole(Item->AsObject(),Role,Error)) return false;
        const auto Row=Item->AsObject(); const auto Id=Entity(Row,TEXT("entity_id")); const FName Name(*Role.Name);
        if (!Id.IsValid() || Bindings.Contains(Name) || Selected.Contains(Id) || C.Bindings.Contains(Name))
        { Error=TEXT("A retained Director role is duplicated or aliases a gameplay authority."); return false; }
        FParticipant Current;
        if (!Assess(Store,Role,Id,C,Current,Error)) return false;
        FString Identity;
        if (Current.Id!=Id || Entity(Row,TEXT("life_id"))!=Current.Life ||
            Entity(Row,TEXT("contract_ruler_id"))!=Current.Owner ||
            (Current.Identity.IsValid() && (!Row->TryGetStringField(TEXT("identity_id"),Identity) ||
                Identity!=Current.Identity.ToString()))) return true;
        Bindings.Add(Name,Id); Selected.Add(Id); Evidence->SetObjectField(Role.Name,Current.Evidence);
    }
    C.Evidence->SetObjectField(TEXT("current_participants"),Evidence);
    C.Bindings.Append(Bindings);
    Eligible=true;
    return true;
}

void Project(const FOGStrategicRuleContext& C,const FObject& Payload,TArray<FOGEntityId>* Related)
{
    TArray<FName> Names; C.Bindings.GetKeys(Names);
    Names.Sort([](const FName& A,const FName& B){return A.LexicalLess(B);});
    auto Roles=MakeShared<FJsonObject>();
    for (const auto& Name:Names)
    {
        const auto Key=Name.ToString().ToLower(); if (!Key.StartsWith(TEXT("role_"))) continue;
        const auto& EntityId=C.Bindings.FindChecked(Name);
        Roles->SetStringField(Key,EntityId.ToString());
        if (Related) Related->AddUnique(EntityId);
    }
    if (!Roles->Values.IsEmpty()) Payload->SetObjectField(TEXT("participants"),Roles);
}
}

bool FOGWorldDirectorService::ReadStrategicParticipation(const FOGEntityId& Instance,const TSharedPtr<FJsonObject>& State,
    TSharedPtr<FJsonObject>& Selection,FString& Error) const
{
    using namespace OGDirectorParticipants;
    Selection.Reset();
    const FObject* Retained=nullptr;
    if (!State->TryGetObjectField(TEXT("provenance"),Retained))
    { Error=TEXT("Director instance has no original definition receipt."); return false; }
    if (!State->HasField(TEXT("participation_schedule_id")) && !(*Retained)->HasField(TEXT("participant_selection"))) return true;
    const auto ScheduleId=Entity(State,TEXT("participation_schedule_id"));
    FOGWorldDirectorScheduleRecord Initial; bool Found=false;
    FString Original; TArray<FOGContentId> Admitted; FObject Policy;
    if (!ScheduleId.IsValid() || !Store.TryReadWorldDirectorSchedule(ScheduleId,Found,Initial,Error) || !Found ||
        Initial.ScheduleId!=ScheduleId || !Initial.TemplateId.IsValid() ||
        Initial.ContentId!=FOGContentId(TEXT("world_runtime:director_composition/")+Instance.ToString()) ||
        !ReadInitialComposition(Initial,Original,Admitted,Error) || !Parse(Original,Policy,Error))
    { if (Error.IsEmpty()) Error=TEXT("Director participation lost its original scheduled composition."); return false; }
    const FObject* Witness=nullptr; FString Action,Version,Seed,Definition,Enrolled;
    if (!Policy->TryGetObjectField(TEXT("participant_selection"),Witness) ||
        !Policy->TryGetStringField(TEXT("action_kind"),Action) || Action!=TEXT("director_event") ||
        !Policy->TryGetStringField(TEXT("definition_id"),Definition) ||
        !State->TryGetStringField(TEXT("definition_id"),Enrolled) || Enrolled!=Definition ||
        !OGIndividualProvenance::Same(*Retained,Policy) ||
        Entity(Policy,TEXT("subject_id"))!=Instance || Entity(Policy,TEXT("owner_id"))!=Entity(State,TEXT("owner_id")) ||
        Entity(*Witness,TEXT("owner_id"))!=Entity(State,TEXT("owner_id")) ||
        Entity(*Witness,TEXT("scope_id"))!=Entity(State,TEXT("scope_id")) ||
        !(*Witness)->TryGetStringField(TEXT("algorithm"),Version) || Version!=Algorithm ||
        !(*Witness)->TryGetStringField(TEXT("seed_i64"),Seed) || Seed!=LexToString(Initial.ResolutionSeed))
    { Error=TEXT("The original Director role witness does not address this retained instance."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Roles=nullptr;
    if (!(*Witness)->TryGetArrayField(TEXT("roles"),Roles) || Roles->IsEmpty()) return false;
    for (const auto& Value:*Roles)
    {
        FRole Role;
        if (!Value || Value->Type!=EJson::Object || !ReadRole(Value->AsObject(),Role,Error) || !Admitted.Contains(Role.Content))
        { if (Error.IsEmpty()) Error=TEXT("A scheduled role lacks its approved content participant."); return false; }
    }
    // Never use a mutable instance's copy to choose another participant.
    Selection=*Witness; return true;
}
