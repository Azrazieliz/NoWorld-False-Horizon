#pragma once

#include "CoreMinimal.h"
#include "World/OGDomainConstructionManagement.h"

struct FOGNativeDomainConceptChoice
{
    FOGContentId Id;
    FText Title,Description;
    int32 Grade=0;
    bool bHasTitle=false;
};
struct FOGNativeDomainConceptGroup
{
    FName Name;
    FText Title,Description;
    int32 Minimum=0,Maximum=0;
    TArray<FOGContentId> Choices;
    bool bStats=false,bRules=false,bCapabilities=false,bCommands=false;
};
/** A known current operation's source layout, never hidden predicate text. */
struct FOGNativeDomainConceptSource
{
    FOGEntityId ActorId,CoreId,TerritoryId,TargetId;
    FOGContentId OperationId,ProfileId,ConstructorId;
    FText OperationTitle,ProfileTitle,ConstructorTitle,Description;
    TArray<FOGNativeDomainConceptGroup> Groups;
    TArray<FOGNativeDomainConceptChoice> Concepts;
    FName GradeGroup,InputResultState;
    int32 GradeOccurrence=0,MaximumInputs=0;
    FString Witness;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Consumers;
    const FOGNativeDomainConceptChoice* Find(const FOGContentId& Id) const;
};

class OFFLINEGAME_API FOGNativeDomainConceptPresentation
{
public:
    static bool ReadSource(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGDomainConceptConstructionRequest& Request,int64 Tick,
        TSharedPtr<FOGNativeDomainConceptSource>& Out,FString& Error);
    /** Checks only the disclosed selection grammar; actual qualification is Review. */
    static bool ValidateSelection(const FOGNativeDomainConceptSource& Source,
        const TMap<FName,TArray<FOGContentId>>& Inputs,FString& PlayerReason);
    static void DescribeResult(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
        const FOGDomainConstructionReview& Review,TArray<FString>& Lines);
    static FString InputFate(FName State);
};
