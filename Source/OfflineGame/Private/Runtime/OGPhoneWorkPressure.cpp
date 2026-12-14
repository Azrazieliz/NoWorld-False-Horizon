#include "Runtime/OGPhoneWorkPressure.h"
#include "Intelligence/OGAsterionNativeHost.h"
#include "Async/Async.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeExit.h"
#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#endif

namespace OGPhoneWorkSignals
{
struct FSnapshot
{
    double Started=0;
    FOGPhoneWorkPressure Data;
};

FSnapshot Read()
{
    FSnapshot Measured;
    Measured.Started=FPlatformTime::Seconds();
    auto& Data=Measured.Data;
    uint64 Free=FPlatformMemory::GetStats().AvailablePhysical;
#if PLATFORM_ANDROID
    // Neither a worker nor the callback borrows an Activity across
    // recreation. The Java bridge holds the process Application only.
    auto* Env=FAndroidApplication::GetJavaEnv();
    if (!Env || !FJavaWrapper::GameActivityClassID || Env->ExceptionCheck()) return Measured;
    const auto ActivityClass=static_cast<jclass>(Env->NewLocalRef(FJavaWrapper::GameActivityClassID));
    if (!ActivityClass)
    { if (Env->ExceptionCheck()) Env->ExceptionClear(); return Measured; }
    ON_SCOPE_EXIT { Env->DeleteLocalRef(ActivityClass); };
    // A missing method means no grant, not an assert or a permissive sample.
    const jmethodID Method=Env->GetStaticMethodID(ActivityClass,"AndroidThunkJava_OGPhoneWorkPressure","()[J");
    if (!Method)
    { if (Env->ExceptionCheck()) Env->ExceptionClear(); return Measured; }
    const auto Result=static_cast<jlongArray>(Env->CallStaticObjectMethod(ActivityClass,Method));
    if (Env->ExceptionCheck() || !Result)
    { if (Env->ExceptionCheck()) Env->ExceptionClear(); return Measured; }
    ON_SCOPE_EXIT { Env->DeleteLocalRef(Result); };
    jlong Values[5]={};
    constexpr jsize ValueCount=static_cast<jsize>(UE_ARRAY_COUNT(Values));
    if (Env->GetArrayLength(Result)!=ValueCount || Env->ExceptionCheck())
    { if (Env->ExceptionCheck()) Env->ExceptionClear(); return Measured; }
    Env->GetLongArrayRegion(Result,0,ValueCount,Values);
    if (Env->ExceptionCheck()) { Env->ExceptionClear(); return Measured; }
    // Respect the current OS low-memory watermark. Android 29+ reports
    // MODERATE=2 and SEVERE=3. Pre-29 has no such signal and conserves.
    if (Values[1]<0 || Values[0]<=Values[1] || Values[2]!=0 || Values[3]>=3) return Measured;
    const uint64 Device=static_cast<uint64>(Values[0]-Values[1]);
    Free=Free?FMath::Min(Free,Device):Device;
    Data.bConserve=Values[3]<0 || Values[3]>=2 || Values[4]!=0;
#endif
    // Host, renderer, streaming and the OS remain live beside the provider.
    // These are prospective allowances, not reservations or a storage cap.
    Data.WorkBytes=Free/(Data.bConserve?4:3);
    uint64 Peak=0;
    if (!FOGAsterionNativeHost::ReadProcessMemory(Data.NativeLimit,Data.NativeLive,Peak))
        Data.NativeLimit=Data.NativeLive=0;
    Data.bHold=Data.WorkBytes==0 || (Data.NativeLimit && Data.NativeLive>Data.NativeLimit);
    return Measured;
}

struct FPump
{
    TFuture<FSnapshot> Probe;
    FOGPhoneWorkPressure Published;
    double Next=0,Last=0,Boundary=0;
    bool bRecovering=false;
};
FPump& Pump()
{
    static FPump State;
    return State;
}
}

void FOGPhoneWorkPressure::Invalidate()
{
    check(IsInGameThread());
    auto& State=OGPhoneWorkSignals::Pump();
    State.Boundary=FPlatformTime::Seconds();
    State.Published.bHold=true;
    State.Next=0;
}

FOGPhoneWorkPressure FOGPhoneWorkPressure::Current()
{
    check(IsInGameThread());
    auto& State=OGPhoneWorkSignals::Pump();
    const double Now=FPlatformTime::Seconds();
    if (State.Probe.IsValid() && State.Probe.IsReady())
    {
        const auto Sample=State.Probe.Get();
        State.Probe=TFuture<OGPhoneWorkSignals::FSnapshot>();
        if (Sample.Started>=State.Boundary && Now-Sample.Started<=4.0)
        {
            FOGPhoneWorkPressure Observed=Sample.Data;
            if (Observed.bHold) State.bRecovering=true;
            else if (State.bRecovering)
            {
                // A single short cold reading must not start another hot run.
                State.bRecovering=false;
                Observed.bHold=true;
            }
            Observed.Epoch=State.Published.Epoch+1;
            State.Published=Observed;
            State.Last=Sample.Started;
        }
    }
    if (!State.Probe.IsValid() && Now>=State.Next)
    {
        State.Next=Now+1.0;
        State.Probe=Async(EAsyncExecution::ThreadPool,[]{ return OGPhoneWorkSignals::Read(); });
    }
    if (Now-State.Last>4.0) State.Published.bHold=true;
    return State.Published;
}
