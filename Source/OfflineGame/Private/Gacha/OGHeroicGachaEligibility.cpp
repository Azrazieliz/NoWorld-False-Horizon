#include "Gacha/OGGachaService.h"
#include "World/OGCharacterWorldStateService.h"

bool FOGGachaService::ResolveEligibleBanner(const FOGGachaBannerDefinition& Source,const FOGEntityId& Ruler,int64 Tick,
    FOGGachaBannerDefinition& Out,FString& Error,bool* IneligiblePool,FString* HeroicBindings,
    const FOGContentId& ReviewedTicket) const
{
    if (IneligiblePool) *IneligiblePool=false;
    if (HeroicBindings) HeroicBindings->Reset();
    if (!ValidateBanner(Source,Error)) return false;
    Out=Source;
    const bool Ordinary=!ReviewedTicket.IsValid() || Source.CompatibleMultiPullTickets.ContainsByPredicate(
        [&](const auto& Ticket){return Ticket.ResourceId==ReviewedTicket;});
    const auto Filter=[&](TArray<FOGGachaPoolEntry>& Entries,bool Bind)
    {
        TArray<FOGGachaPoolEntry> Available;
        for (const auto& Entry:Entries)
        {
            if (Entry.HeroicPatternId.IsEmpty()) { Available.Add(Entry); continue; }
            bool Allowed=false; FOGHeroicRecord Record;
            if (!FOGCharacterWorldStateService(Store).ResolveHeroicPatternAccess(Ruler,Entry.HeroicPatternId,
                Entry.IdentityId,Entry.VersionId,Tick,Allowed,Record,Error,PackageHost)) return false;
            if (!Allowed) continue;
            Available.Add(Entry);
            // Same displayed pattern but another released individual is not
            // the same historical source. Bind it privately, never as lore
            // exposed by an acquisition preview.
            if (Bind && HeroicBindings)
                *HeroicBindings+=Record.RecordId.ToString()+TEXT(":")+Record.SourceWorldEntityId.ToString()+
                    TEXT(":")+Record.DeathEventId.ToString()+TEXT(";");
        }
        Entries=MoveTemp(Available); return true;
    };
    if (!Filter(Out.Entries,Ordinary)) return false;
    for (auto& Ticket:Out.CompatibleGuaranteedTickets)
        if (!Filter(Ticket.Entries,ReviewedTicket==Ticket.ResourceId)) return false;
    for (auto& Ticket:Out.CompatibleSelectorTickets)
        if (!Filter(Ticket.Choices,ReviewedTicket==Ticket.ResourceId)) return false;
    Out.CompatibleGuaranteedTickets.RemoveAll([](const auto& Ticket){return Ticket.Entries.IsEmpty();});
    Out.CompatibleSelectorTickets.RemoveAll([](const auto& Ticket){return Ticket.Choices.IsEmpty();});
    if (!ValidateBanner(Out,Error))
    {
        if (IneligiblePool) *IneligiblePool=true;
        Error=TEXT("The currently released Heroic Patterns do not provide this banner's authored pool and guarantees. ")+Error;
        return false;
    }
    return true;
}
