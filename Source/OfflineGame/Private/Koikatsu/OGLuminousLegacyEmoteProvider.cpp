#include "Koikatsu/OGLuminousV3PlayableCharacter.h"

void AOGLuminousV3PlayableCharacter::ListWorldEmotes(TArray<FText>& Out) const
{
    Out.Reset();
    if (!IsBoundToOwnedLuminousCombatUnit(BoundOwnedRuler,BoundOwnedManifestation,BoundOwnedVersion)) return;
    for (const TCHAR* Label : {TEXT("Thoughtful"),TEXT("Greeting"),TEXT("Expressive"),TEXT("Bow"),TEXT("Dance")})
        Out.Add(FText::FromString(Label));
}
bool AOGLuminousV3PlayableCharacter::PlayWorldEmote(int32 Index,FString& Error)
{
    TArray<FText> Available; ListWorldEmotes(Available);
    if (!Available.IsValidIndex(Index))
    { Error=TEXT("The selected authored pose is unavailable."); return false; }
    if (!PlayGate09AuthoredEmote(static_cast<EOGLuminousV3AuthoredEmote>(Index)))
    { Error=GetLastLuminousError(); return false; }
    Error.Reset(); return true;
}
