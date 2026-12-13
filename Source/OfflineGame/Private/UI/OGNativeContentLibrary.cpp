#include "UI/OGNativeContentLibrary.h"

#include "Persistence/OGWorldStore.h"
#include "UI/OGNativeUiContent.h"
#include "World/OGWorldRegionManifest.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool SameSource(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B)
{
    // The host retains its admitted source before logical activation commits.
    // Activation flags are not part of this exact native source comparison.
    return A.PackageId==B.PackageId && A.Version==B.Version &&
        A.ContentHash.Equals(B.ContentHash,ESearchCase::CaseSensitive) &&
        A.ManifestJson.Equals(B.ManifestJson,ESearchCase::CaseSensitive) &&
        A.InstallUri.Equals(B.InstallUri,ESearchCase::CaseSensitive);
}
void SortRequirements(TArray<FOGPackageDependencyRecord>& Edges)
{
    Edges.Sort([](const auto& A,const auto& B)
    {
        if (A.DependencyPackageId!=B.DependencyPackageId)
            return A.DependencyPackageId.ToString()<B.DependencyPackageId.ToString();
        return A.MinimumVersion<B.MinimumVersion;
    });
}
bool SameRequirements(const TArray<FOGPackageDependencyRecord>& A,const TArray<FOGPackageDependencyRecord>& B)
{
    if (A.Num()!=B.Num()) return false;
    for (int32 I=0;I<A.Num();++I)
        if (A[I].PackageId!=B[I].PackageId || A[I].DependencyPackageId!=B[I].DependencyPackageId ||
            A[I].MinimumVersion!=B[I].MinimumVersion) return false;
    return true;
}
bool SameNativeRequirements(const TMap<FOGContentId,int32>& A,const TMap<FOGContentId,int32>& B)
{
    if (A.Num()!=B.Num()) return false;
    for (const auto& Pair:A)
    {
        const int32* Required=B.Find(Pair.Key);
        if (!Required || *Required!=Pair.Value) return false;
    }
    return true;
}
bool ObserveSource(IOGWorldStore& Store,const FOGOptionalPackageHost& Host,
    const FOGContentId& Id,FOGNativeContentChangeWitness& Out,FString& Error)
{
    Out.Id=Id;
    if (!Store.TryReadContentPackageRecord(Id,Out.bHasRecord,Out.Record,Error)) return false;
    if (Out.bHasRecord && !Store.ListPackageDependencies(Id,Out.Requirements,Error)) return false;
    SortRequirements(Out.Requirements); Out.bHasNativeSnapshot=Host.DescribeMountedPackage(Id,Out.Native); return true;
}
bool SameObservedSources(const TArray<FOGNativeContentChangeWitness>& Left,const TArray<FOGNativeContentChangeWitness>& Right)
{
    if (Left.Num()!=Right.Num()) return false;
    for (int32 I=0;I<Left.Num();++I)
    {
        const auto& A=Left[I]; const auto& B=Right[I];
        if (A.Id!=B.Id || A.bHasRecord!=B.bHasRecord || A.bHasNativeSnapshot!=B.bHasNativeSnapshot ||
            !SameRequirements(A.Requirements,B.Requirements)) return false;
        if (A.bHasRecord && !FOGNativeContentLibrary::SameRecord(A.Record,B.Record)) return false;
        if (A.bHasNativeSnapshot && (!FOGNativeContentLibrary::SameRecord(A.Native.Record,B.Native.Record) ||
            A.Native.bContentAdmitted!=B.Native.bContentAdmitted ||
            A.Native.bPhysicalResidencyConfirmed!=B.Native.bPhysicalResidencyConfirmed ||
            A.Native.ActiveLeaseCount!=B.Native.ActiveLeaseCount || A.Native.FileSizeBytes!=B.Native.FileSizeBytes ||
            !SameNativeRequirements(A.Native.RequiredPackages,B.Native.RequiredPackages))) return false;
    }
    return true;
}
bool RecognizedGroup(FName Value)
{
    return Value==TEXT("worlds") || Value==TEXT("characters") || Value==TEXT("audio") ||
        Value==TEXT("presentation") || Value==TEXT("systems") || Value==TEXT("other");
}
int32 GroupOrder(FName Group)
{
    return Group==TEXT("worlds")?0:Group==TEXT("characters")?1:Group==TEXT("audio")?2:
        Group==TEXT("presentation")?3:Group==TEXT("systems")?4:5;
}
void ReadPresentationMetadata(FOGNativeContentLibraryEntry& Entry)
{
    Entry.Title=NSLOCTEXT("NoWorld","UnnamedContent","Unnamed content");
    FOGNativeUiLabel Label;
    const bool bPublishedLabel=UOGNativeUiContentDefinition::FindLabel(TEXT("package"),Entry.Record.PackageId,Label);
    if (bPublishedLabel)
    { Entry.Title=Label.Label; Entry.Description=Label.Description; Entry.DisplayOrder=Label.DisplayOrder; }
    // Never let an imported manifest reveal a sealed name or impersonate an
    // authenticated delivery. Native labels already passed publication custody.
    if (!Entry.bDeclarationAuthenticated) return;
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Entry.Record.ManifestJson),Root) || !Root) return;
    // The logical dependency table indexes minimum versions for the host.
    // The authenticated declaration can pin a narrower revision or payload.
    const TArray<TSharedPtr<FJsonValue>>* Dependencies=nullptr;
    if (Root->TryGetArrayField(TEXT("dependencies"),Dependencies) && Dependencies)
        for (const auto& Value:*Dependencies)
        {
            const TSharedPtr<FJsonObject>* Row=nullptr; FString Package;
            if (!Value || !Value->TryGetObject(Row) || !Row || !*Row ||
                !(*Row)->TryGetStringField(TEXT("package_id"),Package)) continue;
            const FOGContentId Id(Package);
            const auto* Indexed=Entry.Requirements.FindByPredicate([&](const auto& R){return R.DependencyPackageId==Id;});
            double Minimum=0,Exact=0;
            if (!Indexed || !(*Row)->TryGetNumberField(TEXT("minimum_version"),Minimum) || Minimum!=Indexed->MinimumVersion) continue;
            FOGNativeContentRequirementPin Pin;
            if ((*Row)->TryGetNumberField(TEXT("exact_version"),Exact) && Exact>=Minimum && Exact<=MAX_int32 &&
                Exact==FMath::FloorToDouble(Exact)) Pin.ExactVersion=static_cast<int32>(Exact);
            (*Row)->TryGetStringField(TEXT("exact_content_hash"),Pin.ExactContentHash);
            if (Pin.ExactVersion>0 || !Pin.ExactContentHash.IsEmpty()) Entry.ExactRequirements.Add(Id,MoveTemp(Pin));
        }
    const TSharedPtr<FJsonObject>* Ui=nullptr;
    if (!Root->TryGetObjectField(TEXT("ui"),Ui) || !Ui || !Ui->IsValid()) return;
    FString Value;
    if (!bPublishedLabel && (*Ui)->TryGetStringField(TEXT("display_name"),Value) && !Value.TrimStartAndEnd().IsEmpty())
        Entry.Title=FText::FromString(Value.TrimStartAndEnd());
    if (Entry.Description.IsEmpty() && (*Ui)->TryGetStringField(TEXT("description"),Value))
        Entry.Description=FText::FromString(Value);
    if ((*Ui)->TryGetStringField(TEXT("group"),Value) && RecognizedGroup(FName(*Value))) Entry.Group=FName(*Value);
}
}

