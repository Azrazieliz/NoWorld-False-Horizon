#pragma once

#include "CoreMinimal.h"

#if PLATFORM_ANDROID
class UOGGameCoreSubsystem;

/** One active, visible content review. No supplied APK path, digest or
 * install grant. Results cannot outlive this review or cross a pause. */
class FOGDeliveryApplicationReview final
{
public:
    explicit FOGDeliveryApplicationReview(FSimpleDelegate OnInterrupted);
    ~FOGDeliveryApplicationReview();
    FOGDeliveryApplicationReview(const FOGDeliveryApplicationReview&)=delete;
    FOGDeliveryApplicationReview& operator=(const FOGDeliveryApplicationReview&)=delete;

    bool Pump();
    void Request();
    bool Ready() const;
    bool Failed() const;
    bool Suspended() const;
    void Retry();
    void Dismiss();
    void StopInstall();
    bool PreparingInstall() const;
    bool InstallReadbackReady() const;
    static bool AdvanceInstall(UOGGameCoreSubsystem& Core,const FString& Envelope,const FString& Source,
        FString& Uri,bool& bPending,FString& Error);

    /** Constrain the existing synchronous authorization call to this
     * session's measured, rechecked APK. No process-wide digest cache. */
    class FScope
    {
        TSharedPtr<FOGDeliveryApplicationReview> Owner;
        FOGDeliveryApplicationReview* Previous;
    public:
        explicit FScope(const TSharedPtr<FOGDeliveryApplicationReview>& Review);
        ~FScope();
        FScope(const FScope&)=delete;
        FScope& operator=(const FScope&)=delete;
    };
    static bool ReadScoped(FString& Digest,bool& bScoped);
private:
    struct FState;
    TUniquePtr<FState> State;
    void Background();
    void Foreground();
    void Deactivated();
    void Reactivated();
    void Interrupt();
};
#endif
