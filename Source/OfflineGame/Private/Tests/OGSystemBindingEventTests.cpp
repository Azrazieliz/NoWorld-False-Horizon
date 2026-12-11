#if WITH_DEV_AUTOMATION_TESTS
#include "Content/OGSystemBindingComponent.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/AutomationTest.h"

struct FOGSystemBindingEventTestAccess
{
    static void Observe(UOGSystemBindingComponent& Binding,TSharedPtr<FOGWorldStoreCommittedEvents> Feed)
    {
        Binding.CanonicalEntityId=FOGEntityId::NewId();
        Binding.bAutoRefreshEnabled=true; Binding.CanonicalEntityFeed=MoveTemp(Feed);
        Binding.BoundProfile=FOGContentId(TEXT("test:binding.existing"));
        Binding.EntityFeedHandle=Binding.CanonicalEntityFeed->AddUObject(&Binding,&UOGSystemBindingComponent::HandleEntityCommitted);
    }
    static bool Queued(const UOGSystemBindingComponent& Binding) { return Binding.bRefreshRequested; }
    static bool Enabled(const UOGSystemBindingComponent& Binding) { return Binding.bAutoRefreshEnabled; }
    static uint64 Generation(const UOGSystemBindingComponent& Binding) { return Binding.BindingGeneration; }
    static void Preparing(UOGSystemBindingComponent& Binding,bool Value) { Binding.bBinding=Value; }
    static void LibraryChanged(UOGSystemBindingComponent& Binding) { Binding.HandleLibraryChanged(7); }
    static bool KeepsProfile(const UOGSystemBindingComponent& Binding)
    { return Binding.BoundProfile==FOGContentId(TEXT("test:binding.existing")); }
};
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSystemBindingExactLiveSourceTest,
    "OfflineGame.Content.SystemBinding.ExactLiveCanonicalComposition",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGSystemBindingExactLiveSourceTest::RunTest(const FString&)
{
    const FString Folder = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
    IFileManager::Get().MakeDirectory(*Folder, true);
    FOGSQLiteWorldStore Store;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Folder, false, true); };
    FString Error;
    const auto Owner = FOGEntityId::NewId(), CopyId = FOGEntityId::NewId();
    const FString Authored = TEXT("{\"system_binding_id\":\"test:binding.actual\"}");
    if (!Store.Open(FPaths::Combine(Folder, TEXT("binding.db")), Error) ||
        !Store.UpsertEntity(Owner, TEXT("ruler"), 0, Authored, Error) ||
        !Store.UpsertEntity(CopyId, TEXT("character_manifestation"), 0, Authored, Error))
    { AddError(Error); return false; }
    FOGContentId Out;
    TestTrue(TEXT("Independent canonical bodies retain explicit source authority"),
        UOGSystemBindingComponent::ResolveCanonicalProfile(Store, Owner, Authored, Out, Error));
    TestFalse(TEXT("Caller cannot substitute prepared or fabricated composition state"),
        UOGSystemBindingComponent::ResolveCanonicalProfile(Store, Owner,
            TEXT("{\"system_binding_id\":\"test:binding.replacement\"}"), Out, Error));
    TestFalse(TEXT("A bare Manifestation entity shell cannot mount authored subsystems"),
        UOGSystemBindingComponent::ResolveCanonicalProfile(Store, CopyId, Authored, Out, Error));
    FOGCharacterManifestationRecord Copy;
    Copy.ManifestationId = CopyId; Copy.OwningRulerId = Owner;
    Copy.IdentityId = FOGContentId(TEXT("test:identity.binding"));
    Copy.ActiveVersionId = FOGContentId(TEXT("test:version.binding"));
    if (!Store.UpsertCharacterManifestation(Copy, 0, Error)) { AddError(Error); return false; }
    TestTrue(TEXT("Typed live copy may resolve its exact override"),
        UOGSystemBindingComponent::ResolveCanonicalProfile(Store, CopyId, Authored, Out, Error) &&
        Out == FOGContentId(TEXT("test:binding.actual")));
    if (!Store.SetManifestationLifecycle(CopyId, TEXT("converged"), Error)) { AddError(Error); return false; }
    TestFalse(TEXT("Retired source cannot keep even an explicit active subsystem profile"),
        UOGSystemBindingComponent::ResolveCanonicalProfile(Store, CopyId, Authored, Out, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSystemBindingDeferredEntityChange,
    "OfflineGame.Content.SystemBinding.CommittedChangesDeferAndInvalidateStaging",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGSystemBindingDeferredEntityChange::RunTest(const FString&)
{
    auto* Binding=NewObject<UOGSystemBindingComponent>();
    auto Feed=MakeShared<FOGWorldStoreCommittedEvents>();
    FOGSystemBindingEventTestAccess::Observe(*Binding,Feed);
    Feed->Broadcast({});
    TestFalse(TEXT("Empty batches do not schedule work"),FOGSystemBindingEventTestAccess::Queued(*Binding));
    TArray<FOGWorldEvent> Events; Events.AddDefaulted();
    Feed->Broadcast(Events); Feed->Broadcast(Events);
    TestTrue(TEXT("Committed notifications coalesce into deferred work"),FOGSystemBindingEventTestAccess::Queued(*Binding));
    TestTrue(TEXT("Dispatch preserves the currently installed profile"),FOGSystemBindingEventTestAccess::KeepsProfile(*Binding));
    const uint64 Before=FOGSystemBindingEventTestAccess::Generation(*Binding);
    FOGSystemBindingEventTestAccess::Preparing(*Binding,true); Feed->Broadcast(Events);
    TestTrue(TEXT("A commit during preparation invalidates the staged generation"),
        FOGSystemBindingEventTestAccess::Generation(*Binding)!=Before);
    FOGSystemBindingEventTestAccess::Preparing(*Binding,false);
    Binding->ReleaseBinding();
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSystemBindingExplicitRelease,
    "OfflineGame.Content.SystemBinding.ExplicitReleaseDoesNotAutoRebind",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGSystemBindingExplicitRelease::RunTest(const FString&)
{
    auto* Binding=NewObject<UOGSystemBindingComponent>();
    auto Feed=MakeShared<FOGWorldStoreCommittedEvents>();
    FOGSystemBindingEventTestAccess::Observe(*Binding,Feed);
    Binding->ReleaseBinding();
    TArray<FOGWorldEvent> Events; Events.AddDefaulted(); Feed->Broadcast(Events);
    FOGSystemBindingEventTestAccess::LibraryChanged(*Binding);
    TestFalse(TEXT("Release disables automatic binding"),FOGSystemBindingEventTestAccess::Enabled(*Binding));
    TestFalse(TEXT("Old feed and new definitions cannot resurrect a released binding"),
        FOGSystemBindingEventTestAccess::Queued(*Binding));
    return true;
}
#endif