bool FOGNativeContentLibrary::SameRecord(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B)
{
    return SameSource(A,B) && A.StorageClass==B.StorageClass && A.Category==B.Category &&
        A.DownloadState==B.DownloadState && A.SealedState==B.SealedState &&
        A.CompatibilityJson.Equals(B.CompatibilityJson,ESearchCase::CaseSensitive) && A.bInstalled==B.bInstalled &&
        A.bValidated==B.bValidated && A.bActivated==B.bActivated;
}

const FOGNativeContentLibraryEntry* FOGNativeContentLibrary::Find(const FOGContentId& Id) const
{ return Entries.FindByPredicate([&](const auto& Entry){return Entry.Record.PackageId==Id;}); }

bool FOGNativeContentLibrary::Read(IOGWorldStore& Store,const FOGOptionalPackageHost* Host,
    const TMap<FOGContentId,FString>& RestoreFailures,int64 WorldTick,FOGNativeContentLibrary& Out,FString& Error)
{
    Out=FOGNativeContentLibrary(); Error.Reset();
    FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("Content discovery requires a stable canonical read scope."); return false; }
    TArray<FOGContentPackageRecord> Records;
    if (!Store.ListContentPackageRecords(Records,Error)) return false;
    FOGNativeContentLibrary Candidate;
    for (const auto& Record:Records)
    {
        if (!Record.PackageId.IsValid() || !FOGWorldRegionManifest::IsPlayerVisible(Record,Store,Host,WorldTick)) continue;
        FOGNativeContentLibraryEntry Entry;
        Entry.Record=Record;
        Entry.bExternal=!Record.InstallUri.IsEmpty() && !Record.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive);
        Entry.bRecordedInstalled=Record.bInstalled && Record.bValidated && Record.DownloadState==TEXT("installed");
        Entry.bRestoreFailed=RestoreFailures.Contains(Record.PackageId);
        if (!Store.ListPackageDependencies(Record.PackageId,Entry.Requirements,Error)) return false;
        SortRequirements(Entry.Requirements);
        if (Host)
        {
            Entry.bHasNativeSnapshot=Host->DescribeMountedPackage(Record.PackageId,Entry.Native);
            Entry.bNativeSnapshotMatches=Entry.bHasNativeSnapshot && SameSource(Record,Entry.Native.Record);
            bool bSameEdges=Entry.Requirements.Num()==Entry.Native.RequiredPackages.Num();
            for (const auto& Edge:Entry.Requirements)
            {
                const int32* Version=Entry.Native.RequiredPackages.Find(Edge.DependencyPackageId);
                if (!Version || *Version!=Edge.MinimumVersion) { bSameEdges=false; break; }
            }
            Entry.bNativeReady=Entry.bNativeSnapshotMatches && bSameEdges && Entry.Native.bPhysicalResidencyConfirmed &&
                (!Entry.bExternal || Entry.Native.bContentAdmitted);
            FString AuthenticationError;
            Entry.bDeclarationAuthenticated=Entry.bNativeSnapshotMatches ||
                (Entry.bExternal && Host->AuthenticateExternalDeclaration(Record,AuthenticationError));
        }
        if (Entry.bRecordedInstalled && !Entry.bRestoreFailed)
        {
            if (!Entry.bExternal) Entry.State=Record.bActivated?EOGNativeContentState::Included:EOGNativeContentState::Disabled;
            else if (Entry.bDeclarationAuthenticated &&
                (!Entry.bHasNativeSnapshot || Entry.bNativeSnapshotMatches) &&
                (!Entry.bHasNativeSnapshot || !Record.bActivated || Entry.bNativeReady) &&
                (Record.bActivated || !Entry.Native.bContentAdmitted))
                Entry.State=Record.bActivated?EOGNativeContentState::Enabled:EOGNativeContentState::Disabled;
        }
        // Categories are presentation only. The optional authenticated metadata
        // may refine these familiar groups; none grants access or ownership.
        const FName Category=Record.Category;
        if (Category==TEXT("world") || Category==TEXT("region") || Category==TEXT("worlds")) Entry.Group=TEXT("worlds");
        else if (Category==TEXT("character") || Category==TEXT("characters")) Entry.Group=TEXT("characters");
        else if (Category==TEXT("audio") || Category==TEXT("music") || Category==TEXT("voice")) Entry.Group=TEXT("audio");
        else if (Category==TEXT("animation") || Category==TEXT("media") || Category==TEXT("presentation")) Entry.Group=TEXT("presentation");
        else if (Category==TEXT("system") || Category==TEXT("systems")) Entry.Group=TEXT("systems");
        ReadPresentationMetadata(Entry);
        Candidate.Entries.Add(MoveTemp(Entry));
    }
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("Content discovery changed while its projection was being read."); return false; }
    Candidate.Entries.Sort([](const auto& A,const auto& B)
    {
        if (A.Group!=B.Group) return GroupOrder(A.Group)<GroupOrder(B.Group);
        if (A.DisplayOrder!=B.DisplayOrder) return A.DisplayOrder<B.DisplayOrder;
        const int32 Order=A.Title.CompareTo(B.Title);
        return Order!=0?Order<0:A.Record.PackageId.ToString()<B.Record.PackageId.ToString();
    });
    Out=MoveTemp(Candidate); return true;
}

