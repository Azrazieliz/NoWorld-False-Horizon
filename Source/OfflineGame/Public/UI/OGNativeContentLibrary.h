#pragma once

#include "CoreMinimal.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "World/OGDomainConstructionDependencies.h"

class IOGWorldStore;

enum class EOGNativeContentState : uint8 { Included, Enabled, Disabled, NeedsAttention };

struct FOGNativeContentRequirementPin
{
    int32 ExactVersion=0;
    FString ExactContentHash;
};

/** Player discovery projection only. Native installation and residency retain
 * all authority; these records cannot be submitted as trusted installation input. */
struct OFFLINEGAME_API FOGNativeContentLibraryEntry
{
    FOGContentPackageRecord Record;
    FText Title;
    FText Description;
    FName Group=FName(TEXT("other"));
    int32 DisplayOrder=0;
    EOGNativeContentState State=EOGNativeContentState::NeedsAttention;
    bool bExternal=false;
    bool bRecordedInstalled=false;
    bool bDeclarationAuthenticated=false;
    bool bHasNativeSnapshot=false;
    bool bNativeSnapshotMatches=false;
    bool bNativeReady=false;
    bool bRestoreFailed=false;
    FOGOptionalPackageResidency Native;
    TArray<FOGPackageDependencyRecord> Requirements;
    TMap<FOGContentId,FOGNativeContentRequirementPin> ExactRequirements;
};

/** Exact relevant sources shown by a disabling review. Private/undiscovered
 * identities are retained for comparison, never used as fallback display text. */
struct OFFLINEGAME_API FOGNativeContentChangeWitness
{
    FOGContentId Id;
    bool bHasRecord=false;
    FOGContentPackageRecord Record;
    TArray<FOGPackageDependencyRecord> Requirements;
    bool bHasNativeSnapshot=false;
    FOGOptionalPackageResidency Native;
};

struct OFFLINEGAME_API FOGNativeContentDisableReview
{
    FOGContentId Target;
    TArray<FOGNativeContentChangeWitness> Affected;
    /** Retained recovery evidence is advisory and never expands Affected. */
    FOGDomainConstructionDependencySnapshot DomainDependencies;
    FOGRetainedGameplayDependencies GameplayDependencies;
    TArray<FOGNativeContentChangeWitness> RetainedGameplaySources;
    /** Current identities of every exact retained source in that recovery closure. */
    TArray<FOGNativeContentChangeWitness> RetainedDomainSources;
    bool IsSet() const { return Target.IsValid(); }
    bool Matches(const FOGNativeContentDisableReview& Other) const;
    bool HasLiveConsumers() const;
};

/** Shared read-only model for native content management. Names come from the
 * published package UI labels, or an authenticated manifest's optional
 * ui.{display_name,description,group}. Recognized groups are worlds,
 * characters, audio, presentation, systems and other. Unknown metadata remains
 * unnamed; imported JSON never supplies installation or byte-verification proof. */
struct OFFLINEGAME_API FOGNativeContentLibrary
{
    TArray<FOGNativeContentLibraryEntry> Entries;
    const FOGNativeContentLibraryEntry* Find(const FOGContentId& Id) const;
    static bool Read(IOGWorldStore& Store,const FOGOptionalPackageHost* Host,
        const TMap<FOGContentId,FString>& RestoreFailures,int64 WorldTick,
        FOGNativeContentLibrary& Out,FString& Error);
    static bool ReviewDisable(IOGWorldStore& Store,const FOGOptionalPackageHost& Host,
        const FOGContentId& Id,int64 WorldTick,FOGNativeContentDisableReview& Out,FString& Error);
    static bool SameRecord(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B);
    static FText GroupLabel(FName Group);
    static FText StateLabel(EOGNativeContentState State);
    static FText StorageLabel(const FOGNativeContentLibraryEntry& Entry);
};
