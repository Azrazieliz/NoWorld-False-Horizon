#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Engine/GameInstance.h"

namespace
{
bool ReservedRecoveryProvider(FName Id) { return FOGNativeCombatMechanisms::IsBuiltinRecoveryProvider(Id); }
}
bool UOGGameCoreSubsystem::RegisterCombatRecoveryProvider(FOGCombatRecoveryProvider Provider,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bSubmittingNativeAction || Provider.Id.IsNone() || ReservedRecoveryProvider(Provider.Id) ||
        Provider.Version<1 || Provider.MinimumReadableVersion<1 || Provider.MinimumReadableVersion>Provider.Version ||
        !Provider.Capture || !Provider.Restore || CombatRecoveryProviders.Contains(Provider.Id))
    { Error=TEXT("Native recovery registration requires a unique installed factory and explicit version range."); return false; }
    const FName Id=Provider.Id;
    const int32 Minimum=Provider.MinimumReadableVersion,Maximum=Provider.Version;
    CombatRecoveryProviders.Add(Id,MoveTemp(Provider));
    const auto Retry=PendingNativeRecoveryRetry;
    if (Retry.Ruler.IsValid() && Retry.Receipt.IsValid() && Retry.Provider==Id &&
        Retry.Version>=Minimum && Retry.Version<=Maximum && bCoreReady && !OwnedLuminousTurnBattle)
    {
        // Registration is an availability event, not user selection.
        const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        if (Session && Session->IsBoundToStoredRuler() && Session->BoundRulerId==Retry.Ruler)
        {
            bool Restored=false; FString RecoveryError;
            if (!RestoreOwnedNativeEncounterForReceipt(Retry.Ruler,Retry.Receipt,Restored,RecoveryError))
                NativeEncounterRecoveryStatus=RecoveryError;
        }
    }
    return true;
}
bool UOGGameCoreSubsystem::UnregisterCombatRecoveryProvider(FName Provider,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bSubmittingNativeAction || (OwnedLuminousTurnBattle && ActiveNativeRecoveryProvider==Provider))
    { Error=TEXT("An active encounter still owns this native recovery provider."); return false; }
    if (!CombatRecoveryProviders.Remove(Provider)) { Error=TEXT("Native recovery provider is not registered."); return false; }
    return true;
}
bool UOGGameCoreSubsystem::CaptureCombatRecoveryProvider(FName Provider,const FOGTurnBattle& Battle,
    const FOGEntityId& Ruler,int32& Version,FString& Payload,FString& Error) const
{
    Payload.Reset(); Version=1;
    if (ReservedRecoveryProvider(Provider))
    {
        TArray<FOGNativeCombatAuthorityRequirement> Required;
        if (!FOGNativeCombatMechanisms::CollectAuthorities(Battle.GetState().Units,Required,Error) ||
            !FOGNativeCombatMechanisms::IsCompatibleBuiltinRecovery(Provider,Required))
        { if (Error.IsEmpty()) Error=TEXT("Encounter recovery authority closure changed."); return false; }
        return Provider!=TEXT("core.mechanisms") || FOGNativeCombatMechanisms::EncodeAuthorities(Required,Payload,Error);
    }
    const auto* Registered=CombatRecoveryProviders.Find(Provider);
    if (!Registered || !WorldStore || !WorldStore->IsOpen())
    { Error=TEXT("The encounter's installed native recovery provider is unavailable."); return false; }
    const auto Factory=*Registered; Version=Factory.Version;
    const IOGWorldStore* SourceStore=WorldStore.Get();
    FOGCanonicalReadStamp Before,After;
    if (!SourceStore->TryGetActiveTransactionReadStamp(Before))
    { Error=TEXT("Native recovery capture requires the canonical action transaction."); return false; }
    if (!Factory.Capture(Battle,*SourceStore,Ruler,Payload,Error)) return false;
    if (WorldStore.Get()!=SourceStore || !SourceStore->TryGetActiveTransactionReadStamp(After) || After!=Before)
    { Error=TEXT("Recovery codec changed its canonical transaction while capturing a checkpoint."); return false; }
    if (Payload.Len()>1024*1024) { Error=TEXT("Native recovery provider payload exceeds its data budget."); return false; }
    return true;
}
bool UOGGameCoreSubsystem::RestoreCombatRecoveryProvider(FName Provider,int32 Version,const FString& Payload,
    const FOGEntityId& Ruler,FOGCombatRecoveryBindings& Bindings,FString& Error)
{
    if (!WorldStore || !WorldStore->IsOpen() || !Ruler.IsValid())
    { Error=TEXT("Native callback recovery requires the reopened canonical World."); return false; }
    if (ReservedRecoveryProvider(Provider))
    {
        if (Version!=1 || Payload.Len()>1024*1024)
        { Error=TEXT("Built-in native callback recovery version/data is inconsistent."); return false; }
        TArray<FOGNativeCombatAuthorityRequirement> Required;
        if (Provider==TEXT("core.mechanisms"))
        {
            if (!FOGNativeCombatMechanisms::DecodeAuthorities(Payload,Required,Error)) return false;
        }
        else
        {
            if (!Payload.IsEmpty()) { Error=TEXT("Unexpected legacy recovery payload."); return false; }
            if (Provider!=TEXT("core.native"))
            {
                const auto* A=FOGNativeCombatMechanisms::FindAuthority(Provider);
                if (!A || !A->bLegacySingleProviderCheckpoint)
                { Error=TEXT("Legacy native recovery authority is unavailable."); return false; }
                FOGNativeCombatAuthorityRequirement R; R.Id=Provider; R.Version=1; Required.Add(R);
            }
        }
        if (!Required.IsEmpty())
            Bindings.RebindSpecialized=[this,Ruler,Required=MoveTemp(Required)](FOGTurnBattle& Battle,FString& Failure)
            {
                return WorldStore && WorldStore->IsOpen() &&
                    FOGNativeCombatMechanisms::BindAuthorities(Battle,*WorldStore,Ruler,Required,{},Failure);
            };
        return true;
    }
    const auto* Registered=CombatRecoveryProviders.Find(Provider);
    if (!Registered || Version<Registered->MinimumReadableVersion || Version>Registered->Version || Payload.Len()>1024*1024)
    { Error=TEXT("The saved encounter needs an installed recovery factory supporting its recorded version."); return false; }
    const auto Factory=*Registered;
    return Factory.Restore(*WorldStore,Ruler,Version,Payload,Bindings,Error);
}
