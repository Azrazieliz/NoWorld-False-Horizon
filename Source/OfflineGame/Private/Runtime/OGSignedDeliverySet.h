#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "HAL/ThreadSafeBool.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"

class UOGGameCoreSubsystem;

/**
 * An in-memory review of untrusted staging, not a package registry or a
 * persistent installer. The only commit path remains the existing per-Pak
 * signed native authority. Nothing in this object can activate content.
 */
struct FOGSignedDeliverySet
{
    ~FOGSignedDeliverySet() { *CancelReads=true; }
    static bool IsFolder(const FString& Directory);
    static bool IsOrdinal(const FString& Name);
    static TSharedPtr<FOGSignedDeliverySet> Open(const FString& Directory,FString& Error);

    bool ReviewNext(FString& Error);
    bool MatchesCurrentApplication() const;
    // The catalog authenticates a choice of package identities, not an
    // install grant. Every selected member still passes ReviewNext.
    struct FChoice
    {
        FString Title;
        int64 Bytes=0;
        TArray<int32> Members;
    };
    bool IsBrowsing() const { return State==EState::Browsing; }
    bool IsAwaitingCopy() const { return State==EState::AwaitingCopy; }
    bool HasCatalog() const { return !CatalogHash.IsEmpty(); }
    const FString& Title() const { return CatalogTitle; }
    const FString& SelectedTitle() const { return ChoiceTitle; }
    int32 ChoiceCount() const { return Choices.Num(); }
    int32 ChoicePage() const { return Page; }
    const FChoice& Choice(int32 Index) const { return Choices[Index]; }
    bool SetPage(const FString& Action);
    bool SelectChoice(const FString& Action,bool bLocal,FString& Request,FString& Error);
    bool CopyCompleted(int32 Completed,FString& Error);
    bool ReleaseSelectedCopies() const;
    bool BeginInstall(FString& Error);
    bool InstallNext(UOGGameCoreSubsystem& Core,FString& Error);
    int32 Count() const { return Members.Num(); }
    int32 Checked() const { return CheckedCount; }
    int32 Installed() const { return InstalledCount; }
    bool IsReviewing() const { return State==EState::Checking; }
    bool IsInstalling() const { return State==EState::Installing; }
    bool IsReady() const { return State==EState::Ready; }
    bool IsFinished() const { return State==EState::Finished; }
    bool BelongsTo(const FString& Path) const { return Directory.Equals(Path,ESearchCase::CaseSensitive); }
    FString Confirmation() const { return Token.ToString(EGuidFormats::Digits); }

private:
    struct FMember
    {
        FString Folder,PackageId,EnvelopeHash,ArtifactHash,PayloadHash,ManifestHash;
        int32 Version=0;
        int64 Bytes=0;
        TSharedPtr<FJsonObject> Locator;
    };
    enum class EState : uint8 { Browsing, AwaitingCopy, Checking, Ready, Installing, Finished, Interrupted };
    EState State=EState::Checking;
    FString Directory,IndexHash,ApprovedKey,ApkHash,RegistryHash;
    FString CatalogHash,CatalogTitle,ChoiceTitle;
    TArray<FChoice> Choices;
    int32 Page=0;
    bool bUpdate=false,bAddition=false;
    FGuid Token;
    int32 CheckedCount=0,InstalledCount=0;
    TFuture<bool> ArchiveVerification;
    TSharedRef<FThreadSafeBool,ESPMode::ThreadSafe> CancelReads=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    TArray<FMember> Members;
    TMap<FOGContentId,TPair<int32,FString>> CheckedRevisions;

    bool ReadMember(const FMember& Member,FString& Envelope,FString& Archive,FString& Error) const;
    bool ReadCatalog(FString& Error);
    bool IndexUnchanged(FString& Error) const;
};
