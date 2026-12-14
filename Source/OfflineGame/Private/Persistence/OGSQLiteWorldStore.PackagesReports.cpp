#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteExactInteger.h"

#include "sqlite/sqlite3.h"

namespace
{
bool BindP14Text(sqlite3_stmt* Statement, int32 Index, const FString& Value)
{
    FTCHARToUTF8 Utf8(*Value);
    return sqlite3_bind_text(
        Statement,
        Index,
        Utf8.Get(),
        Utf8.Length(),
        SQLITE_TRANSIENT) == SQLITE_OK;
}

FString P14Text(sqlite3_stmt* Statement, int32 Column)
{
    const unsigned char* Value = sqlite3_column_text(Statement, Column);
    return Value ? UTF8_TO_TCHAR(reinterpret_cast<const char*>(Value)) : FString();
}

// Entity/content references must not collapse to a different identifier when
// converted from SQLite bytes (e.g. embedded NUL or a malformed UTF-8 tail).
FString P14IdentityText(sqlite3_stmt* Statement, int32 Column)
{
    if (sqlite3_column_type(Statement, Column) != SQLITE_TEXT) return {};
    const unsigned char* Raw = sqlite3_column_text(Statement, Column);
    if (!Raw) return {};
    const int32 Bytes = sqlite3_column_bytes(Statement, Column);
    FString Text = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Raw));
    const FTCHARToUTF8 RoundTrip(*Text);
    if (Bytes <= 0 || Bytes != RoundTrip.Length() ||
        FMemory::Memcmp(Raw, RoundTrip.Get(), Bytes) != 0) return {};
    return Text;
}

FOGEntityId P14Entity(const FString& Value)
{
    if (Value.IsEmpty())
    {
        return FOGEntityId();
    }

    FGuid Guid;
    return FGuid::Parse(Value, Guid) ? FOGEntityId(Guid) : FOGEntityId();
}

bool BindP14OptionalEntity(sqlite3_stmt* Statement, int32 Index, const FOGEntityId& Value)
{
    return Value.IsValid()
        ? BindP14Text(Statement, Index, Value.ToString())
        : sqlite3_bind_null(Statement, Index) == SQLITE_OK;
}

bool BindP14OptionalTick(sqlite3_stmt* Statement, int32 Index, bool bHasValue, int64 Value)
{
    return bHasValue
        ? sqlite3_bind_int64(Statement, Index, Value) == SQLITE_OK
        : sqlite3_bind_null(Statement, Index) == SQLITE_OK;
}

bool ReadP14Count(sqlite3* Database, const char* Sql, int32& OutCount, FString& OutError)
{
    OutCount = 0;
    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = TEXT("Failed to prepare migration-0014 validation query.");
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step != SQLITE_ROW || !OGSQLiteExactInteger::InRange(Statement, 0, 0, MAX_int32))
    {
        OutError = TEXT("Migration 0014 could not determine an exact invalid-row count.");
        sqlite3_finalize(Statement);
        return false;
    }

    OutCount = sqlite3_column_int(Statement, 0);
    if (sqlite3_step(Statement) != SQLITE_DONE)
    {
        OutError = TEXT("Migration 0014 could not finish reading the invalid-row count.");
        sqlite3_finalize(Statement);
        return false;
    }
    sqlite3_finalize(Statement);
    return true;
}

// Prove acyclicity without materializing every reachable pair. A chain
// of N editions should not create N*(N-1)/2 rows in SQLite's memory temp
// store on each open or recovery. Keep counts per participating ID; after
// the first scan, replay each outgoing range once via the original PK.
bool ValidateP14DependencyOrder(sqlite3* Database,FString& Error)
{
    struct FCounts { int64 Incoming=0; int64 Outgoing=0; };
    TMap<FOGContentId,FCounts> Counts;
    sqlite3_stmt* Statement=nullptr;
    const auto Refuse=[&](const TCHAR* Message)
    {
        Error=Message;
        sqlite3_finalize(Statement);
        return false;
    };
    const char* Scan="SELECT d.package_id,d.dependency_package_id,p.package_id,r.package_id "
        "FROM package_dependencies d "
        "LEFT JOIN content_packages p ON p.package_id=d.package_id "
        "LEFT JOIN content_packages r ON r.package_id=d.dependency_package_id "
        "ORDER BY d.package_id,d.dependency_package_id;";
    if (sqlite3_prepare_v2(Database,Scan,-1,&Statement,nullptr)!=SQLITE_OK)
        return Refuse(TEXT("Migration 0014 could not prepare the package edge scan."));
    FOGContentId LastOwner,LastProvider;
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW)
            return Refuse(TEXT("Migration 0014 could not read the package edge scan."));
        FOGContentId Owner(P14IdentityText(Statement,0));
        FOGContentId Provider(P14IdentityText(Statement,1));
        if (!Owner.IsValid() || !Provider.IsValid() || Owner==Provider ||
            (Owner==LastOwner && Provider==LastProvider) ||
            !Owner.Value.Equals(P14IdentityText(Statement,2),ESearchCase::CaseSensitive) ||
            !Provider.Value.Equals(P14IdentityText(Statement,3),ESearchCase::CaseSensitive))
            return Refuse(TEXT("Migration 0014 has a missing, malformed or repeated package dependency."));
        ++Counts.FindOrAdd(Owner).Outgoing;
        ++Counts.FindOrAdd(Provider).Incoming;
        LastOwner=MoveTemp(Owner);
        LastProvider=MoveTemp(Provider);
    }
    sqlite3_finalize(Statement);
    Statement=nullptr;
    if (Counts.IsEmpty()) return true;
    TArray<FOGContentId> Pending;
    for (const auto& Pair:Counts)
        if (Pair.Value.Incoming==0) Pending.Add(Pair.Key);
    const char* Seek="SELECT dependency_package_id FROM package_dependencies WHERE package_id=?1 "
        "ORDER BY dependency_package_id;";
    if (sqlite3_prepare_v2(Database,Seek,-1,&Statement,nullptr)!=SQLITE_OK)
        return Refuse(TEXT("Migration 0014 could not prepare ordered package dependency reads."));
    int32 Finished=0;
    while (!Pending.IsEmpty())
    {
        const FOGContentId Owner=Pending.Pop(EAllowShrinking::No);
        const auto& Degree=Counts.FindChecked(Owner);
        ++Finished;
        if (!Degree.Outgoing) continue;
        if (!BindP14Text(Statement,1,Owner.Value))
            return Refuse(TEXT("Migration 0014 could not bind a package dependency owner."));
        int64 Seen=0;
        for (;;)
        {
            const int32 Step=sqlite3_step(Statement);
            if (Step==SQLITE_DONE) break;
            if (Step!=SQLITE_ROW)
                return Refuse(TEXT("Migration 0014 could not finish ordered package dependency reads."));
            FOGContentId Provider(P14IdentityText(Statement,0));
            auto* Child=Counts.Find(Provider);
            if (!Provider.IsValid() || !Child || Child->Incoming<=0 || ++Seen>Degree.Outgoing)
                return Refuse(TEXT("Migration 0014 package dependency evidence changed during validation."));
            if (--Child->Incoming==0) Pending.Add(MoveTemp(Provider));
        }
        if (Seen!=Degree.Outgoing || sqlite3_reset(Statement)!=SQLITE_OK)
            return Refuse(TEXT("Migration 0014 could not reconcile package dependency counts."));
    }
    sqlite3_finalize(Statement);
    if (Finished!=Counts.Num())
    { Error=TEXT("Migration 0014 contains a package dependency cycle."); return false; }
    return true;
}
}

