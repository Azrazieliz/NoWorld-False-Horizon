#include "Runtime/OGPackageDependencyOrder.h"
#include "Persistence/OGWorldStore.h"

// Activation is committed after native admission. The mounted record's
// original active bit therefore cannot attest today's canonical active bit.
bool FOGPackageDependencyOrder::SameInstallation(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B)
{
    return A.PackageId==B.PackageId && A.Version==B.Version &&
        A.ContentHash.Equals(B.ContentHash,ESearchCase::CaseSensitive) &&
        A.ManifestJson.Equals(B.ManifestJson,ESearchCase::CaseSensitive) &&
        A.CompatibilityJson.Equals(B.CompatibilityJson,ESearchCase::CaseSensitive) &&
        A.InstallUri.Equals(B.InstallUri,ESearchCase::CaseSensitive) &&
        A.Category==B.Category && A.StorageClass==B.StorageClass && A.SealedState==B.SealedState &&
        A.DownloadState==B.DownloadState && A.bInstalled==B.bInstalled && A.bValidated==B.bValidated;
}

bool FOGPackageDependencyOrder::Read(IOGWorldStore& Store,const FOGContentId* Root,EPolicy Policy,FString& Error)
{
    Ordered.Reset();
    Direct.Reset();
    Position.Reset();
    Error.Reset();
    // Only the explicit whole-graph diagnostic enumerates the inventory.
    // A selected installation never pulls unrelated manifests into memory.
    TArray<FOGContentPackageRecord> All;
    TMap<FOGContentId,int32> Inventory;
    TArray<FOGContentId> Roots;
    if (Root) Roots.Add(*Root);
    else
    {
        if (Policy!=EPolicy::Structure)
        { Error=TEXT("Activation requires a graph root."); return false; }
        if (!Store.ListContentPackageRecords(All,Error)) return false;
        for (int32 I=0;I<All.Num();++I)
        {
            const auto& Id=All[I].PackageId;
            if (!Id.IsValid() || Inventory.Contains(Id))
            { Error=TEXT("Invalid or duplicate package identity in the installed graph."); return false; }
            Inventory.Add(Id,I);
            Roots.Add(Id);
        }
    }

    struct FFrame { FOGContentPackageRecord Record; int32 Next=0; };
    TArray<FFrame> Stack;
    const auto Enter=[&](const FOGContentId& Id,int32 Minimum,bool bDependency)
    {
        if (!Id.IsValid() || Minimum<=0)
        { Error=TEXT("Invalid package dependency identity or minimum revision."); return false; }
        if (const auto* Done=Position.Find(Id))
        {
            // A diamond's second edge can demand a higher version even
            // when the first leg has already visited this exact provider.
            if (Ordered[*Done].Version>=Minimum) return true;
            Error=TEXT("Package dependency is below its required revision: ")+Id.ToString();
            return false;
        }
        if (Direct.Contains(Id))
        { Error=TEXT("Package dependency cycle detected at ")+Id.ToString(); return false; }
        FOGContentPackageRecord Current;
        bool Found=false;
        if (Root)
        {
            if (!Store.TryReadContentPackageRecord(Id,Found,Current,Error)) return false;
        }
        else if (const int32* Index=Inventory.Find(Id))
        {
            Current=MoveTemp(All[*Index]);
            Found=true;
        }
        if (!Found || !Current.PackageId.IsValid() || Current.PackageId!=Id || Current.Version<Minimum)
        { Error=TEXT("Package is missing or below its required revision: ")+Id.ToString(); return false; }
        if (Policy!=EPolicy::Structure && (!Current.bInstalled || !Current.bValidated ||
            Current.DownloadState!=FName(TEXT("installed")) ||
            (Policy==EPolicy::ActivePrerequisites && bDependency && !Current.bActivated)))
        { Error=TEXT("Package dependency is not activation-ready: ")+Id.ToString(); return false; }
        TArray<FOGPackageDependencyRecord> Dependencies;
        if (!Store.ListPackageDependencies(Id,Dependencies,Error)) return false;
        TSet<FOGContentId> Unique;
        for (const auto& Edge:Dependencies)
        {
            if (!Edge.PackageId.IsValid() || Edge.PackageId!=Id || !Edge.DependencyPackageId.IsValid() ||
                Edge.DependencyPackageId==Id || Edge.MinimumVersion<=0 || Unique.Contains(Edge.DependencyPackageId))
            { Error=TEXT("Invalid or duplicate package dependency: ")+Id.ToString(); return false; }
            Unique.Add(Edge.DependencyPackageId);
        }
        Direct.Add(Id,MoveTemp(Dependencies));
        Stack.Add(FFrame{MoveTemp(Current),0});
        return true;
    };
    for (const auto& Id:Roots)
    {
        if (!Enter(Id,1,false)) return false;
        while (!Stack.IsEmpty())
        {
            auto& Frame=Stack.Last();
            const auto& Children=Edges(Frame.Record.PackageId);
            if (Frame.Next<Children.Num())
            {
                // Both containers can reallocate on entry.
                const auto Edge=Children[Frame.Next++];
                if (!Enter(Edge.DependencyPackageId,Edge.MinimumVersion,true)) return false;
                continue;
            }
            Position.Add(Frame.Record.PackageId,Ordered.Num());
            Ordered.Add(MoveTemp(Frame.Record));
            Stack.Pop(EAllowShrinking::No);
        }
    }
    return true;
}

