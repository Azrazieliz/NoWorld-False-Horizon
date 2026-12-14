#pragma once

#include "CoreMinimal.h"
#include "Runtime/OGPackageReportManagementRecords.h"

class IOGWorldStore;

/** A single read scope's dependency postorder. This is not a cache or
 * installation grant. A caller that crosses callbacks must fence its own
 * Store read stamp, native receipts, mounts and write ownership. */
class FOGPackageDependencyOrder final
{
public:
    enum class EPolicy : uint8
    {
        Structure,            // Registration: require exact valid edges and sufficient versions.
        Available,            // Native host: all members locally installed and validated.
        ActivePrerequisites   // Embedded activation: every dependency must also be active.
    };
    bool Read(IOGWorldStore& Store,const FOGContentId* Root,EPolicy Policy,FString& Error);
    /** Exact installation fields. The active bit is checked separately:
     * the mounted pre-commit snapshot need not yet have been active. */
    static bool SameInstallation(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B);
    const TArray<FOGContentPackageRecord>& Records() const { return Ordered; }
    const TArray<FOGPackageDependencyRecord>& Edges(const FOGContentId& Id) const { return Direct.FindChecked(Id); }
    bool ProvidersFor(const FOGContentId& Id,TArray<FOGContentId>& Allowed,FString& Error) const;
    bool SameEdges(IOGWorldStore& Store,const FOGContentId& Id,FString& Error) const;
private:
    TArray<FOGContentPackageRecord> Ordered;
    TMap<FOGContentId,TArray<FOGPackageDependencyRecord>> Direct;
    TMap<FOGContentId,int32> Position;
};
