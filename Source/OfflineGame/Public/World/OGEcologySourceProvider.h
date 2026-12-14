#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "OGEcologySourceProvider.generated.h"

class UOGEcologyHarvestDefinition;
struct FOGEntityId;
struct FHitResult;

/** Native input owns physical contact; a source/owner/request ID is not a hit. */
class FOGEcologyPhysicalContactAuthority final
{
public:
    /** Borrowed only for the synchronous settlement call. No retained hit,
     * provider pointer, or later reuse of an old motion contact. */
    const FHitResult& GetHit() const { return Hit; }
    int64 GetSelectedOccupation() const { return SelectedOccupation; }
private:
    friend class UOGEcologyHarvestComponent;
    FOGEcologyPhysicalContactAuthority(const FHitResult& Contact,int64 Epoch) : Hit(Contact),SelectedOccupation(Epoch) {}
    const FHitResult& Hit;
    int64 SelectedOccupation=-1;
    FOGEcologyPhysicalContactAuthority(const FOGEcologyPhysicalContactAuthority&) = delete;
    FOGEcologyPhysicalContactAuthority& operator=(const FOGEcologyPhysicalContactAuthority&) = delete;
};

/** Native admitted World content owns exact physical source identity and settlement.
 * Generic harvesting must not select a particular World or generator. */
UINTERFACE(meta=(CannotImplementInterfaceInBlueprint))
class OFFLINEGAME_API UOGEcologySourceProvider : public UInterface
{
    GENERATED_BODY()
};
class OFFLINEGAME_API IOGEcologySourceProvider
{
    GENERATED_BODY()
public:
    virtual bool ResolveEcologyHit(const FHitResult& Hit,FString& OutSource,FString& Error) const=0;
    /** Empty only for preserved legacy mesh-based source bindings. */
    virtual FString GetEcologyRuleId() const { return FString(); }
    virtual bool CommitEcologyHarvest(const FString& Source,const UOGEcologyHarvestDefinition& Rule,
        const FOGEntityId& Ruler,const FOGEntityId& Unit,const FOGEntityId& Request,const FOGEcologyPhysicalContactAuthority&, FString& Error)=0;
};