bool FOGNativeContentLibrary::ReviewDisable(IOGWorldStore& Store,const FOGOptionalPackageHost& Host,
    const FOGContentId& Id,int64 WorldTick,FOGNativeContentDisableReview& Out,FString& Error)
{
    Out=FOGNativeContentDisableReview(); Error.Reset();
    FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || WorldTick<0 || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("Content changes require a stable read scope."); return false; }
    TArray<FOGContentId> Impact;
    if (!Host.DescribeDeactivationImpact(Id,Impact,Error)) return false;
    FOGNativeContentDisableReview Candidate;
    Candidate.Target=Id;
    for (const auto& Key:Impact)
    {
        FOGNativeContentChangeWitness Source;
        if (!ObserveSource(Store,Host,Key,Source,Error)) return false;
        Candidate.Affected.Add(MoveTemp(Source));
    }
    if (!FOGDomainConstructionDependencies::Read(Store,WorldTick,Impact,Candidate.DomainDependencies,Error)) return false;
    for (const auto& Key:Candidate.DomainDependencies.Packages)
    {
        // A shared package should contribute the same current observation to both witnesses.
        if (const auto* Affected=Candidate.Affected.FindByPredicate([&](const auto& Source){return Source.Id==Key;}))
        { Candidate.RetainedDomainSources.Add(*Affected); continue; }
        FOGNativeContentChangeWitness Source;
        if (!ObserveSource(Store,Host,Key,Source,Error)) return false;
        Candidate.RetainedDomainSources.Add(MoveTemp(Source));
    }
    if (!Candidate.GameplayDependencies.Read(Store,Impact,Error)) return false;
    for (const auto& Key:Candidate.GameplayDependencies.Packages)
    {
        const auto MatchesKey=[&](const auto& Source){return Source.Id==Key;};
        if (Candidate.Affected.ContainsByPredicate(MatchesKey) ||
            Candidate.RetainedDomainSources.ContainsByPredicate(MatchesKey)) continue;
        FOGNativeContentChangeWitness Source;
        if (!ObserveSource(Store,Host,Key,Source,Error)) return false;
        Candidate.RetainedGameplaySources.Add(MoveTemp(Source));
    }
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("Content dependencies changed while the disabling review was being read."); return false; }
    Candidate.Affected.Sort([](const auto& A,const auto& B){return A.Id.ToString()<B.Id.ToString();});
    Candidate.RetainedDomainSources.Sort([](const auto& A,const auto& B){return A.Id.ToString()<B.Id.ToString();});
    Out=MoveTemp(Candidate); return true;
}

