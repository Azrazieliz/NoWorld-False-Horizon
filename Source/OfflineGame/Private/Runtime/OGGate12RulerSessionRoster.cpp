#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGManifestationManagementService.h"
#include "Misc/ScopeExit.h"

bool UOGGate12RulerSessionSubsystem::SetOwnedManifestationFlag(const FOGContentId& IdentityId,
    const FOGEntityId& ManifestationId,FName Flag,bool bValue,FString& Error)
{
    Error.Reset();
    if (Flag!=TEXT("favorite")&&Flag!=TEXT("protected")&&Flag!=TEXT("locked"))
    { Error=TEXT("Unknown Manifestation management command."); return false; }
    UOGGameCoreSubsystem* Core=nullptr; IOGWorldStore* Store=nullptr;
    if (!ResolveStore(Core,Store,Error)||!Store->BeginTransaction(Error)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store->RollbackTransaction(RollbackError); } };
    FOGCharacterManifestationRecord Current;
    if (!ValidateOwnedDevelopmentTarget(*Store,IdentityId,ManifestationId,Current,Error)) return false;
    bool Found=false;
    FOGManifestationManagementMetadataRecord Metadata;
    if (!Store->TryReadManifestationManagementMetadata(ManifestationId,Found,Metadata,Error)) return false;
    if (Flag==TEXT("favorite")) Metadata.bFavorite=bValue;
    else if (Flag==TEXT("protected")) Metadata.bProtected=bValue;
    else Metadata.bLocked=bValue;
    if (!FOGManifestationManagementService(*Store).SetFlags(ManifestationId,Metadata.bFavorite,
        Metadata.bProtected,Metadata.bLocked,Core->GetCanonicalWorldTick(),Error)||!Store->CommitTransaction(Error)) return false;
    Committed=true;
    RefreshCanonicalProjections(Error);
    return true; // A projection warning must not turn a committed metadata action into failure.
}

bool UOGGate12RulerSessionSubsystem::RenameOwnedManifestation(const FOGContentId& IdentityId,
    const FOGEntityId& ManifestationId,const FString& BuildLabel,FString& Error)
{
    Error.Reset();
    UOGGameCoreSubsystem* Core=nullptr; IOGWorldStore* Store=nullptr;
    if (!ResolveStore(Core,Store,Error)||!Store->BeginTransaction(Error)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store->RollbackTransaction(RollbackError); } };
    FOGCharacterManifestationRecord Current;
    if (!ValidateOwnedDevelopmentTarget(*Store,IdentityId,ManifestationId,Current,Error)) return false;
    if (!FOGManifestationManagementService(*Store).SetBuildLabel(ManifestationId,BuildLabel.TrimStartAndEnd(),
        Core->GetCanonicalWorldTick(),Error)||!Store->CommitTransaction(Error)) return false;
    Committed=true;
    RefreshCanonicalProjections(Error);
    return true;
}
