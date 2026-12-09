#pragma once

#include "CoreMinimal.h"
#include "Runtime/OGPackageReportManagementRecords.h"

class IOGWorldStore;

/** Shared presentation for the inbox and on-screen report. */
struct OFFLINEGAME_API FOGReportPresentation
{
    FString Summary;
    TArray<FString> Analysis;
    int64 DeadlineWorldTick = -1;
    bool bUrgent = false;

    static bool Read(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGReportRecord& Report,
        int64 WorldTick, bool bIncludeAnalysis, FOGReportPresentation& Out, FString& Error);
};