bool FOGNativeContentDisableReview::Matches(const FOGNativeContentDisableReview& Other) const
{
    return Target==Other.Target && SameObservedSources(Affected,Other.Affected) &&
        SameObservedSources(RetainedDomainSources,Other.RetainedDomainSources) &&
        SameObservedSources(RetainedGameplaySources,Other.RetainedGameplaySources) &&
        GameplayDependencies.SourceWitness==Other.GameplayDependencies.SourceWitness &&
        GameplayDependencies.bComplete==Other.GameplayDependencies.bComplete &&
        DomainDependencies.bComplete==Other.DomainDependencies.bComplete &&
        DomainDependencies.bHasRetainedReceipts==Other.DomainDependencies.bHasRetainedReceipts &&
        DomainDependencies.bHasCurrentMarkers==Other.DomainDependencies.bHasCurrentMarkers &&
        DomainDependencies.SourceWitness==Other.DomainDependencies.SourceWitness;
}
bool FOGNativeContentDisableReview::HasLiveConsumers() const
{ return Affected.ContainsByPredicate([](const auto& Source){return Source.bHasNativeSnapshot && Source.Native.ActiveLeaseCount>0;}); }

FText FOGNativeContentLibrary::GroupLabel(FName Group)
{
    if (Group==TEXT("worlds")) return NSLOCTEXT("NoWorld","ContentWorlds","Worlds and regions");
    if (Group==TEXT("characters")) return NSLOCTEXT("NoWorld","ContentCharacters","Characters");
    if (Group==TEXT("audio")) return NSLOCTEXT("NoWorld","ContentAudio","Music and voices");
    if (Group==TEXT("presentation")) return NSLOCTEXT("NoWorld","ContentPresentation","Animation and presentation");
    if (Group==TEXT("systems")) return NSLOCTEXT("NoWorld","ContentSystems","Shared systems");
    return NSLOCTEXT("NoWorld","ContentOther","Other content");
}
FText FOGNativeContentLibrary::StateLabel(EOGNativeContentState State)
{
    if (State==EOGNativeContentState::Included) return NSLOCTEXT("NoWorld","ContentIncluded","Included");
    if (State==EOGNativeContentState::Enabled) return NSLOCTEXT("NoWorld","ContentEnabled","Enabled");
    if (State==EOGNativeContentState::Disabled) return NSLOCTEXT("NoWorld","ContentDisabled","Disabled");
    return NSLOCTEXT("NoWorld","ContentAttention","Needs attention");
}
FText FOGNativeContentLibrary::StorageLabel(const FOGNativeContentLibraryEntry& Entry)
{
    if (!Entry.bExternal) return NSLOCTEXT("NoWorld","ContentIncludedStorage","Included with the game");
    if (Entry.Record.StorageClass==TEXT("managed_external")) return NSLOCTEXT("NoWorld","ContentManagedStorage","Managed storage");
    if (Entry.Record.StorageClass==TEXT("local_hot")) return NSLOCTEXT("NoWorld","ContentAppStorage","App storage");
    return NSLOCTEXT("NoWorld","ContentOtherStorage","Other storage");
}
