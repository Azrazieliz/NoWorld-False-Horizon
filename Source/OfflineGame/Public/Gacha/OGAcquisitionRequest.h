#pragma once

#include "Gacha/OGGachaDefinitions.h"
#include "Persistence/OGWorldStore.h"

/** Durable confirmation of one authorized draw, separate from the per-copy
 * acquisition records and ordinary banner pity. A retry returns the same copies. */
class OFFLINEGAME_API FOGAcquisitionRequest
{
public:
    /** Presentation only. Unlike historical Read, requires the acquired copy
     * to remain live, under the original owner and in the recorded form.
     * Neither missing evidence nor a subsequent transfer changes history. */
    static bool ReadCurrentResultCopy(IOGWorldStore& Store,const FOGEntityId& Ruler,
        const FOGGachaPullResult& Result,int64 Tick,FOGCharacterManifestationRecord& Out,FString& Error);
    static FOGEntityId PlanResult(const FOGEntityId& Plan,int64 Ordinal);
    static FOGEntityId Identity(const FOGContentId& Banner,const FOGEntityId& Ruler,int64 Seed,int32 Count,
        const FString& Confirmation,const FOGContentId& Ticket,const FOGContentId& Designation);
    static bool Read(IOGWorldStore& Store,const FOGEntityId& Request,const FOGEntityId& Ruler,
        bool& Found,TArray<FOGGachaPullResult>& Out,FString& Error,
        const FOGContentId& ExecutionRule=FOGContentId(),const FOGEntityId& SourceEvent=FOGEntityId(),
        const FOGEntityId& Plan=FOGEntityId(),int64 Ordinal=0,
        TSet<FOGEntityId>* HeroicCopies=nullptr);
    static bool Commit(IOGWorldStore& Store,const FOGEntityId& Request,const FOGEntityId& Ruler,
        const FOGContentId& Banner,int64 Tick,const TArray<FOGGachaPullResult>& Results,FString& Error,
        const FOGContentId& ExecutionRule=FOGContentId(),const FOGEntityId& SourceEvent=FOGEntityId(),
        const FOGEntityId& Plan=FOGEntityId(),int64 Ordinal=0);
};
