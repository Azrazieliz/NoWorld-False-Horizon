#pragma once

#include "CoreMinimal.h"

class UOGMobileSettingsOverlay;
class AOGWorldPrototypeCharacter;

/** One canvas-space layout shared by paint and touch. No world facts or actions live here. */
struct FOGNativeWorldField
{
    FOGNativeWorldField(const UOGMobileSettingsOverlay* Overlay,float ClipX,float ClipY);

    float Left=0,Top=0,Right=0,Bottom=0,Width=0,Height=0,Unit=1;
    float MenuHeight=0,MenuWidth=0,MenuLeft=0,MenuGap=0;
    float MapSize=0,PartyWidth=0,PartyHeight=0;
    FVector2D SafeLow=FVector2D::ZeroVector, SafeHigh=FVector2D(1.,1.);
    bool bMeasured=false;
    bool IsWide() const { return Width>=Height; }
    float PartyY(int32 Row) const { return Top+MenuHeight+MenuGap+Row*(PartyHeight+MenuGap); }
};

/** Thumb reach is mirrored as a unit. The contextual action occupies a
 * separate row above the named controls, not the camera or movement area. */
struct FOGNativeWorldActions
{
    FOGNativeWorldActions(const FOGNativeWorldField& Field,const AOGWorldPrototypeCharacter& Character);
    FVector2D Center(int32 Column,int32 Row) const;
    float ButtonSize=0,Pitch=0,Edge=0,Bottom=0,PromptX=0,PromptY=0,PromptW=0;
    bool bLeft=false,bFirst=false,bSecond=false,bUltimate=false;
    int32 Rows=0;
};
