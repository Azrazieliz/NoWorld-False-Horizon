#if WITH_DEV_AUTOMATION_TESTS
#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "World/OGStartingRegionPresentation.h"
#include "Misc/AutomationTest.h"
namespace
{
FOGInstalledScheduledGachaBanner ScheduledTestBanner(const TCHAR* Id)
{
    FOGInstalledScheduledGachaBanner S; S.bAcceptedInstalledAndActivated=true;
    S.BeginsAtWorldTick=10; S.EndsBeforeWorldTick=20;
    auto& B=S.Banner; B.BannerId=FOGContentId(Id); B.PityCategory=TEXT("test");
    B.CurrencyId=FOGContentId(TEXT("test:currency")); B.PullCost=1; B.TopRarity=TEXT("UR");
    B.HardPity=1; B.bFeaturedGuaranteeAfterMiss=false;
    FOGGachaPoolEntry E; E.IdentityId=FOGContentId(TEXT("test:character"));
    E.VersionId=FOGContentId(TEXT("test:version")); E.Rarity=TEXT("UR"); E.Weight=1; B.Entries.Add(E);
    return S;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSharedGachaScheduleTest,
    "OfflineGame.Gacha.SharedLibrary.WorldScheduleBoundariesAndActivation",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGSharedGachaScheduleTest::RunTest(const FString&)
{
    const auto S=ScheduledTestBanner(TEXT("test:banner")); TArray<FOGGachaBannerDefinition> Out; FString Error;
    TestTrue(TEXT("Before opening is a valid empty selection"),FOGInstalledGachaBannerLibrary::FilterSchedules({S},9,Out,Error));
    TestEqual(TEXT("No early availability"),Out.Num(),0);
    TestTrue(TEXT("Opening boundary included"),FOGInstalledGachaBannerLibrary::FilterSchedules({S},10,Out,Error));
    TestEqual(TEXT("One active source banner"),Out.Num(),1);
    TestTrue(TEXT("Closing boundary is a valid empty selection"),FOGInstalledGachaBannerLibrary::FilterSchedules({S},20,Out,Error));
    TestEqual(TEXT("No availability at or after close"),Out.Num(),0);
    auto Disabled=S; Disabled.bAcceptedInstalledAndActivated=false;
    TestTrue(TEXT("Unactivated source remains unavailable"),FOGInstalledGachaBannerLibrary::FilterSchedules({Disabled},15,Out,Error));
    TestEqual(TEXT("Registration grants no acquisition eligibility"),Out.Num(),0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSharedGachaDuplicateTest,
    "OfflineGame.Gacha.SharedLibrary.RejectAmbiguousActiveBanner",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGSharedGachaDuplicateTest::RunTest(const FString&)
{
    const auto S=ScheduledTestBanner(TEXT("test:duplicate")); TArray<FOGGachaBannerDefinition> Out; FString Error;
    TestFalse(TEXT("Two active sources cannot publish the same identity"),FOGInstalledGachaBannerLibrary::FilterSchedules({S,S},15,Out,Error));
    TestTrue(TEXT("Ambiguous selection returns no partial banner inventory"),Out.IsEmpty());
    auto Invalid=S; Invalid.EndsBeforeWorldTick=Invalid.BeginsAtWorldTick;
    TestFalse(TEXT("Invalid activated schedule is rejected"),FOGInstalledGachaBannerLibrary::FilterSchedules({Invalid},15,Out,Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSharedGachaExactSourceTest,
    "OfflineGame.Gacha.SharedLibrary.ExactIdentityVersionAndTicketClosure",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGSharedGachaExactSourceTest::RunTest(const FString&)
{
    auto* Identity=NewObject<UOGCharacterIdentityAsset>();
    auto* Version=NewObject<UOGCharacterVersionAsset>();
    auto* Kit=NewObject<UOGCharacterGameplayDefinition>();
    auto* Visual=NewObject<UOGGate12CharacterVisualCatalog>();
    auto* Banner=NewObject<UOGSharedGachaBannerDefinition>();
    Banner->Schedule=ScheduledTestBanner(TEXT("test:banner"));
    Banner->DefinitionId=Banner->Schedule.Banner.BannerId;
    Banner->DisplayName=FText::FromString(TEXT("Source regression"));
    const auto Entry=Banner->Schedule.Banner.Entries[0];
    Identity->DefinitionId=Entry.IdentityId;
    Identity->Identity.IdentityId=Entry.IdentityId;
    Identity->Identity.DisplayNameKey=TEXT("test");
    Identity->Identity.OriginRarity=TEXT("UR");
    Identity->OriginalSourceReference=TEXT("test:identity-source");
    Version->DefinitionId=Entry.VersionId;
    Version->Version.VersionId=Entry.VersionId;
    Version->Version.IdentityId=Entry.IdentityId;
    Version->Version.VersionKind=TEXT("base");
    Version->OriginalSourceReference=TEXT("test:version-source");
    Version->GameplayKit.System=TEXT("character");
    Version->GameplayKit.Id=Entry.VersionId;
    Version->VisualCatalog.System=TEXT("character_visual");
    Version->VisualCatalog.Id=Entry.VersionId;
    FOGGate12CharacterVisualEntry Body; Body.IdentityId=Entry.IdentityId; Body.VersionId=Entry.VersionId;
    Body.ApprovedWorldPlayableClass=AOGWorldPrototypeCharacter::StaticClass();
    Visual->Entries.Add(Body);
    Kit->DefinitionId=Entry.VersionId;
    Kit->IdentityId=Entry.IdentityId;
    Kit->Skills.CurrentForm=Entry.VersionId;
    Kit->OriginalSourceReference=TEXT("test:kit-source");
    FOGDefinitionResolver Resolve=[&](FName System,const FOGContentId& Id)->UDataAsset*
    {
        if (System==TEXT("character_identity") && Id==Identity->DefinitionId) return Identity;
        if (System==TEXT("character_version") && Id==Version->DefinitionId) return Version;
        if (System==TEXT("character") && Id==Kit->DefinitionId) return Kit;
        if (System==TEXT("character_visual") && Id==Version->Version.VersionId) return Visual;
        return nullptr;
    };
    FString Error;
    TestTrue(TEXT("Registered Version reuses exact Identity and kit"),Version->ValidateResolvedReferences(Resolve,Error));
    TestTrue(TEXT("Valid published acquisition source"),Banner->ValidateResolvedReferences(Resolve,Error));
    Identity->Identity.OriginRarity=TEXT("SR");
    TestFalse(TEXT("A banner cannot override immutable Origin Rarity"),Banner->ValidateResolvedReferences(Resolve,Error));
    Identity->Identity.OriginRarity=Entry.Rarity;
    Visual->Entries[0].IdentityId=FOGContentId(TEXT("test:unrelated"));
    TestFalse(TEXT("Reject unrelated visual source"),Banner->ValidateResolvedReferences(Resolve,Error));
    Visual->Entries[0].IdentityId=Entry.IdentityId;
    Kit->IdentityId=FOGContentId(TEXT("test:unrelated"));
    TestFalse(TEXT("Reject unrelated gameplay kit"),Banner->ValidateResolvedReferences(Resolve,Error));
    Kit->IdentityId=Entry.IdentityId;
    FOGGachaSelectorTicket Ticket;
    Ticket.ResourceId=FOGContentId(TEXT("test:selector"));
    Ticket.DisplayName=FText::FromString(TEXT("Selector"));
    auto Missing=Entry; Missing.VersionId=FOGContentId(TEXT("test:missing"));
    Ticket.Choices.Add(Missing);
    Banner->Schedule.Banner.CompatibleSelectorTickets.Add(Ticket);
    TArray<FOGDefinitionReference> Refs;
    Banner->CollectRequiredDefinitions(Refs);
    TestTrue(TEXT("Selector alternative is a required dependency"),Refs.ContainsByPredicate([&](const auto& R)
        {return R.System==TEXT("character_version") && R.Id==Missing.VersionId;}));
    TestFalse(TEXT("Reject missing selector Version"),Banner->ValidateResolvedReferences(Resolve,Error));
    Banner->Schedule.Banner.CompatibleSelectorTickets.Reset();
    FOGGachaGuaranteedTicket Guaranteed;
    Guaranteed.ResourceId=FOGContentId(TEXT("test:guaranteed"));
    Guaranteed.DisplayName=FText::FromString(TEXT("Guaranteed"));
    Guaranteed.GuaranteedRarity=Entry.Rarity;
    Guaranteed.Entries.Add(Missing);
    Banner->Schedule.Banner.CompatibleGuaranteedTickets.Add(Guaranteed);
    TestFalse(TEXT("Reject missing guaranteed Version"),Banner->ValidateResolvedReferences(Resolve,Error));
    return true;
}
#endif
