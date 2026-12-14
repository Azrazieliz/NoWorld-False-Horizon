#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGRecoveryCatalogService.h"

/** Presentation can narrow the choices, never qualify an image for import.
 * Accept only paths and identities minted by this app's actual capture paths.
 * A loose .db, a foreign entry, a picker cancellation or a recovered catalog
 * with unknown metadata must not become a one-tap file operation. */
namespace OGNativeRecoveryCatalog
{
    FName Kind(const FOGBackupCatalogEntry& Entry);
    bool IsActionable(const FOGBackupCatalogEntry& Entry);
    bool IsSameEntry(const FOGBackupCatalogEntry& A,const FOGBackupCatalogEntry& B);
    bool IsImportPick(const FString& Path);
}
