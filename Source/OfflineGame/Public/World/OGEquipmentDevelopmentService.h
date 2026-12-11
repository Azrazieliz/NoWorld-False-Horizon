#pragma once

#include "World/OGEquipmentDevelopmentDefinition.h"
#include "Objects/OGObjectActionDefinition.h"

class IOGWorldStore;
class FJsonObject;
class FJsonValue;
class FOGOptionalPackageHost;
struct FOGWorldEvent;

struct OFFLINEGAME_API FOGEquipmentDevelopmentGrant
{
    FOGDefinitionReference Behavior;
    FOGEntityId ReceiptId;
    TArray<FOGDefinitionReference> Sources;
};

struct OFFLINEGAME_API FOGEquipmentDevelopmentProjection
{
    FOGContentId OriginalObjectId;
    FOGContentId ObjectId;
    FOGContentId StageId;
    FOGEntityId ReceiptId;
    FText BestowedName;
    TArray<FOGEquipmentDevelopmentGrant> Behaviors;
    TArray<FOGDefinitionReference> Sources;
    TArray<FOGEntityId> DevelopmentReceipts;
    TArray<FOGEntityId> ModelTransformationReceipts;
};

/** Item state and lineage stay in the existing instance and immutable object
 * receipts. This service owns the earned development claim inside that state. */
class OFFLINEGAME_API FOGEquipmentDevelopmentService
{
public:
    static bool Qualify(IOGWorldStore& Store,const UOGObjectActionDefinition& Action,
        const FOGObjectActionPreview& Preview,int64 Tick,bool& Qualified,
        TSharedPtr<FJsonObject>& Proof,FString& Reason,FString& Error);
    static bool Read(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,int64 Tick,
        FOGEquipmentDevelopmentProjection& Out,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    /** Historical presentation comes from the immutable result and remains
     * readable when the optional mechanical source is not currently mounted. */
    static bool ReadHistoricalName(const IOGWorldStore& Store,const FOGItemInstanceRecord& Item,
        FText& Out,FString& Error);
    static bool VerifyActionReceipt(const IOGWorldStore& Store,const FOGWorldEvent& Receipt,FString& Error);
    /** Replays original earned admission even after a later lawful evolution. */
    static bool ReadBehaviorAtReceipt(IOGWorldStore& Store,const FOGEntityId& Item,
        const FOGContentId& Behavior,const FOGEntityId& Receipt,int64 Tick,
        TArray<FOGDefinitionReference>& OutSources,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    /** Exact saved development identifies a model even when multiple changes
     * share a tick. An empty pointed-to ID means the original, undeveloped item;
     * nullptr permits legacy tick-only recovery only when its model is certain. */
    static bool ReadModelAtAdmission(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,
        int64 AdmissionTick,int64 CurrentTick,const FOGEntityId* AdmittedDevelopment,
        FOGContentId& OutModel,TArray<FOGDefinitionReference>& OutSources,FString& Error,
        FOGOptionalPackageHost* Host=nullptr);
private:
    friend class FOGObjectActionService;
    static bool Apply(IOGWorldStore& Store,const UOGObjectActionDefinition& Action,
        const FOGObjectActionPreview& Preview,const FOGEntityId& Receipt,int64 Tick,
        const TArray<TSharedPtr<FJsonValue>>& Settlements,FOGItemInstanceRecord& Subject,
        TSharedPtr<FJsonObject>& Change,FString& Error);
};