bool FOGSQLiteWorldStore::UpsertContentPackageRecord(
    const FOGContentPackageRecord& Package,
    FString& OutError)
{
    OutError.Reset();

    if (!Package.PackageId.IsValid() ||
        Package.Version <= 0 ||
        Package.ContentHash.IsEmpty() ||
        Package.Category.IsNone() ||
        Package.StorageClass.IsNone() ||
        Package.SealedState.IsNone() ||
        Package.DownloadState.IsNone() ||
        (Package.bActivated && (!Package.bInstalled || !Package.bValidated || Package.DownloadState != TEXT("installed"))))
    {
        OutError = TEXT("Content package record is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO content_packages("
        "package_id, version, content_hash, installed, validated, activated, manifest_json, "
        "category, install_uri, storage_class, sealed_state, download_state, compatibility_json"
        ") VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(package_id) DO UPDATE SET "
        "version = excluded.version, content_hash = excluded.content_hash, "
        "installed = excluded.installed, validated = excluded.validated, "
        "activated = CASE "
        "WHEN content_packages.version = excluded.version "
        "AND content_packages.content_hash = excluded.content_hash "
        "AND excluded.installed = 1 AND excluded.validated = 1 "
        "THEN excluded.activated ELSE 0 END, "
        "manifest_json = excluded.manifest_json, category = excluded.category, "
        "install_uri = excluded.install_uri, storage_class = excluded.storage_class, "
        "sealed_state = excluded.sealed_state, download_state = excluded.download_state, "
        "compatibility_json = excluded.compatibility_json "
        "WHERE typeof(content_packages.version) = 'integer' AND content_packages.version BETWEEN 1 AND 2147483647 "
        "AND typeof(content_packages.installed) = 'integer' AND content_packages.installed IN (0,1) "
        "AND typeof(content_packages.validated) = 'integer' AND content_packages.validated IN (0,1) "
        "AND typeof(content_packages.activated) = 'integer' AND content_packages.activated IN (0,1);";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare content package record upsert"));
        return false;
    }

    const bool bSucceeded =
        BindP14Text(Statement, 1, Package.PackageId.ToString()) &&
        sqlite3_bind_int(Statement, 2, Package.Version) == SQLITE_OK &&
        BindP14Text(Statement, 3, Package.ContentHash) &&
        sqlite3_bind_int(Statement, 4, Package.bInstalled ? 1 : 0) == SQLITE_OK &&
        sqlite3_bind_int(Statement, 5, Package.bValidated ? 1 : 0) == SQLITE_OK &&
        sqlite3_bind_int(Statement, 6, Package.bActivated ? 1 : 0) == SQLITE_OK &&
        BindP14Text(Statement, 7, Package.ManifestJson.IsEmpty() ? TEXT("{}") : Package.ManifestJson) &&
        BindP14Text(Statement, 8, Package.Category.ToString()) &&
        BindP14Text(Statement, 9, Package.InstallUri) &&
        BindP14Text(Statement, 10, Package.StorageClass.ToString()) &&
        BindP14Text(Statement, 11, Package.SealedState.ToString()) &&
        BindP14Text(Statement, 12, Package.DownloadState.ToString()) &&
        BindP14Text(Statement, 13, Package.CompatibilityJson.IsEmpty() ? TEXT("{}") : Package.CompatibilityJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert content package record"));
    }
    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
        OutError = TEXT("A retained package has an inexact revision or lifecycle flags; no replacement was made.");
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::TryReadContentPackageRecord(
    const FOGContentId& PackageId,
    bool& bOutFound,
    FOGContentPackageRecord& OutPackage,
    FString& OutError) const
{
    bOutFound = false;
    OutPackage = FOGContentPackageRecord();
    OutError.Reset();

    if (!PackageId.IsValid())
    {
        OutError = TEXT("Content package lookup requires a valid Package ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT version, content_hash, installed, validated, activated, manifest_json, "
        "category, install_uri, storage_class, sealed_state, download_state, compatibility_json "
        "FROM content_packages WHERE package_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare content package record read"));
        return false;
    }

    if (!BindP14Text(Statement, 1, PackageId.ToString()))
    {
        OutError = LastError(TEXT("Bind content package record read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 0, 1, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 2, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, 0, 1))
        {
            OutError = TEXT("Stored content package revision or lifecycle flags are not exact canonical values.");
            sqlite3_finalize(Statement);
            return false;
        }
        OutPackage.PackageId = PackageId;
        OutPackage.Version = sqlite3_column_int(Statement, 0);
        OutPackage.ContentHash = P14IdentityText(Statement, 1);
        OutPackage.bInstalled = sqlite3_column_int(Statement, 2) != 0;
        OutPackage.bValidated = sqlite3_column_int(Statement, 3) != 0;
        OutPackage.bActivated = sqlite3_column_int(Statement, 4) != 0;
        OutPackage.ManifestJson = P14Text(Statement, 5);
        OutPackage.Category = FName(*P14Text(Statement, 6));
        OutPackage.InstallUri = P14Text(Statement, 7);
        OutPackage.StorageClass = FName(*P14Text(Statement, 8));
        OutPackage.SealedState = FName(*P14Text(Statement, 9));
        OutPackage.DownloadState = FName(*P14Text(Statement, 10));
        OutPackage.CompatibilityJson = P14Text(Statement, 11);

        if (OutPackage.Version <= 0 ||
            OutPackage.ContentHash.IsEmpty() ||
            OutPackage.Category.IsNone() ||
            OutPackage.StorageClass.IsNone() ||
            OutPackage.SealedState.IsNone() ||
            OutPackage.DownloadState.IsNone())
        {
            OutError = TEXT("Stored content package record is invalid.");
            OutPackage = FOGContentPackageRecord();
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read content package record"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListPackageIdsPage(const FOGContentId& Boundary,bool bReverse,int32 Limit,
    TArray<FOGContentId>& Out,FString& Error) const
{
    Out.Reset();
    Error.Reset();
    if (Limit<=0 || (!Boundary.IsEmpty() && !Boundary.IsValid()))
    { Error=TEXT("Invalid package seek or page size."); return false; }
    // Keep the index predicate separate from the empty-boundary case.
    // No OFFSET and no reads of manifests outside this page.
    const bool bFirst=Boundary.IsEmpty();
    const char* Sql=bReverse?
        (bFirst?"SELECT package_id FROM content_packages ORDER BY package_id DESC LIMIT ?1;":
            "SELECT package_id FROM content_packages WHERE package_id<?2 ORDER BY package_id DESC LIMIT ?1;"):
        (bFirst?"SELECT package_id FROM content_packages ORDER BY package_id LIMIT ?1;":
            "SELECT package_id FROM content_packages WHERE package_id>?2 ORDER BY package_id LIMIT ?1;");
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK ||
        sqlite3_bind_int(Statement,1,Limit)!=SQLITE_OK || (!bFirst && !BindP14Text(Statement,2,Boundary.Value)))
    {
        Error=LastError(TEXT("Prepare or bind package identity page"));
        sqlite3_finalize(Statement);
        return false;
    }
    TArray<FOGContentId> Result;
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW)
        {
            Error=LastError(TEXT("Read package identity page"));
            sqlite3_finalize(Statement);
            return false;
        }
        FOGContentId Id(P14IdentityText(Statement,0));
        if (!Id.IsValid() || Id==Boundary || (!Result.IsEmpty() && Result.Last()==Id))
        {
            Error=TEXT("Invalid package identity in the requested page.");
            sqlite3_finalize(Statement);
            return false;
        }
        Result.Add(MoveTemp(Id));
    }
    sqlite3_finalize(Statement);
    Out=MoveTemp(Result);
    return true;
}

bool FOGSQLiteWorldStore::ListContentPackageRecords(
    TArray<FOGContentPackageRecord>& OutPackages,
    FString& OutError) const
{
    OutPackages.Reset();
    OutError.Reset();

    sqlite3_stmt* Statement = nullptr;
    const char* Sql = "SELECT package_id FROM content_packages ORDER BY package_id;";
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare content package record list"));
        return false;
    }

    TArray<FOGContentId> PackageIds;
    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read content package record list"));
            sqlite3_finalize(Statement);
            return false;
        }

        FOGContentId Id(P14IdentityText(Statement, 0));
        if (!Id.IsValid())
        {
            OutError = TEXT("Stored package list contains an invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }
        PackageIds.Add(MoveTemp(Id));
    }
    sqlite3_finalize(Statement);

    for (const FOGContentId& Id : PackageIds)
    {
        bool bFound = false;
        FOGContentPackageRecord Package;
        if (!TryReadContentPackageRecord(Id, bFound, Package, OutError) || !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError = TEXT("Content package disappeared during list read.");
            }
            OutPackages.Reset();
            return false;
        }
        OutPackages.Add(MoveTemp(Package));
    }

    return true;
}

