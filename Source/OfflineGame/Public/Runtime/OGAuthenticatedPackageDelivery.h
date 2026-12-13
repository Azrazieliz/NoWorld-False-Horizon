#pragma once
#include "CoreMinimal.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"

/** Authenticate a delivery without treating the delivered manifest, save, or key as authority.
 * The public keys are compiled into the base APK. No production key is supplied by the code. */
class OFFLINEGAME_API FOGAuthenticatedPackageDelivery
{
public:
    static constexpr int32 MaxEnvelopeCharacters=16*1024*1024;
    static bool HasConfiguredTrust();
    /** Measure actual standalone installed APK bytes; never a supplied filename. */
    static bool MeasureInstalledApplicationSha256(FString& Digest,FString& Error);
    static bool VerifyForInstalledApplication(const FString& Envelope,FOGTrustedOptionalPackageInstall& Out,FString& Error);
};
