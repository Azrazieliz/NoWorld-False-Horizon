#pragma once
#include "Gacha/OGGachaDefinitions.h"

/** Presentation-only timing. Never acquires, previews RNG or changes a plan cursor. */
namespace OGAcquisitionReveal
{
    inline double CueSeconds(const FOGGachaPullResult& Committed)
    { return Committed.bDuplicateIdentity ? .20 : .45; }
    inline double CardSeconds(const FOGGachaPullResult& Committed)
    { return Committed.bDuplicateIdentity ? .40 : .85; }
    inline double ResultInterval(const FOGGachaPullResult& Committed,bool bReducedMotion)
    { return bReducedMotion ? .15 : CueSeconds(Committed)+CardSeconds(Committed); }
}
