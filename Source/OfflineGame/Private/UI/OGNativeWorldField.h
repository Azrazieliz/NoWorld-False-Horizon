#pragma once

#include "CoreMinimal.h"

class UOGMobileSettingsOverlay;

/** One canvas-space layout shared by paint and touch. No world facts or actions live here. */
struct FOGNativeWorldField
{
    FOGNativeWorldField(const UOGMobileSettingsOverlay* Overlay,float ClipX,float ClipY);

    float Left=0,Top=0,Right=0,Bottom=0,Width=0,Height=0,Unit=1;
    float MenuHeight=0,MenuWidth=0,MenuLeft=0,MenuGap=0;
    float MapSize=0,PartyWidth=0,PartyHeight=0;
    bool IsWide() const { return Width>=Height; }
    float PartyY(int32 Row) const { return Top+MenuHeight+MenuGap+Row*(PartyHeight+MenuGap); }
};
