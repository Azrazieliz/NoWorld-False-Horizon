#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "Gacha/OGGachaService.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "UI/OGGate12CharacterVisualCatalog.h"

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
    TSet<FOGContentId> Seen;
    for (const auto* Entry:SourceEntries(Schedule.Banner))
    {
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
    FString& Error, int64* OutNextBoundaryWorldTick)
{
    if (OutNextBoundaryWorldTick) *OutNextBoundaryWorldTick = -1;
    Out.Reset(); Error.Reset();
    if (Tick<0) { Error=TEXT("Banner discovery requires actual canonical World time."); return false; }
    TArray<FOGInstalledScheduledGachaBanner> Schedules;
    TArray<UDataAsset*> Shared;
    if (auto* Library=UOGDefinitionLibrary::Get())
        Library->List(TEXT("gacha"),UOGSharedGachaBannerDefinition::StaticClass(),Shared);
    for (const auto* Asset:Shared)
    {
        const auto* Definition=CastChecked<UOGSharedGachaBannerDefinition>(Asset);
        if (!Definition->ValidateDefinition(Error)) return false;
        Schedules.Add(Definition->Schedule);
    }
    if (const auto* Legacy=LoadObject<UOGApprovedGachaBannerCatalog>(nullptr,
        TEXT("/Game/NoWorld/Gacha/DA_NoWorld_ApprovedBanners.DA_NoWorld_ApprovedBanners")))
        Schedules.Append(Legacy->ActiveSchedules);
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
    return true;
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
FString FOGInstalledGachaBannerLibrary::DisplayName(const FOGGachaBannerDefinition& Banner,int64 Tick)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGSharedGachaBannerDefinition>(Library->Resolve(TEXT("gacha"),Banner.BannerId)):nullptr;
    // A dormant reusable source sharing a stable banner identity must not
    // disclose its future name through the active legacy presentation.
    return Definition && IsScheduleActive(Definition->Schedule,Tick) &&
        FOGGachaBannerDefinition::StaticStruct()->CompareScriptStruct(&Definition->Schedule.Banner,&Banner,0) &&
        !Definition->DisplayName.IsEmpty()?Definition->DisplayName.ToString():Banner.BannerId.ToString();
}

bool FOGInstalledGachaBannerLibrary::AcquireDrawSource(const FOGGachaBannerDefinition& Banner,int64 Tick,
    FOGOptionalPackageHost* Host,TUniquePtr<FOGDefinitionConsumerLease>& Out,FString& Error)
{
    Out.Reset();
    TArray<FOGGachaBannerDefinition> Current;
    if (!Collect(Tick,Current,Error)) return false;
    const auto* Selected=Current.FindByPredicate([&](const auto& B){return B.BannerId==Banner.BannerId;});
    if (!Selected || !FOGGachaBannerDefinition::StaticStruct()->CompareScriptStruct(Selected,&Banner,0))
    { Error=TEXT("The current installed acquisition source differs from the selected banner."); return false; }
    if (auto* Library=UOGDefinitionLibrary::Get())
    {
        if (auto* Asset=Library->Resolve(TEXT("gacha"),Banner.BannerId))
        {
            auto* Shared=Cast<UOGSharedGachaBannerDefinition>(Asset);
            if (!Shared)
            { Error=TEXT("The selected shared acquisition source changed."); return false; }
            // Collect has proved this exact banner is available. If this
            // registry source is dormant, only the legacy schedule supplied it.
            if (!IsScheduleActive(Shared->Schedule,Tick)) return true;
            if (!FOGGachaBannerDefinition::StaticStruct()->CompareScriptStruct(&Shared->Schedule.Banner,&Banner,0))
            { Error=TEXT("The selected shared acquisition source changed."); return false; }
            Out=Library->AcquireConsumer(TEXT("gacha"),Banner.BannerId,Shared,Host,Error);
            if (!Out) return false;
        }
    }
    return true;
}
