#include "Objects/OGStandingSupplyProfile.h"

#include "OGStandingSupplyInternal.h"
#include "Objects/OGObjectActionDefinition.h"
#include "World/OGTransportDefinition.h"
#include "Misc/SecureHash.h"

bool UOGStandingSupplyProfile::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (ProviderManagedRestocks.IsEmpty() && Consignments.IsEmpty())
    { Error=TEXT("A supply profile requires its own commitments or authorized receiving rules."); return false; }
    TSet<FOGContentId> Incoming,Outgoing;
    for (const auto& Id:ProviderManagedRestocks)
    {
        if (!Id.IsValid() || Incoming.Contains(Id) ||
            !RestockRules.ContainsByPredicate([&](const auto& R){return R.RestockId==Id;}))
        { Error=TEXT("Each managed stock allocation must identify exactly one outlet restock."); return false; }
        Incoming.Add(Id);
    }
    TSet<FString> Allocations;
    for (const auto& A:Consignments)
    {
        const auto* Sale=Offers.FindByPredicate([&](const auto& O){return O.ActionId==A.SupplierOfferActionId;});
        const FString Key=A.MerchantId.ToString()+TEXT("|")+A.RestockId.ToString();
        if (!A.AgreementId.IsValid() || Outgoing.Contains(A.AgreementId) || !Sale ||
            Sale->RemainingUses!=-1 || Sale->AllowedRulerId.IsValid() ||
            !A.MerchantId.IsValid() || !A.MerchantProfileId.IsValid() || !A.RestockId.IsValid() ||
            !A.TransportDefinitionId.IsValid() || A.ReviewIntervalWorldTicks<=0 ||
            A.RetainedSupplierUnits<0 || Allocations.Contains(Key))
        { Error=TEXT("A supplier needs an explicit stock-backed offer, outlet, mechanism and review cadence per allocation."); return false; }
        Allocations.Add(Key); Outgoing.Add(A.AgreementId);
    }
    return true;
}

void UOGStandingSupplyProfile::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& A:Consignments)
    {
        FOGDefinitionReference Transport; Transport.System=TEXT("world.transport"); Transport.Id=A.TransportDefinitionId;
        Out.Add(Transport);
        if (A.MerchantProfileId==DefinitionId) continue;
        FOGDefinitionReference Outlet; Outlet.System=TEXT("object_offers"); Outlet.Id=A.MerchantProfileId;
        Out.Add(Outlet);
    }
}

bool UOGStandingSupplyProfile::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Super::ValidateResolvedReferences(Resolve,Error)) return false;
    for (const auto& A:Consignments)
    {
        OGStandingSupply::FTerms Terms;
        if (!Terms.Bind(*this,A,Resolve,Error)) return false;
    }
    return true;
}

namespace OGStandingSupply
{
bool FTerms::Bind(const UOGStandingSupplyProfile& Source,const FOGStandingSupplyAgreement& Agreement,
    const FOGDefinitionResolver& Resolve,FString& Error)
{
    Outlet=Agreement.MerchantProfileId==Source.DefinitionId?&Source:
        Cast<UOGStandingSupplyProfile>(Resolve(TEXT("object_offers"),Agreement.MerchantProfileId));
    ProviderOffer=Source.Offers.FindByPredicate([&](const auto& O){return O.ActionId==Agreement.SupplierOfferActionId;});
    Rule=Outlet?Outlet->RestockRules.FindByPredicate([&](const auto& R){return R.RestockId==Agreement.RestockId;}):nullptr;
    MerchantOffer=Rule?Outlet->Offers.FindByPredicate([&](const auto& O){return O.ActionId==Rule->OfferActionId;}):nullptr;
    Transport=Cast<UOGTransportDefinition>(Resolve(TEXT("world.transport"),Agreement.TransportDefinitionId));
    if (!Rule || !ProviderOffer || !MerchantOffer || !Transport ||
        !Outlet->ProviderManagedRestocks.Contains(Agreement.RestockId) || Rule->SupplierId==Agreement.MerchantId ||
        (Rule->TransportProviderId.IsValid() && Rule->TransportProviderId!=Rule->SupplierId))
    { Error=TEXT("The outlet must authorize this allocation and the supplier must operate its own route."); return false; }
    Opens=FMath::Max(ProviderOffer->OpensTick,MerchantOffer->OpensTick);
    Closes=ProviderOffer->ClosesTick;
    if (MerchantOffer->ClosesTick>=0 && (Closes<0 || MerchantOffer->ClosesTick<Closes)) Closes=MerchantOffer->ClosesTick;
    const auto* SourceAction=Cast<UOGObjectActionDefinition>(Resolve(TEXT("object_action"),ProviderOffer->ActionId));
    const auto* OutletAction=Cast<UOGObjectActionDefinition>(Resolve(TEXT("object_action"),MerchantOffer->ActionId));
    const auto* Load=Transport->Plan.ObjectLoads.FindByPredicate([&](const auto& L){return L.ObjectId==Rule->ObjectId;});
    const auto SellsStock=[&](const UOGObjectActionDefinition* Action)
    {
        return Action && Action->Kind==EOGObjectActionKind::Exchange && Action->CounterpartyEntityKind!=TEXT("ruler") &&
            Action->Inputs.ContainsByPredicate([&](const auto& I)
            {
                return I.From==EOGObjectActionParty::Counterparty && I.Disposition==EOGObjectInputDisposition::Transfer &&
                    I.ObjectId==Rule->ObjectId && I.RankId==Rule->RankId && I.QualityId==Rule->QualityId;
            });
    };
    if (!SellsStock(SourceAction) || !SellsStock(OutletAction) || SourceAction->CounterpartyEntityKind!=Rule->SupplierKind ||
        MerchantOffer->RemainingUses!=-1 || (Closes>=0 && Closes<=Opens) ||
        !Load || FOGLargeNumber::Compare(Load->LoadPerUnit,Rule->RouteLoadPerItem)!=0)
    { Error=TEXT("Consignment requires simultaneous matching sales, supplier role and exact transport load."); return false; }

    // Export typed terms, not JSON numbers rounded through a floating-point
    // representation. Neither live stock nor the current route balance is a
    // content fingerprint: both are read again on the actual departure.
    FString Bytes;
    auto Append=[&](const FString& S){ Bytes+=LexToString(S.Len())+TEXT(":")+S; };
    auto Fields=[&](const auto& Value,UScriptStruct* Type)
    {
        FString Text; Type->ExportText(Text,&Value,nullptr,nullptr,PPF_None,nullptr);
        Append(Text);
    };
    Append(Source.DefinitionId.ToString()); Append(Source.OriginalSourceReference);
    Append(Outlet->DefinitionId.ToString()); Append(Outlet->OriginalSourceReference);
    Fields(Agreement,FOGStandingSupplyAgreement::StaticStruct());
    Fields(*ProviderOffer,FOGObjectOfferSpecification::StaticStruct());
    Fields(*MerchantOffer,FOGObjectOfferSpecification::StaticStruct());
    Fields(*Rule,FOGMerchantRestockRule::StaticStruct());
    Fields(Transport->Plan,FOGTransportPlan::StaticStruct());
    Append(SourceAction->Fingerprint()); Append(OutletAction->Fingerprint());
    FTCHARToUTF8 Encoded(*Bytes);
    FMD5 Hash; Hash.Update(reinterpret_cast<const uint8*>(Encoded.Get()),Encoded.Length());
    uint8 Digest[16]; Hash.Final(Digest); Fingerprint=BytesToHex(Digest,16);
    return true;
}
}
