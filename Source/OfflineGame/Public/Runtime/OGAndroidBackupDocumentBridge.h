#pragma once

#include "CoreMinimal.h"

/**
 * Android Storage Access Framework bridge for uninstall-safe world backup
 * export/import. The platform picker owns the external URI; the canonical
 * world remains internal and is copied only after explicit user selection.
 */
class OFFLINEGAME_API FOGAndroidBackupDocumentBridge
{
public:
    /** Request accepted only for a pinned catalog image or installed SHA-256.
     * Success here does not mean the external document has been written. */
    static bool LaunchExport(
        const FString& SourceBackupPath,
        const FString& SuggestedFileName,
        FString& OutError,
        const FString& ExpectedCatalogHash = FString());

    static bool LaunchImport(
        const FString& InternalDestinationPath,
        FString& OutError,
        const FString& ExpectedSha256 = FString(),
        int64 MaximumBytes = 0);

    /** Exact internal file published by the accepted Android document pick. */
    static bool HasCompletedImport(const FString& InternalDestinationPath);
    /** Last picker outcome for this exact private path, never a provider URI. */
    static FName GetImportOutcome(const FString& InternalDestinationPath);
    /** Read-only, foreground-selected production folder. Staging conveys no
     * installation authority and never counts as a world restore pick. */
    static bool LaunchDeliveryFolder(const FString& StagingRoot,FString& OutError,const FString& CatalogChoice=FString());
    static void CancelDeliveryFolder();
    static bool DeliveryFolderStatus(FString& StageId,int32& Complete,int32& Total,FName& Problem);

    /** Choose a writable Android SAF tree for rotating external snapshots. */
    static bool ChooseAutomaticBackupFolder(FString& OutError);
    static bool ShouldQueueAutomaticBackup();
    /** Bind the exact grant and absent staging slot before writing. A
     * recovered image consumes the attempt without a new SQLite copy. */
    static bool ReserveAutomaticBackup(const FString& SourcePath,const FString& Name,
        FString& OutToken,bool& bOutResumed,FString& OutError);
    static bool PinAutomaticBackup(const FString& Token,FString& OutError);
    static void RefuseAutomaticBackup(const FString& Token);
    static bool QueueAutomaticBackup(const FString& SourcePath,const FString& Name,
        const FString& Token,FString& OutError);
    static FName GetAutomaticBackupState();

    /** Manual picker state and user-safe detail. Provider URIs stay in Java. */
    static FName GetTransferState(
        FString& OutDetail);
};
