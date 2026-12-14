#pragma once

#include "CoreMinimal.h"

/** A sampled, advisory grant for existing optional workers. Never advances
 * a game clock, dispatches AI itself, or modifies a provider's authored job. */
struct FOGPhoneWorkPressure
{
    uint64 Epoch=0;
    uint64 WorkBytes=0;
    uint64 NativeLimit=0,NativeLive=0;
    bool bHold=true;
    bool bConserve=false;
    static FOGPhoneWorkPressure Current();
    static void Invalidate();
};
