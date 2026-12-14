#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"

class UOGGameCoreSubsystem;

/**
 * An in-memory review of untrusted staging, not a package registry or a
 * persistent installer. The only commit path remains the existing per-Pak
 * signed native authority. Nothing in this object can activate content.
 */
struct FOGSignedDeliverySet
{
    static bool IsFolder(const FString& Directory);
    static bool IsOrdinal(const FString& Name);
    static TSharedPtr<FOGSignedDeliverySet> Open(const FString& Directory,FString& Error);

    bool ReviewNext(FString& Error);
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
        TSharedPtr<FJsonObject> Locator;
    };
    enum class EState : uint8 { Checking, Ready, Installing, Finished, Interrupted };
    EState State=EState::Checking;
    FString Directory,IndexHash,ApprovedKey,ApkHash,RegistryHash;
    bool bUpdate=false;
    FGuid Token;
    int32 CheckedCount=0,InstalledCount=0;
    TFuture<bool> ArchiveVerification;
    TArray<FMember> Members;
    TMap<FOGContentId,TPair<int32,FString>> CheckedRevisions;

    bool ReadMember(const FMember& Member,FString& Envelope,FString& Archive,FString& Error) const;
    bool IndexUnchanged(FString& Error) const;
};
