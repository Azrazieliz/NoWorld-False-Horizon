#include "World/OGHeroicPatternDefinition.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGStrategicRuleExecution.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

bool UOGHeroicPatternDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !IdentityId.IsValid() ||
        PublishedVersionIds.IsEmpty() || AllowedAccessStates.IsEmpty())
    { Error=TEXT("Heroic patterns require their sourced Identity, published Versions and explicit access states."); return false; }
    TSet<FOGContentId> Versions;
    for (const auto& Version:PublishedVersionIds)
    { if (!Version.IsValid() || Versions.Contains(Version)) return false; Versions.Add(Version); }
    TSet<FName> States;
    for (FName State:AllowedAccessStates)
    { if (State.IsNone() || States.Contains(State)) return false; States.Add(State); }
    return FOGStrategicRuleExecution::ValidatePredicate(AcquisitionEligibilityJson,Error);
}
void UOGHeroicPatternDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    FOGDefinitionReference Identity; Identity.System=TEXT("character_identity"); Identity.Id=IdentityId; Out.Add(Identity);
    for (const auto& Version:PublishedVersionIds)
    { FOGDefinitionReference Ref; Ref.System=TEXT("character_version"); Ref.Id=Version; Out.Add(Ref); }
}
bool UOGHeroicPatternDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!ValidateDefinition(Error) || !Resolve) return false;
    const auto* Identity=Cast<UOGCharacterIdentityAsset>(Resolve(TEXT("character_identity"),IdentityId));
    if (!Identity || Identity->Identity.IdentityId!=IdentityId)
    { Error=TEXT("Heroic pattern requires its actual published immutable Identity."); return false; }
    for (const auto& Version:PublishedVersionIds)
    {
        const auto* Definition=Cast<UOGCharacterVersionAsset>(Resolve(TEXT("character_version"),Version));
        if (!Definition || Definition->Version.IdentityId!=IdentityId || Definition->Version.VersionId!=Version)
        { Error=TEXT("Heroic pattern Version must belong to its actual published Identity."); return false; }
    }
    return true;
}

bool FOGCharacterWorldStateService::ResolveHeroicPatternAccess(const FOGEntityId& RulerId,const FOGContentId& PatternId,
    const FOGContentId& IdentityId,const FOGContentId& VersionId,int64 WorldTick,bool& bOutAllowed,
    FOGHeroicRecord& OutRecord,FString& OutError,FOGOptionalPackageHost* Host) const
{
    bOutAllowed=false; OutRecord={};
    auto* Library=UOGDefinitionLibrary::Get(); const auto* Pattern=Library?Cast<UOGHeroicPatternDefinition>(Library->Resolve(UOGHeroicPatternDefinition::SystemId(),PatternId)):nullptr;
    if (!Pattern || !Pattern->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},OutError) ||
        Pattern->IdentityId!=IdentityId || !Pattern->PublishedVersionIds.Contains(VersionId))
    { if (OutError.IsEmpty()) OutError=TEXT("Acquisition does not match an installed sourced Heroic Pattern."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Pattern,Host,Provenance,OutError)) return false;
    TArray<FOGHeroicRecord> Records;
    if (!Store.ListHeroicRecordsByIdentity(IdentityId,Records,OutError)) return false;
    Records.Sort([](const auto& A,const auto& B)
    { return A.CreatedWorldTick!=B.CreatedWorldTick?A.CreatedWorldTick<B.CreatedWorldTick:A.RecordId.ToString()<B.RecordId.ToString(); });
    for (const auto& Record:Records)
    {
        if (Record.PatternId!=PatternId || Record.CreatedWorldTick>WorldTick || !Pattern->AllowedAccessStates.Contains(Record.GachaAccessState)) continue;
        bool Found=false; FOGWorldEvent Death;
        if (!Store.TryReadWorldEvent(Record.DeathEventId,Found,Death,OutError)) return false;
        if (!Found || Death.EventType!=TEXT("individual.died") || Death.PrimaryEntity!=Record.SourceWorldEntityId || Death.WorldTick>Record.CreatedWorldTick) continue;
        FOGStrategicRuleContext Context; Context.ActorId=RulerId; Context.SubjectId=Record.SourceWorldEntityId;
        Context.TargetId=Record.RecordId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
        if (!BuildIndividualFacts(Record.SourceWorldEntityId,WorldTick,Context.Facts,OutError)) return false;
        auto Fact=MakeShared<FJsonObject>(); Fact->SetStringField(TEXT("record_id"),Record.RecordId.ToString());
        Fact->SetStringField(TEXT("identity_id"),IdentityId.ToString()); Fact->SetStringField(TEXT("pattern_id"),PatternId.ToString());
        Fact->SetStringField(TEXT("source_world_entity_id"),Record.SourceWorldEntityId.ToString()); Fact->SetStringField(TEXT("death_event_id"),Record.DeathEventId.ToString());
        Fact->SetStringField(TEXT("access_state"),Record.GachaAccessState.ToString()); PutInteger(Fact,TEXT("created_world_tick"),Record.CreatedWorldTick);
        Context.Facts->SetObjectField(TEXT("heroic_record"),Fact);
        bool Eligible=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Pattern->AcquisitionEligibilityJson,Context,Eligible,OutError)) return false;
        if (Eligible) { bOutAllowed=true; OutRecord=Record; return true; }
    }
    return true;
}
