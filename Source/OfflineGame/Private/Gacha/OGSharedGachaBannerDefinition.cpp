#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "Gacha/OGGachaService.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "World/OGHeroicPatternDefinition.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "Persistence/OGWorldStore.h"

namespace
{
bool IsScheduleActive(const FOGInstalledScheduledGachaBanner& Schedule,int64 Tick)
{
    return Tick>=0 && Schedule.bAcceptedInstalledAndActivated &&
        Tick>=Schedule.BeginsAtWorldTick && Tick<Schedule.EndsBeforeWorldTick;
}

// All acquisition alternatives are part of the same immutable source closure.
TArray<const FOGGachaPoolEntry*> SourceEntries(const FOGGachaBannerDefinition& Banner)
{
    TArray<const FOGGachaPoolEntry*> Out;
    for (const auto& Entry:Banner.Entries) Out.Add(&Entry);
    for (const auto& Ticket:Banner.CompatibleGuaranteedTickets)
        for (const auto& Entry:Ticket.Entries) Out.Add(&Entry);
    for (const auto& Ticket:Banner.CompatibleSelectorTickets)
        for (const auto& Entry:Ticket.Choices) Out.Add(&Entry);
    return Out;
}
}

UOGSharedGachaBannerDefinition::UOGSharedGachaBannerDefinition() { System=TEXT("gacha"); }
bool UOGSharedGachaBannerDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("gacha") || DefinitionId!=Schedule.Banner.BannerId || DisplayName.IsEmpty() ||
        Schedule.BeginsAtWorldTick<0 || Schedule.EndsBeforeWorldTick<=Schedule.BeginsAtWorldTick)
    { Error=TEXT("Shared banner requires an exact key, display name and valid canonical World schedule."); return false; }
    return FOGGachaService::ValidateBanner(Schedule.Banner,Error);
}
void UOGSharedGachaBannerDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    TSet<FOGContentId> Seen,Patterns;
    for (const auto* Entry:SourceEntries(Schedule.Banner))
    {
        if (Entry->HeroicPatternId.IsValid() && !Patterns.Contains(Entry->HeroicPatternId))
        {
            Patterns.Add(Entry->HeroicPatternId); FOGDefinitionReference Pattern;
            Pattern.System=UOGHeroicPatternDefinition::SystemId(); Pattern.Id=Entry->HeroicPatternId; Out.Add(Pattern);
        }
        if (Seen.Contains(Entry->VersionId)) continue;
        Seen.Add(Entry->VersionId);
        FOGDefinitionReference Ref; Ref.System=TEXT("character_version"); Ref.Id=Entry->VersionId;
        Out.Add(Ref);
    }
}
bool UOGSharedGachaBannerDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!ValidateDefinition(Error) || !Resolve) return false;
    for (const auto* Entry:SourceEntries(Schedule.Banner))
    {
        if (Entry->HeroicPatternId.IsValid())
        {
            const auto* Pattern=Cast<UOGHeroicPatternDefinition>(Resolve(UOGHeroicPatternDefinition::SystemId(),Entry->HeroicPatternId));
            if (!Pattern || Pattern->IdentityId!=Entry->IdentityId || !Pattern->PublishedVersionIds.Contains(Entry->VersionId) ||
                !Pattern->ValidateResolvedReferences(Resolve,Error))
            { if (Error.IsEmpty()) Error=TEXT("Heroic banner entry must match its actual released Identity Pattern."); return false; }
        }
        const auto* Source=Cast<UOGCharacterVersionAsset>(Resolve(TEXT("character_version"),Entry->VersionId));
        if (!Source || Source->Version.VersionId!=Entry->VersionId || Source->Version.IdentityId!=Entry->IdentityId ||
            !Source->GameplayKit.Id.IsValid() || !Source->VisualCatalog.Id.IsValid() ||
            !Source->ValidateResolvedReferences(Resolve,Error))
        { Error=TEXT("Shared banner acquisition requires the exact published playable Identity/Version source, including ticket alternatives."); return false; }
        const auto* Identity=Cast<UOGCharacterIdentityAsset>(Resolve(TEXT("character_identity"),Entry->IdentityId));
        if (!Identity || Identity->Identity.OriginRarity!=Entry->Rarity)
        { Error=TEXT("Shared banner pool rarity must match the published Identity's immutable Origin Rarity."); return false; }
        const auto* Visual=Cast<UOGGate12CharacterVisualCatalog>(Resolve(Source->VisualCatalog.System,Source->VisualCatalog.Id));
        if (!Visual || Visual->Entries.Num()!=1 || Visual->Entries[0].ApprovedWorldPlayableClass.IsNull())
        { Error=TEXT("Shared banner source has no authored playable World body."); return false; }
    }
    return true;
}
bool FOGInstalledGachaBannerLibrary::Collect(int64 Tick, TArray<FOGGachaBannerDefinition>& Out,
    FString& Error,int64* OutNextBoundaryWorldTick,FOGOptionalPackageHost* Host)
{
    return CollectWithSources(Tick,Out,Error,OutNextBoundaryWorldTick,Host,nullptr);
}
bool FOGInstalledGachaBannerLibrary::CollectWithSources(int64 Tick,TArray<FOGGachaBannerDefinition>& Out,
    FString& Error,int64* OutNextBoundaryWorldTick,FOGOptionalPackageHost* Host,
    TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>>* ActiveSources,bool bActionTransaction)
{
    if (OutNextBoundaryWorldTick) *OutNextBoundaryWorldTick = -1;
    Out.Reset(); Error.Reset();
    if (Tick<0) { Error=TEXT("Banner discovery requires actual canonical World time."); return false; }
    TArray<FOGInstalledScheduledGachaBanner> Schedules;
    if (ActiveSources) ActiveSources->Reset();
    TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>> LiveSources;
    TArray<UDataAsset*> Shared;
    if (auto* Library=UOGDefinitionLibrary::Get())
    {
        Library->List(TEXT("gacha"),UOGSharedGachaBannerDefinition::StaticClass(),Shared);
        for (auto* Asset:Shared)
        {
            FString SourceError;
            const auto* Definition=CastChecked<UOGSharedGachaBannerDefinition>(Asset);
            auto Source=bActionTransaction?
                Library->AcquireConsumerInternal(TEXT("gacha"),Definition->DefinitionId,Asset,Host,SourceError,false,true):
                Library->AcquireAssetConsumer(Asset,Host,SourceError);
            if (!Source) continue; // An unavailable package is not a visible schedule or competing authority.
            if (!Definition->ValidateDefinition(Error)) return false;
            Schedules.Add(Definition->Schedule);
            if (IsScheduleActive(Definition->Schedule,Tick))
                LiveSources.Add(Definition->Schedule.Banner.BannerId,MoveTemp(Source));
        }
    }
    const FSoftObjectPath LegacyPath(TEXT("/Game/NoWorld/Gacha/DA_NoWorld_ApprovedBanners.DA_NoWorld_ApprovedBanners"));
    FString LegacyError;
    if (FOGDefinitionConsumerLease::ForBase(Host,LegacyPath,LegacyError))
        if (const auto* Legacy=LoadObject<UOGApprovedGachaBannerCatalog>(nullptr,*LegacyPath.ToString(),nullptr,LOAD_NoWarn);
            Legacy && FSoftObjectPath(Legacy)==LegacyPath) Schedules.Append(Legacy->ActiveSchedules);
    if (!FilterSchedules(Schedules, Tick, Out, Error))
    {
        return false;
    }
    if (OutNextBoundaryWorldTick)
    {
        for (const auto& Schedule : Schedules)
        {
            if (!Schedule.bAcceptedInstalledAndActivated) continue;
            const int64 Boundary = Tick < Schedule.BeginsAtWorldTick
                ? Schedule.BeginsAtWorldTick : Schedule.EndsBeforeWorldTick;
            if (Boundary > Tick && (*OutNextBoundaryWorldTick < 0 || Boundary < *OutNextBoundaryWorldTick))
            {
                *OutNextBoundaryWorldTick = Boundary;
            }
        }
    }
    if (ActiveSources) *ActiveSources=MoveTemp(LiveSources);
    return true;
}
bool FOGInstalledGachaBannerLibrary::CollectForAction(IOGWorldStore& Store,int64 Tick,
    TArray<FOGGachaBannerDefinition>& Out,FString& Error,FOGOptionalPackageHost* Host,
    TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>>& Sources)
{
    if (!Store.IsWriteTransactionActive())
    { Error=TEXT("Authored acquisition source selection requires its owning gameplay transaction."); return false; }
    return CollectWithSources(Tick,Out,Error,nullptr,Host,&Sources,true);
}
bool FOGInstalledGachaBannerLibrary::FilterSchedules(const TArray<FOGInstalledScheduledGachaBanner>& Schedules,
    int64 Tick,TArray<FOGGachaBannerDefinition>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    if (Tick<0) { Error=TEXT("Banner selection requires nonnegative World time."); return false; }
    TSet<FOGContentId> Ids;
    for (const auto& S:Schedules)
    {
        if (!S.bAcceptedInstalledAndActivated) continue;
        if (S.BeginsAtWorldTick<0 || S.EndsBeforeWorldTick<=S.BeginsAtWorldTick)
        { Error=TEXT("An activated banner has an invalid World schedule."); Out.Reset(); return false; }
        if (!IsScheduleActive(S,Tick)) continue;
        if (!FOGGachaService::ValidateBanner(S.Banner,Error) || Ids.Contains(S.Banner.BannerId))
        { if (Error.IsEmpty()) Error=TEXT("Duplicate active installed banner identity."); Out.Reset(); return false; }
        Ids.Add(S.Banner.BannerId); Out.Add(S.Banner);
    }
    Out.Sort([](const auto& A,const auto& B){return A.BannerId.Value<B.BannerId.Value;});
    return true;
}
FString FOGInstalledGachaBannerLibrary::DisplayName(const FOGGachaBannerDefinition& Banner,int64 Tick,FOGOptionalPackageHost* Host)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGSharedGachaBannerDefinition>(Library->Resolve(TEXT("gacha"),Banner.BannerId)):nullptr;
    // A dormant or unavailable shared source cannot name an ordinary banner.
    if (Definition && IsScheduleActive(Definition->Schedule,Tick) &&
        FOGGachaBannerDefinition::StaticStruct()->CompareScriptStruct(&Definition->Schedule.Banner,&Banner,0))
    {
        FString Error;
        const auto Source=Library->AcquireConsumer(TEXT("gacha"),Banner.BannerId,Definition,Host,Error);
        if (Source && !Definition->DisplayName.IsEmpty()) return Definition->DisplayName.ToString();
    }
    return Banner.BannerId.ToString();
}

bool FOGInstalledGachaBannerLibrary::AcquireDrawSource(const FOGGachaBannerDefinition& Banner,int64 Tick,
    FOGOptionalPackageHost* Host,TUniquePtr<FOGDefinitionConsumerLease>& Out,FString& Error)
{
    Out.Reset();
    TArray<FOGGachaBannerDefinition> Current;
    TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>> Sources;
    if (!CollectWithSources(Tick,Current,Error,nullptr,Host,&Sources)) return false;
    const auto* Selected=Current.FindByPredicate([&](const auto& B){return B.BannerId==Banner.BannerId;});
    if (!Selected || !FOGGachaBannerDefinition::StaticStruct()->CompareScriptStruct(Selected,&Banner,0))
    { Error=TEXT("The current installed acquisition source differs from the selected banner."); return false; }
    // Carry the exact closure selected while projecting this same schedule.
    // An embedded legacy source is the only validated result without one.
    if (auto* Source=Sources.Find(Banner.BannerId)) Out=MoveTemp(*Source);
    return true;
}