bool FOGSQLiteWorldStore::UpsertPackageDependency(
    const FOGPackageDependencyRecord& Dependency,
    FString& OutError)
{
    OutError.Reset();

    if (!Dependency.PackageId.IsValid() ||
        !Dependency.DependencyPackageId.IsValid() ||
        Dependency.PackageId == Dependency.DependencyPackageId ||
        Dependency.MinimumVersion <= 0)
    {
        OutError = TEXT("Package dependency is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO package_dependencies(package_id, dependency_package_id, minimum_version) "
        "VALUES(?, ?, ?) "
        "ON CONFLICT(package_id, dependency_package_id) DO UPDATE SET "
        "minimum_version = excluded.minimum_version "
        "WHERE typeof(package_dependencies.minimum_version) = 'integer' "
        "AND package_dependencies.minimum_version BETWEEN 1 AND 2147483647;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare package dependency upsert"));
        return false;
    }

    const bool bSucceeded =
        BindP14Text(Statement, 1, Dependency.PackageId.ToString()) &&
        BindP14Text(Statement, 2, Dependency.DependencyPackageId.ToString()) &&
        sqlite3_bind_int(Statement, 3, Dependency.MinimumVersion) == SQLITE_OK &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert package dependency"));
    }
    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
        OutError = TEXT("A retained package edge has an inexact minimum revision; no replacement was made.");
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::ClearPackageDependencies(const FOGContentId& Id,FString& Error)
{
    Error.Reset();
    if (!Id.IsValid() || !IsWriteTransactionActive())
    { Error=TEXT("Package dependency replacement requires a valid identity and an active installation transaction."); return false; }
    // Validate before the first deletion. Never let a graph replacement launder
    // an unreadable historical edge into a new apparently consistent revision.
    TArray<FOGPackageDependencyRecord> Previous;
    if (!ListPackageDependencies(Id,Previous,Error)) return false;
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,"DELETE FROM package_dependencies WHERE package_id=?;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare package dependency replacement")); return false; }
    const bool bOk=BindP14Text(Statement,1,Id.ToString()) && sqlite3_step(Statement)==SQLITE_DONE;
    if (!bOk) Error=LastError(TEXT("Clear package dependencies for replacement"));
    sqlite3_finalize(Statement);
    return bOk;
}

bool FOGSQLiteWorldStore::ListPackageDependencies(
    const FOGContentId& PackageId,
    TArray<FOGPackageDependencyRecord>& OutDependencies,
    FString& OutError) const
{
    OutDependencies.Reset();
    OutError.Reset();

    if (!PackageId.IsValid())
    {
        OutError = TEXT("Package dependency list requires a valid Package ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT dependency_package_id, minimum_version FROM package_dependencies "
        "WHERE package_id = ? ORDER BY dependency_package_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare package dependency list"));
        return false;
    }

    if (!BindP14Text(Statement, 1, PackageId.ToString()))
    {
        OutError = LastError(TEXT("Bind package dependency list"));
        sqlite3_finalize(Statement);
        return false;
    }

    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read package dependency list"));
            sqlite3_finalize(Statement);
            OutDependencies.Reset();
            return false;
        }

        if (!OGSQLiteExactInteger::InRange(Statement, 1, 1, MAX_int32))
        {
            OutError = TEXT("Stored package dependency minimum revision is not an exact positive int32.");
            sqlite3_finalize(Statement);
            OutDependencies.Reset();
            return false;
        }
        FOGPackageDependencyRecord Row;
        Row.PackageId = PackageId;
        Row.DependencyPackageId = FOGContentId(P14IdentityText(Statement, 0));
        Row.MinimumVersion = sqlite3_column_int(Statement, 1);

        if (!Row.DependencyPackageId.IsValid() || Row.DependencyPackageId == PackageId || Row.MinimumVersion <= 0)
        {
            OutError = TEXT("Stored package dependency is invalid.");
            sqlite3_finalize(Statement);
            OutDependencies.Reset();
            return false;
        }
        OutDependencies.Add(MoveTemp(Row));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListPackageDependentIds(const FOGContentId& Provider,
    TArray<FOGContentId>& Out,FString& Error) const
{
    Out.Reset();
    Error.Reset();
    if (!Provider.IsValid())
    { Error=TEXT("Package dependent lookup requires a valid provider."); return false; }
    sqlite3_stmt* Statement=nullptr;
    const char* Sql="SELECT package_id,minimum_version FROM package_dependencies "
        "WHERE dependency_package_id=?1 ORDER BY package_id;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK ||
        !BindP14Text(Statement,1,Provider.ToString()))
    {
        Error=LastError(TEXT("Prepare or bind direct package dependents"));
        sqlite3_finalize(Statement);
        return false;
    }
    TArray<FOGContentId> Result;
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW)
        {
            Error=LastError(TEXT("Read direct package dependents"));
            sqlite3_finalize(Statement);
            return false;
        }
        FOGContentId Parent(P14IdentityText(Statement,0));
        if (!Parent.IsValid() || Parent==Provider || (!Result.IsEmpty() && Parent==Result.Last()) ||
            !OGSQLiteExactInteger::InRange(Statement,1,1,MAX_int32))
        {
            Error=TEXT("Invalid reverse package edge or revision.");
            sqlite3_finalize(Statement);
            return false;
        }
        Result.Add(MoveTemp(Parent));
    }
    sqlite3_finalize(Statement);
    Out=MoveTemp(Result);
    return true;
}