bool FOGPackageDependencyOrder::ProvidersFor(const FOGContentId& Id,TArray<FOGContentId>& Allowed,FString& Error) const
{
    Allowed.Reset();
    const auto* Root=Position.Find(Id);
    if (!Root) { Error=TEXT("Unverified package closure root."); return false; }
    // A global ordered prefix is not a package's dependency closure:
    // unrelated siblings must never enter a native publication's grants.
    // Replay the original per-node DFS order without rereading Store rows.
    struct FFrame { int32 Index; int32 Next; };
    TArray<FFrame> Stack;
    TSet<int32> Finished;
    Stack.Add(FFrame{*Root,0});
    while (!Stack.IsEmpty())
    {
        auto& Frame=Stack.Last();
        const auto& Current=Ordered[Frame.Index].PackageId;
        const auto& Children=Edges(Current);
        if (Frame.Next<Children.Num())
        {
            const auto& Edge=Children[Frame.Next++];
            const int32* Index=Position.Find(Edge.DependencyPackageId);
            if (!Index || *Index>=Frame.Index || Ordered[*Index].Version<Edge.MinimumVersion)
            { Error=TEXT("Package closure is not in verified dependency order."); return false; }
            if (!Finished.Contains(*Index)) Stack.Add(FFrame{*Index,0});
            continue;
        }
        Finished.Add(Frame.Index);
        if (Frame.Index!=*Root) Allowed.Add(Current);
        Stack.Pop(EAllowShrinking::No);
    }
    return true;
}

bool FOGPackageDependencyOrder::SameEdges(IOGWorldStore& Store,const FOGContentId& Id,FString& Error) const
{
    TArray<FOGPackageDependencyRecord> Actual;
    if (!Store.ListPackageDependencies(Id,Actual,Error)) return false;
    const auto& Expected=Edges(Id);
    if (Actual.Num()!=Expected.Num())
    { Error=TEXT("Package dependency count changed during activation."); return false; }
    for (int32 I=0;I<Actual.Num();++I)
    {
        const auto& Edge=Actual[I];
        if (!Edge.PackageId.IsValid() || Edge.PackageId!=Id || !Edge.DependencyPackageId.IsValid() ||
            Edge.DependencyPackageId!=Expected[I].DependencyPackageId || Edge.MinimumVersion!=Expected[I].MinimumVersion)
        { Error=TEXT("Package dependency identity, order or minimum revision changed during activation."); return false; }
    }
    return true;
}
