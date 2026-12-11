#include "Gacha/OGGachaService.h"
#include "World/OGCharacterWorldStateService.h"

bool FOGGachaService::ResolveEligibleBanner(const FOGGachaBannerDefinition& Source,const FOGEntityId& Ruler,int64 Tick,
    FOGGachaBannerDefinition& Out,FString& Error) const
{
    if (!ValidateBanner(Source,Error)) return false;
    Out=Source;
    const auto Filter=[&](TArray<FOGGachaPoolEntry>& Entries)
    {
        TArray<FOGGachaPoolEntry> Available;
        for (const auto& Entry:Entries)
        {
            if (Entry.HeroicPatternId.IsEmpty()) { Available.Add(Entry); continue; }
            bool Allowed=false; FOGHeroicRecord Record;
            if (!FOGCharacterWorldStateService(Store).ResolveHeroicPatternAccess(Ruler,Entry.HeroicPatternId,
                Entry.IdentityId,Entry.VersionId,Tick,Allowed,Record,Error,PackageHost)) return false;
            if (Allowed) Available.Add(Entry);
        }
        Entries=MoveTemp(Available); return true;
    };
    if (!Filter(Out.Entries)) return false;
    for (auto& Ticket:Out.CompatibleGuaranteedTickets) if (!Filter(Ticket.Entries)) return false;
    for (auto& Ticket:Out.CompatibleSelectorTickets) if (!Filter(Ticket.Choices)) return false;
    Out.CompatibleGuaranteedTickets.RemoveAll([](const auto& Ticket){return Ticket.Entries.IsEmpty();});
    Out.CompatibleSelectorTickets.RemoveAll([](const auto& Ticket){return Ticket.Choices.IsEmpty();});
    if (!ValidateBanner(Out,Error))
    { Error=TEXT("The currently released Heroic Patterns do not provide this banner's authored pool and guarantees. ")+Error; return false; }
    return true;
}