bool FOGSQLiteWorldStore::UpsertReport(
    const FOGReportRecord& Report,
    int64 CreatedEntityWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Report.ReportId.IsValid() ||
        !Report.OwnerEntityId.IsValid() ||
        Report.Category.IsNone() ||
        Report.CreatedWorldTick < 0 ||
        CreatedEntityWorldTick != Report.CreatedWorldTick ||
        (Report.bAcknowledged &&
         Report.AcknowledgedWorldTick < Report.CreatedWorldTick))
    {
        OutError = TEXT("Report record is invalid.");
        return false;
    }

    // The entity and its projection remain atomic even when a caller owns
    // an outer transaction. A refused projection must not bump its revision.
    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail = [this, &OutError](const FString& Error)
    {
        OutError = Error;
        FString RollbackError;
        if (!RollbackTransaction(RollbackError) && !RollbackError.IsEmpty())
        {
            OutError += FString::Printf(TEXT(" | Report rollback failed: %s"), *RollbackError);
        }
        return false;
    };

    FString Error,ExistingJson;
    bool Found=false;
    FName ExistingKind;
    int64 ExistingRevision=0;
    if (!TryReadEntity(Report.ReportId,Found,ExistingKind,ExistingJson,ExistingRevision,Error))
        return Fail(Error);
    if (Found && ExistingKind!=TEXT("report"))
        return Fail(TEXT("Report identity is already owned by another canonical entity kind."));

    if (!UpsertEntity(
            Report.ReportId,
            FName(TEXT("report")),
            CreatedEntityWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO reports(report_entity_id, owner_entity_id, source_world_event_id, category, "
        "priority, created_world_tick, acknowledged_world_tick, payload_json) "
        "SELECT ?, ?, ?, ?, ?, ?, ?, ? "
        "WHERE (?3 IS NULL OR EXISTS (SELECT 1 FROM world_events e WHERE e.event_id = ?3 "
        "AND typeof(e.world_tick) = 'integer' AND e.world_tick >= 0 AND e.world_tick <= ?6)) "
        "ON CONFLICT(report_entity_id) DO UPDATE SET "
        "category = excluded.category, "
        "priority = excluded.priority, acknowledged_world_tick = excluded.acknowledged_world_tick, "
        "payload_json = excluded.payload_json "
        "WHERE reports.owner_entity_id = excluded.owner_entity_id "
        "AND reports.source_world_event_id IS excluded.source_world_event_id "
        "AND typeof(reports.priority) = 'integer' AND reports.priority BETWEEN -2147483648 AND 2147483647 "
        "AND typeof(reports.created_world_tick) = 'integer' "
        "AND reports.created_world_tick = excluded.created_world_tick "
        "AND (reports.acknowledged_world_tick IS NULL OR "
        "(typeof(reports.acknowledged_world_tick) = 'integer' "
        "AND reports.acknowledged_world_tick >= reports.created_world_tick "
        "AND excluded.acknowledged_world_tick IS NOT NULL AND "
        "excluded.acknowledged_world_tick >= reports.acknowledged_world_tick));";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        return Fail(LastError(TEXT("Prepare report upsert")));
    }

    const bool bSucceeded =
        BindP14Text(Statement, 1, Report.ReportId.ToString()) &&
        BindP14Text(Statement, 2, Report.OwnerEntityId.ToString()) &&
        BindP14OptionalEntity(Statement, 3, Report.SourceWorldEventId) &&
        BindP14Text(Statement, 4, Report.Category.ToString()) &&
        sqlite3_bind_int(Statement, 5, Report.Priority) == SQLITE_OK &&
        sqlite3_bind_int64(Statement, 6, Report.CreatedWorldTick) == SQLITE_OK &&
        BindP14OptionalTick(Statement, 7, Report.bAcknowledged, Report.AcknowledgedWorldTick) &&
        BindP14Text(Statement, 8, Report.PayloadJson.IsEmpty() ? TEXT("{}") : Report.PayloadJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    const FString SqlError = !bSucceeded ? LastError(TEXT("Upsert report")) :
        (!bAccepted ? TEXT("Report recipient, source or exact priority/chronology is invalid, changed or regressed.") : TEXT(""));
    sqlite3_finalize(Statement);

    if (!bAccepted)
    {
        return Fail(SqlError);
    }

    if (!CommitTransaction(OutError))
    {
        return Fail(OutError);
    }
    return true;
}

bool FOGSQLiteWorldStore::TryReadReport(
    const FOGEntityId& ReportId,
    bool& bOutFound,
    FOGReportRecord& OutReport,
    FString& OutError) const
{
    bOutFound = false;
    OutReport = FOGReportRecord();
    OutError.Reset();

    if (!ReportId.IsValid())
    {
        OutError = TEXT("Report lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT r.owner_entity_id, r.source_world_event_id, r.category, r.priority, r.created_world_tick, "
        "r.acknowledged_world_tick, r.payload_json, e.world_tick "
        "FROM reports r LEFT JOIN world_events e ON e.event_id = r.source_world_event_id "
        "WHERE r.report_entity_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare report read"));
        return false;
    }

    if (!BindP14Text(Statement, 1, ReportId.ToString()))
    {
        OutError = LastError(TEXT("Bind report read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 3, MIN_int32, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, 0, MAX_int64))
        {
            OutError = TEXT("Stored Report priority or creation tick is not an exact canonical integer.");
            sqlite3_finalize(Statement);
            return false;
        }
        const int64 Created = sqlite3_column_int64(Statement, 4);
        const bool bHasSource = sqlite3_column_type(Statement, 1) != SQLITE_NULL;
        const FOGEntityId Source = P14Entity(P14IdentityText(Statement, 1));
        if ((bHasSource && (!Source.IsValid() || !OGSQLiteExactInteger::InRange(Statement, 7, 0, Created))) ||
            (sqlite3_column_type(Statement, 5) != SQLITE_NULL &&
             !OGSQLiteExactInteger::InRange(Statement, 5, Created, MAX_int64)))
        {
            OutError = TEXT("Stored Report source evidence or acknowledgement has invalid chronology.");
            sqlite3_finalize(Statement);
            return false;
        }
        OutReport.ReportId = ReportId;
        OutReport.OwnerEntityId = P14Entity(P14IdentityText(Statement, 0));
        OutReport.SourceWorldEventId = Source;
        OutReport.Category = FName(*P14Text(Statement, 2));
        OutReport.Priority = sqlite3_column_int(Statement, 3);
        OutReport.CreatedWorldTick = Created;
        if (sqlite3_column_type(Statement, 5) != SQLITE_NULL)
        {
            OutReport.bAcknowledged = true;
            OutReport.AcknowledgedWorldTick = sqlite3_column_int64(Statement, 5);
        }
        OutReport.PayloadJson = P14Text(Statement, 6);

        if (!OutReport.OwnerEntityId.IsValid() || OutReport.Category.IsNone())
        {
            OutError = TEXT("Stored Report is invalid.");
            OutReport = FOGReportRecord();
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read report"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListReportsByOwner(
    const FOGEntityId& OwnerId,
    TArray<FOGReportRecord>& OutReports,
    FString& OutError) const
{
    OutReports.Reset();
    OutError.Reset();

    if (!OwnerId.IsValid())
    {
        OutError = TEXT("Report list requires a valid owner.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT report_entity_id FROM reports WHERE owner_entity_id = ? "
        "ORDER BY acknowledged_world_tick IS NULL DESC, priority DESC, created_world_tick DESC, report_entity_id ASC;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare report list"));
        return false;
    }

    if (!BindP14Text(Statement, 1, OwnerId.ToString()))
    {
        OutError = LastError(TEXT("Bind report list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> Ids;
    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE) break;
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read report list"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId Id = P14Entity(P14IdentityText(Statement, 0));
        if (!Id.IsValid())
        {
            OutError = TEXT("Stored report list contains an invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }
        Ids.Add(Id);
    }
    sqlite3_finalize(Statement);

    for (const FOGEntityId& Id : Ids)
    {
        bool bFound = false;
        FOGReportRecord Report;
        if (!TryReadReport(Id, bFound, Report, OutError) || !bFound || Report.OwnerEntityId != OwnerId)
        {
            if (OutError.IsEmpty()) OutError = TEXT("Report disappeared or changed owner during list read.");
            OutReports.Reset();
            return false;
        }
        OutReports.Add(MoveTemp(Report));
    }
    return true;
}

bool FOGSQLiteWorldStore::CountReportsByOwnerAt(const FOGEntityId& Owner,int64 AtTick,
    int32& OutTotal,int32& OutUnread,FString& Error) const
{
    OutTotal=OutUnread=0;
    Error.Reset();
    if (!Database || !Owner.IsValid() || AtTick<0)
    { Error=TEXT("Report counts require a live store, owner and observation time."); return false; }

    // One snapshot, no JSON, sorting, per-report lookups or materialized ID list.
    // Preserve TryReadReport's exact identity, source and chronology checks rather
    // than silently counting corrupt rows with COUNT(*) or numeric coercion.
    sqlite3_stmt* Statement=nullptr;
    const char* Sql=
        "SELECT r.report_entity_id,r.source_world_event_id,r.category,r.priority,"
        "r.created_world_tick,r.acknowledged_world_tick,e.world_tick "
        "FROM reports r LEFT JOIN world_events e ON e.event_id=r.source_world_event_id "
        "WHERE r.owner_entity_id=? AND (typeof(r.created_world_tick)<>'integer' OR r.created_world_tick<=?);";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare delivered report counts")); return false; }
    if (!BindP14Text(Statement,1,Owner.ToString()) || sqlite3_bind_int64(Statement,2,AtTick)!=SQLITE_OK)
    {
        Error=LastError(TEXT("Bind delivered report counts"));
        sqlite3_finalize(Statement);
        return false;
    }
    int32 Total=0,Unread=0,Step;
    while ((Step=sqlite3_step(Statement))==SQLITE_ROW)
    {
        const FString IdText=P14IdentityText(Statement,0);
        const FOGEntityId Id=P14Entity(IdText);
        const FString Category=P14IdentityText(Statement,2);
        if (Total==MAX_int32 || !Id.IsValid() || !Id.ToString().Equals(IdText,ESearchCase::CaseSensitive) ||
            Category.IsEmpty() || Category.Len()>=NAME_SIZE || Category.Equals(TEXT("None"),ESearchCase::IgnoreCase) ||
            !OGSQLiteExactInteger::InRange(Statement,3,MIN_int32,MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement,4,0,AtTick))
        {
            Error=TEXT("A delivered report cannot be counted with its stored identity or chronology.");
            sqlite3_finalize(Statement);
            return false;
        }
        const int64 Created=sqlite3_column_int64(Statement,4);
        const bool bAcknowledged=sqlite3_column_type(Statement,5)!=SQLITE_NULL;
        if ((bAcknowledged && !OGSQLiteExactInteger::InRange(Statement,5,Created,MAX_int64)) ||
            (sqlite3_column_type(Statement,1)!=SQLITE_NULL &&
                (!P14Entity(P14IdentityText(Statement,1)).IsValid() ||
                 !OGSQLiteExactInteger::InRange(Statement,6,0,Created))))
        {
            Error=TEXT("A delivered report has inconsistent acknowledgement or source evidence.");
            sqlite3_finalize(Statement);
            return false;
        }
        ++Total;
        if (!bAcknowledged || sqlite3_column_int64(Statement,5)>AtTick) ++Unread;
    }
    if (Step!=SQLITE_DONE) Error=LastError(TEXT("Read delivered report counts"));
    const int32 Finalized=sqlite3_finalize(Statement);
    if (Step!=SQLITE_DONE || Finalized!=SQLITE_OK)
    {
        if (Error.IsEmpty()) Error=TEXT("Could not finish reading report counts.");
        return false;
    }
    OutTotal=Total;
    OutUnread=Unread;
    return true;
}

bool FOGSQLiteWorldStore::ListUnreadReportsByOwner(const FOGEntityId& Owner, int32 MinimumPriority,
    TArray<FOGReportRecord>& Out, FString& Error) const
{
    Out.Reset();
    Error.Reset();
    if (!Owner.IsValid())
    {
        Error = TEXT("Unread reports require a valid local owner.");
        return false;
    }
    sqlite3_stmt* Statement = nullptr;
    const char* Sql = "SELECT report_entity_id FROM reports "
        "WHERE owner_entity_id=? AND acknowledged_world_tick IS NULL AND priority>=? "
        "ORDER BY priority DESC, created_world_tick DESC, report_entity_id ASC;";
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        Error = LastError(TEXT("Prepare unread reports"));
        return false;
    }
    if (!BindP14Text(Statement, 1, Owner.ToString()) || sqlite3_bind_int(Statement, 2, MinimumPriority) != SQLITE_OK)
    {
        Error = LastError(TEXT("Bind unread reports"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> Ids;
    int32 Step;
    while ((Step = sqlite3_step(Statement)) == SQLITE_ROW)
        Ids.Add(P14Entity(P14IdentityText(Statement, 0)));
    sqlite3_finalize(Statement);
    if (Step != SQLITE_DONE)
    {
        Error = LastError(TEXT("Read unread reports"));
        return false;
    }
    for (const FOGEntityId& Id : Ids)
    {
        bool bFound = false;
        FOGReportRecord Report;
        if (!Id.IsValid() || !TryReadReport(Id, bFound, Report, Error) || !bFound ||
            Report.OwnerEntityId != Owner || Report.bAcknowledged || Report.Priority < MinimumPriority)
        {
            if (Error.IsEmpty()) Error = TEXT("An unread report changed eligibility or became unavailable.");
            Out.Reset();
            return false;
        }
        Out.Add(MoveTemp(Report));
    }
    return true;
}

bool FOGSQLiteWorldStore::UpsertReportDelivery(
    const FOGReportDeliveryRecord& Delivery,
    FString& OutError)
{
    OutError.Reset();

    if (!Delivery.ReportId.IsValid() ||
        Delivery.Channel.IsNone() ||
        Delivery.State.IsNone() ||
        Delivery.PrivacyState.IsNone())
    {
        OutError = TEXT("Report delivery is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO report_delivery(report_entity_id, channel, state, scheduled_real_utc, "
        "delivered_real_utc, platform_notification_id, privacy_state) "
        "VALUES(?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(report_entity_id, channel) DO UPDATE SET "
        "state = excluded.state, scheduled_real_utc = excluded.scheduled_real_utc, "
        "delivered_real_utc = excluded.delivered_real_utc, "
        "platform_notification_id = excluded.platform_notification_id, "
        "privacy_state = excluded.privacy_state;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare report delivery upsert"));
        return false;
    }

    const bool bSucceeded =
        BindP14Text(Statement, 1, Delivery.ReportId.ToString()) &&
        BindP14Text(Statement, 2, Delivery.Channel.ToString()) &&
        BindP14Text(Statement, 3, Delivery.State.ToString()) &&
        (Delivery.ScheduledRealUtc.IsEmpty()
            ? sqlite3_bind_null(Statement, 4) == SQLITE_OK
            : BindP14Text(Statement, 4, Delivery.ScheduledRealUtc)) &&
        (Delivery.DeliveredRealUtc.IsEmpty()
            ? sqlite3_bind_null(Statement, 5) == SQLITE_OK
            : BindP14Text(Statement, 5, Delivery.DeliveredRealUtc)) &&
        (Delivery.PlatformNotificationId.IsEmpty()
            ? sqlite3_bind_null(Statement, 6) == SQLITE_OK
            : BindP14Text(Statement, 6, Delivery.PlatformNotificationId)) &&
        BindP14Text(Statement, 7, Delivery.PrivacyState.ToString()) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert report delivery"));
    }
    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::TryReadReportDelivery(
    const FOGEntityId& ReportId,
    FName Channel,
    bool& bOutFound,
    FOGReportDeliveryRecord& OutDelivery,
    FString& OutError) const
{
    bOutFound = false;
    OutDelivery = FOGReportDeliveryRecord();
    OutError.Reset();

    if (!ReportId.IsValid() || Channel.IsNone())
    {
        OutError = TEXT("Report delivery lookup is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT state, scheduled_real_utc, delivered_real_utc, platform_notification_id, privacy_state "
        "FROM report_delivery WHERE report_entity_id = ? AND channel = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare report delivery read"));
        return false;
    }

    if (!BindP14Text(Statement, 1, ReportId.ToString()) ||
        !BindP14Text(Statement, 2, Channel.ToString()))
    {
        OutError = LastError(TEXT("Bind report delivery read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutDelivery.ReportId = ReportId;
        OutDelivery.Channel = Channel;
        OutDelivery.State = FName(*P14Text(Statement, 0));
        OutDelivery.ScheduledRealUtc = P14Text(Statement, 1);
        OutDelivery.DeliveredRealUtc = P14Text(Statement, 2);
        OutDelivery.PlatformNotificationId = P14Text(Statement, 3);
        OutDelivery.PrivacyState = FName(*P14Text(Statement, 4));

        if (OutDelivery.State.IsNone() || OutDelivery.PrivacyState.IsNone())
        {
            OutError = TEXT("Stored Report delivery is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read report delivery"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListReportDeliveries(
    const FOGEntityId& ReportId,
    TArray<FOGReportDeliveryRecord>& OutDeliveries,
    FString& OutError) const
{
    OutDeliveries.Reset();
    OutError.Reset();

    if (!ReportId.IsValid())
    {
        OutError = TEXT("Report delivery list requires a valid Report ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT channel FROM report_delivery WHERE report_entity_id = ? ORDER BY channel;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare report delivery list"));
        return false;
    }

    if (!BindP14Text(Statement, 1, ReportId.ToString()))
    {
        OutError = LastError(TEXT("Bind report delivery list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FName> Channels;
    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE) break;
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read report delivery list"));
            sqlite3_finalize(Statement);
            return false;
        }
        Channels.Add(FName(*P14Text(Statement, 0)));
    }
    sqlite3_finalize(Statement);

    for (FName Channel : Channels)
    {
        bool bFound = false;
        FOGReportDeliveryRecord Delivery;
        if (!TryReadReportDelivery(ReportId, Channel, bFound, Delivery, OutError) || !bFound)
        {
            if (OutError.IsEmpty()) OutError = TEXT("Report delivery disappeared during list read.");
            OutDeliveries.Reset();
            return false;
        }
        OutDeliveries.Add(MoveTemp(Delivery));
    }
    return true;
}

bool FOGSQLiteWorldStore::UpsertManifestationManagementMetadata(
    const FOGManifestationManagementMetadataRecord& Metadata,
    FString& OutError)
{
    OutError.Reset();

    if (!Metadata.ManifestationId.IsValid() || Metadata.UpdatedWorldTick < 0)
    {
        OutError = TEXT("Manifestation management metadata is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO manifestation_management_metadata("
        "manifestation_entity_id, favorite, protected_state, locked_state, updated_world_tick, state_json"
        ") VALUES(?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(manifestation_entity_id) DO UPDATE SET "
        "favorite = excluded.favorite, protected_state = excluded.protected_state, "
        "locked_state = excluded.locked_state, updated_world_tick = excluded.updated_world_tick, "
        "state_json = excluded.state_json "
        "WHERE typeof(manifestation_management_metadata.updated_world_tick) = 'integer' "
        "AND typeof(manifestation_management_metadata.favorite) = 'integer' AND manifestation_management_metadata.favorite IN (0,1) "
        "AND typeof(manifestation_management_metadata.protected_state) = 'integer' AND manifestation_management_metadata.protected_state IN (0,1) "
        "AND typeof(manifestation_management_metadata.locked_state) = 'integer' AND manifestation_management_metadata.locked_state IN (0,1) "
        "AND manifestation_management_metadata.updated_world_tick BETWEEN 0 AND excluded.updated_world_tick;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Manifestation management metadata upsert"));
        return false;
    }

    const bool bSucceeded =
        BindP14Text(Statement, 1, Metadata.ManifestationId.ToString()) &&
        sqlite3_bind_int(Statement, 2, Metadata.bFavorite ? 1 : 0) == SQLITE_OK &&
        sqlite3_bind_int(Statement, 3, Metadata.bProtected ? 1 : 0) == SQLITE_OK &&
        sqlite3_bind_int(Statement, 4, Metadata.bLocked ? 1 : 0) == SQLITE_OK &&
        sqlite3_bind_int64(Statement, 5, Metadata.UpdatedWorldTick) == SQLITE_OK &&
        BindP14Text(Statement, 6, Metadata.StateJson.IsEmpty() ? TEXT("{}") : Metadata.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert Manifestation management metadata"));
    }
    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
    {
        OutError = TEXT("Manifestation management update predates retained state or its existing flags or tick are invalid.");
    }
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::TryReadManifestationManagementMetadata(
    const FOGEntityId& ManifestationId,
    bool& bOutFound,
    FOGManifestationManagementMetadataRecord& OutMetadata,
    FString& OutError) const
{
    bOutFound = false;
    OutMetadata = FOGManifestationManagementMetadataRecord();
    OutError.Reset();

    if (!ManifestationId.IsValid())
    {
        OutError = TEXT("Manifestation management metadata lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT favorite, protected_state, locked_state, updated_world_tick, state_json "
        "FROM manifestation_management_metadata WHERE manifestation_entity_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Manifestation management metadata read"));
        return false;
    }

    if (!BindP14Text(Statement, 1, ManifestationId.ToString()))
    {
        OutError = LastError(TEXT("Bind Manifestation management metadata read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 0, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 2, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, MAX_int64))
        {
            OutError = TEXT("Manifestation management metadata contains invalid guard flags or an invalid canonical tick.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutMetadata.ManifestationId = ManifestationId;
        OutMetadata.bFavorite = sqlite3_column_int(Statement, 0) != 0;
        OutMetadata.bProtected = sqlite3_column_int(Statement, 1) != 0;
        OutMetadata.bLocked = sqlite3_column_int(Statement, 2) != 0;
        OutMetadata.UpdatedWorldTick = sqlite3_column_int64(Statement, 3);
        OutMetadata.StateJson = P14Text(Statement, 4);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read Manifestation management metadata"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertManifestationContextSelection(
    const FOGManifestationContextSelectionRecord& Selection,
    FString& OutError)
{
    OutError.Reset();

    if (!Selection.OwnerEntityId.IsValid() ||
        !Selection.ContextId.IsValid() ||
        !Selection.ManifestationId.IsValid() ||
        Selection.UpdatedWorldTick < 0)
    {
        OutError = TEXT("Manifestation context selection is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO manifestation_context_selection("
        "owner_entity_id, context_content_id, manifestation_entity_id, updated_world_tick, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5 FROM character_manifestations "
        "WHERE manifestation_entity_id = ?3 AND owning_ruler_entity_id = ?1 "
        "ON CONFLICT(owner_entity_id, context_content_id) DO UPDATE SET "
        "manifestation_entity_id = excluded.manifestation_entity_id, "
        "updated_world_tick = excluded.updated_world_tick, state_json = excluded.state_json "
        "WHERE typeof(manifestation_context_selection.updated_world_tick) = 'integer' "
        "AND manifestation_context_selection.updated_world_tick BETWEEN 0 AND excluded.updated_world_tick "
        "AND EXISTS (SELECT 1 FROM character_manifestations old "
        "WHERE old.manifestation_entity_id = manifestation_context_selection.manifestation_entity_id "
        "AND old.owning_ruler_entity_id = manifestation_context_selection.owner_entity_id);";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Manifestation context selection upsert"));
        return false;
    }

    const bool bSucceeded =
        BindP14Text(Statement, 1, Selection.OwnerEntityId.ToString()) &&
        BindP14Text(Statement, 2, Selection.ContextId.ToString()) &&
        BindP14Text(Statement, 3, Selection.ManifestationId.ToString()) &&
        sqlite3_bind_int64(Statement, 4, Selection.UpdatedWorldTick) == SQLITE_OK &&
        BindP14Text(Statement, 5, Selection.StateJson.IsEmpty() ? TEXT("{}") : Selection.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert Manifestation context selection"));
    }
    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
    {
        OutError = TEXT("Manifestation context selection has mismatched ownership, a malformed tick or a newer saved selection.");
    }
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::TryReadManifestationContextSelection(
    const FOGEntityId& OwnerId,
    const FOGContentId& ContextId,
    bool& bOutFound,
    FOGManifestationContextSelectionRecord& OutSelection,
    FString& OutError) const
{
    bOutFound = false;
    OutSelection = FOGManifestationContextSelectionRecord();
    OutError.Reset();

    if (!OwnerId.IsValid() || !ContextId.IsValid())
    {
        OutError = TEXT("Manifestation context selection lookup is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT s.manifestation_entity_id, s.updated_world_tick, s.state_json, m.owning_ruler_entity_id "
        "FROM manifestation_context_selection s LEFT JOIN character_manifestations m "
        "ON m.manifestation_entity_id = s.manifestation_entity_id "
        "WHERE s.owner_entity_id = ? AND s.context_content_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Manifestation context selection read"));
        return false;
    }

    if (!BindP14Text(Statement, 1, OwnerId.ToString()) ||
        !BindP14Text(Statement, 2, ContextId.ToString()))
    {
        OutError = LastError(TEXT("Bind Manifestation context selection read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        const FOGEntityId Selected = P14Entity(P14IdentityText(Statement, 0));
        if (!Selected.IsValid() || P14Entity(P14IdentityText(Statement, 3)) != OwnerId ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64))
        {
            OutError = TEXT("Stored Manifestation context selection has invalid identity, ownership or chronology.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutSelection.OwnerEntityId = OwnerId;
        OutSelection.ContextId = ContextId;
        OutSelection.ManifestationId = Selected;
        OutSelection.UpdatedWorldTick = sqlite3_column_int64(Statement, 1);
        OutSelection.StateJson = P14Text(Statement, 2);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read Manifestation context selection"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::MigratePackagesReportsManagement0014(FString& OutError)
{
    OutError.Reset();

    // Existing content packages receive explicit compatibility defaults only.
    // Reports, delivery projections and management guards cannot be reconstructed
    // safely from older generic state and are intentionally not fabricated.
    return true;
}

bool FOGSQLiteWorldStore::ValidatePackagesReportsManagementMigration0014(
    FString& OutError) const
{
    OutError.Reset();

    int32 InvalidPackages = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) FROM content_packages "
            "WHERE typeof(version) <> 'integer' OR version NOT BETWEEN 1 AND 2147483647 "
            "OR typeof(installed) <> 'integer' OR installed NOT IN (0,1) "
            "OR typeof(validated) <> 'integer' OR validated NOT IN (0,1) "
            "OR typeof(activated) <> 'integer' OR activated NOT IN (0,1) "
            "OR content_hash = '' "
            "OR category = '' OR storage_class = '' OR sealed_state = '' OR download_state = '';",
            InvalidPackages,
            OutError))
    {
        return false;
    }
    if (InvalidPackages != 0)
    {
        OutError = FString::Printf(TEXT("Migration 0014 produced %d invalid package records."), InvalidPackages);
        return false;
    }

    int32 InvalidDependencies = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) FROM package_dependencies "
            "WHERE package_id = dependency_package_id OR typeof(minimum_version) <> 'integer' "
            "OR minimum_version NOT BETWEEN 1 AND 2147483647;",
            InvalidDependencies,
            OutError))
    {
        return false;
    }
    if (InvalidDependencies != 0)
    {
        OutError = FString::Printf(TEXT("Migration 0014 produced %d invalid package dependencies."), InvalidDependencies);
        return false;
    }

    // Do not trust a mixed snapshot if validation runs outside a migration
    // transaction and another connection advances the world between scans.
    int64 Before=0,After=0;
    if (!TryReadDataVersion(Before) || !ValidateP14DependencyOrder(Database,OutError) ||
        !TryReadDataVersion(After) || Before!=After)
    {
        if (OutError.IsEmpty()) OutError=TEXT("Migration 0014 lost the package graph read snapshot.");
        return false;
    }

    int32 InvalidActivatedPackages = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) FROM content_packages "
            "WHERE activated = 1 AND "
            "(installed <> 1 OR validated <> 1 OR lower(download_state) <> 'installed');",
            InvalidActivatedPackages,
            OutError))
    {
        return false;
    }
    if (InvalidActivatedPackages != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0014 contains %d activated packages that are not installation/validation ready."),
            InvalidActivatedPackages);
        return false;
    }

    int32 InvalidActiveDependencyEdges = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) "
            "FROM package_dependencies d "
            "JOIN content_packages p ON p.package_id = d.package_id "
            "JOIN content_packages required ON required.package_id = d.dependency_package_id "
            "WHERE p.activated = 1 AND "
            "(required.version < d.minimum_version OR "
            " required.installed <> 1 OR required.validated <> 1 OR "
            " required.activated <> 1 OR lower(required.download_state) <> 'installed');",
            InvalidActiveDependencyEdges,
            OutError))
    {
        return false;
    }
    if (InvalidActiveDependencyEdges != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0014 contains %d active package dependency edges that are not activation-ready."),
            InvalidActiveDependencyEdges);
        return false;
    }

    int32 InvalidReports = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) FROM reports r "
            "LEFT JOIN world_events e ON e.event_id = r.source_world_event_id "
            "WHERE r.category = '' OR typeof(r.priority) <> 'integer' OR r.priority NOT BETWEEN -2147483648 AND 2147483647 "
            "OR typeof(r.created_world_tick) <> 'integer' OR r.created_world_tick < 0 "
            "OR (r.source_world_event_id IS NOT NULL AND "
            "(typeof(e.world_tick) <> 'integer' OR e.world_tick NOT BETWEEN 0 AND r.created_world_tick)) "
            "OR (r.acknowledged_world_tick IS NOT NULL AND "
            "(typeof(r.acknowledged_world_tick) <> 'integer' OR r.acknowledged_world_tick < r.created_world_tick));",
            InvalidReports,
            OutError))
    {
        return false;
    }
    if (InvalidReports != 0)
    {
        OutError = FString::Printf(TEXT("Migration 0014 found %d Reports with invalid category, priority, source or chronology."), InvalidReports);
        return false;
    }

    int32 InvalidManagement = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) FROM manifestation_management_metadata "
            "WHERE typeof(favorite) <> 'integer' OR favorite NOT IN (0,1) "
            "OR typeof(protected_state) <> 'integer' OR protected_state NOT IN (0,1) "
            "OR typeof(locked_state) <> 'integer' OR locked_state NOT IN (0,1) "
            "OR typeof(updated_world_tick) <> 'integer' OR updated_world_tick < 0;",
            InvalidManagement,
            OutError))
    {
        return false;
    }
    if (InvalidManagement != 0)
    {
        OutError = FString::Printf(TEXT("Migration 0014 produced %d invalid Manifestation management rows."), InvalidManagement);
        return false;
    }

    int32 InvalidContextSelections = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) "
            "FROM manifestation_context_selection s "
            "LEFT JOIN character_manifestations m "
            "ON m.manifestation_entity_id = s.manifestation_entity_id "
            "WHERE s.owner_entity_id IS NOT m.owning_ruler_entity_id "
            "OR typeof(s.updated_world_tick) <> 'integer' OR s.updated_world_tick < 0;",
            InvalidContextSelections,
            OutError))
    {
        return false;
    }
    if (InvalidContextSelections != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0014 found %d Manifestation selections with invalid ownership or chronology."),
            InvalidContextSelections);
        return false;
    }

    int32 InvalidDeliveries = 0;
    if (!ReadP14Count(
            Database,
            "SELECT COUNT(*) FROM report_delivery "
            "WHERE channel = '' OR state = '' OR privacy_state = '';",
            InvalidDeliveries,
            OutError))
    {
        return false;
    }
    if (InvalidDeliveries != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0014 contains %d invalid Report delivery rows."),
            InvalidDeliveries);
        return false;
    }

    return true;
}
