#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "OGEcologySourceProvider.generated.h"

class UOGEcologyHarvestDefinition;
struct FOGEntityId;

/** Native input owns physical contact; a source/owner/request ID is not a hit. */
class FOGEcologyPhysicalContactAuthority final
{
private:
    friend class UOGEcologyHarvestComponent;
    FOGEcologyPhysicalContactAuthority() {}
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
