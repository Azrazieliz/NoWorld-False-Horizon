#pragma once

#include "Intelligence/OGIntelligenceDefinition.h"
#include "Intelligence/OGAsterionNativeHost.h"
#include "Persistence/OGWorldStore.h"
#include "OGCanonicalIdentityLink.generated.h"

/** An explicit cross-authority reference, never a new Nexus ID allocator.
 * Publication alone is insufficient: the real signed K07 canonical query must
 * admit the exact existing CH record before the World retains a mapping. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCanonicalIdentityLinkDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCanonicalIdentityLinkDefinition() { System=DefinitionSystem(); }
    static FName DefinitionSystem() { return TEXT("character_identity_link"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId NoWorldIdentity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGIntelligenceSource AuthoritySource;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIntelligenceSource> DependenciesSources;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CanonicalCharacterId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString TrustedKeysJson=TEXT("{}");
    /** A later source revision must explicitly name the retained predecessor. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PreviousAuthorityRevision;
    /** Explicit reference migration only. Existing Manifestations and Versions
     * keep their stored identity and all independent progression/history. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId PreviousNoWorldIdentity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionWork=1000000;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionReadBytes=67108864;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionOutputBytes=16777216;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ExecutionMemoryBytes=268435456;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumHistoryRevisions=4096;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

struct OFFLINEGAME_API FOGPreparedCanonicalIdentityLink
{
    TStrongObjectPtr<UOGCanonicalIdentityLinkDefinition> Definition;
    TUniquePtr<FOGDefinitionConsumerLease> Consumer;
    FOGAsterionInvocation Invocation;
    FString DefinitionFingerprint;
    FString ProvenanceJson;
};

/** Result keeps all layers distinct. External identity does not identify a
 * Version or independent Manifestation and does not prove acquired K01 ability. */
struct OFFLINEGAME_API FOGCanonicalIdentityResolution
{
    FString AuthorityNamespace;
    FString AuthorityRevision;
    FString CanonicalCharacterId;
    FOGContentId NoWorldIdentity;
    FOGContentId RequestedNoWorldIdentity;
    bool bHistoricalLocalAlias=false;
    bool bHistoricalAuthority=false;
    FString RequestedAuthorityRevision;
    FString RequestedEntryDigest;
    FString AuthoritySourceSha256;
    FString CanonicalObject;
    FString CanonicalName;
    FString EntryDigest;
    FString Lifecycle;
    FString AssociationStatus;
    FString AsterionAssociationJson;
    FString CharacterAuthority,CharacterRevision,CharacterObject;
    FOGContentId LinkDefinitionId;
    FOGEntityId MappingReceiptId,PreviousMappingReceiptId,RequestedMappingReceiptId;
    int64 AdmittedTick=-1;
    /** Filled only by ResolveManifestation; a CH mapping never supplies these. */
    FOGEntityId ManifestationId,OwningRulerId,OriginPullEventId;
    FOGContentId ActiveVersionId;
    int64 AcquisitionWorldTick=-1;
    int64 AcquisitionOrdinal=-1;
    /** This identifies a reference, never execution ability, physical
     * presence, a right to use assets, or migration of a historical copy. */
    bool HasCurrentCharacterReference() const
    {
        return !bHistoricalLocalAlias && !bHistoricalAuthority && Lifecycle==TEXT("active") && AssociationStatus==TEXT("associated") &&
            !CharacterAuthority.IsEmpty() && !CharacterRevision.IsEmpty() && !CharacterObject.IsEmpty();
    }
};

class OFFLINEGAME_API FOGCanonicalIdentityLinkService
{
public:
    FOGCanonicalIdentityLinkService(IOGWorldStore& InStore,FOGOptionalPackageHost* InHost):Store(InStore),Host(InHost) {}
    bool ListPending(TArray<FOGContentId>& Out,FString& Error) const;
    /** Cheap catalogue snapshot. Fingerprint and package work is done per candidate. */
    void ListCandidates(TArray<FOGContentId>& Out) const;
    /** Pass bPending to skip and release already admitted candidates. */
    bool Prepare(const FOGContentId& Definition,int64 ProcessMemoryBytes,FOGPreparedCanonicalIdentityLink& Out,
        FString& Error,bool* bPending=nullptr);
    bool Admit(const FOGPreparedCanonicalIdentityLink& Prepared,const FOGAsterionInvocationResult& Proof,int64 Tick,FString& Error);
    bool ResolveExternal(const FString& AuthorityNamespace,const FString& CanonicalCharacterId,
        bool& bFound,FOGCanonicalIdentityResolution& Out,FString& Error) const;
    /** Exact historical address only. The admitted revision and the local
     * receipt are both required; neither a name nor a later head substitutes. */
    bool ResolveAtReceipt(const FString& AuthorityNamespace,const FString& CanonicalCharacterId,
        const FString& AuthorityRevision,const FOGEntityId& ReceiptId,
        bool& bFound,FOGCanonicalIdentityResolution& Out,FString& Error) const;
    bool ResolveLocal(const FOGContentId& Identity,bool& bFound,FOGCanonicalIdentityResolution& Out,FString& Error) const;
    bool ResolveManifestation(const FOGEntityId& Manifestation,bool& bFound,FOGCanonicalIdentityResolution& Out,FString& Error) const;
    /** Exact source spellings only. Ambiguity is returned, never guessed away.
     * Broader language normalization remains the upstream authority's contract. */
    bool FindExactAlias(const FString& AuthorityNamespace,const FString& Text,const FString& Locale,const FString& Scope,
        TArray<FOGCanonicalIdentityResolution>& Out,FString& Error) const;
private:
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};

