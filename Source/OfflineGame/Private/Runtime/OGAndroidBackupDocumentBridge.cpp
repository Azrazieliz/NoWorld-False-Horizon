#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"

#if PLATFORM_WINDOWS
#include "Framework/Application/SlateApplication.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <commdlg.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#endif

namespace
{
#if PLATFORM_WINDOWS
FName DesktopTransferState = TEXT("idle");
FString DesktopTransferDetail;

bool ChooseWindowsBackup(bool bSaving, const FString& SuggestedName, FString& OutPath, FString& Error)
{
    TArray<WIDECHAR> Filename;
    Filename.SetNumZeroed(32768);
    if (!SuggestedName.IsEmpty()) FCStringWide::Strncpy(Filename.GetData(), *SuggestedName, Filename.Num());
    constexpr WIDECHAR Filter[] = L"NoWorld backup (*.db)\0*.db\0\0";
    OPENFILENAMEW Dialog{};
    Dialog.lStructSize = sizeof(Dialog);
    if (FSlateApplication::IsInitialized())
        Dialog.hwndOwner = static_cast<HWND>(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr));
    Dialog.lpstrFile = Filename.GetData();
    Dialog.nMaxFile = Filename.Num();
    Dialog.lpstrFilter = Filter;
    Dialog.lpstrDefExt = L"db";
    Dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_NOFOLLOWLINKS |
        (bSaving ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);

    const bool bChosen = bSaving ? !!::GetSaveFileNameW(&Dialog) : !!::GetOpenFileNameW(&Dialog);
    if (bChosen)
    {
        OutPath = Filename.GetData();
        return true;
    }
    const uint32 Failure = ::CommDlgExtendedError();
    if (Failure != 0)
    {
        Error = FString::Printf(TEXT("Windows could not open the backup picker (%u)."), Failure);
        DesktopTransferState = TEXT("error");
        DesktopTransferDetail = Error;
        return false;
    }
    DesktopTransferState = TEXT("cancelled");
    DesktopTransferDetail = TEXT("Backup selection cancelled.");
    return true;
}

bool CopyWindowsBackup(const FString& Source, const FString& Destination, FName Success, FString& Error)
{
    auto& Files = IFileManager::Get();
    const FString Canonical = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OfflineGame"), TEXT("WorldState.db"));
    if (!Files.FileExists(*Source))
    {
        Error = TEXT("The selected backup document is no longer available.");
        DesktopTransferState = TEXT("error");
        DesktopTransferDetail = Error;
        return false;
    }
    if (FPaths::IsSamePath(Destination, Canonical) || FPaths::IsSamePath(Source, Canonical) ||
        FPaths::IsSamePath(Destination, Canonical + TEXT("-wal")) ||
        FPaths::IsSamePath(Destination, Canonical + TEXT("-shm")) ||
        FPaths::IsSamePath(Source, Canonical + TEXT("-wal")) ||
        FPaths::IsSamePath(Source, Canonical + TEXT("-shm")))
    {
        Error = TEXT("Select a backup document, outside the live World database.");
        DesktopTransferState = TEXT("error");
        DesktopTransferDetail = Error;
        return false;
    }

    if (!FPaths::IsSamePath(Source, Destination))
    {
        const FString Staging = Destination + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
        if (Files.Copy(*Staging, *Source, false) != COPY_OK ||
            !Files.Move(*Destination, *Staging, true))
        {
            Files.Delete(*Staging, false, true);
            Error = TEXT("Could not copy the selected backup document.");
            DesktopTransferState = TEXT("error");
            DesktopTransferDetail = Error;
            return false;
        }
    }
    DesktopTransferState = Success;
    DesktopTransferDetail = FPaths::GetCleanFilename(Destination);
    return true;
}
#endif

#if PLATFORM_ANDROID
bool CallPickerMethod(
    const char* MethodName,
    const char* Signature,
    const TArray<FString>& Arguments,
    FString& OutError)
{
    JNIEnv* Env = FAndroidApplication::GetJavaEnv();
    if (!Env)
    {
        OutError = TEXT("Android Java environment is unavailable.");
        return false;
    }

    jmethodID Method = FJavaWrapper::FindMethod(
        Env,
        FJavaWrapper::GameActivityClassID,
        MethodName,
        Signature,
        false);
    if (!Method)
    {
        OutError = TEXT("Android backup document bridge method is unavailable.");
        return false;
    }

    if (Arguments.IsEmpty())
    {
        FJavaWrapper::CallVoidMethod(Env, FJavaWrapper::GameActivityThis, Method);
        return true;
    }

    if (Arguments.Num() == 1)
    {
        jstring A0 = Env->NewStringUTF(TCHAR_TO_UTF8(*Arguments[0]));
        FJavaWrapper::CallVoidMethod(
            Env,
            FJavaWrapper::GameActivityThis,
            Method,
            A0);
        Env->DeleteLocalRef(A0);
        return true;
    }

    if (Arguments.Num() == 2)
    {
        jstring A0 = Env->NewStringUTF(TCHAR_TO_UTF8(*Arguments[0]));
        jstring A1 = Env->NewStringUTF(TCHAR_TO_UTF8(*Arguments[1]));
        FJavaWrapper::CallVoidMethod(
            Env,
            FJavaWrapper::GameActivityThis,
            Method,
            A0,
            A1);
        Env->DeleteLocalRef(A0);
        Env->DeleteLocalRef(A1);
        return true;
    }

    OutError = TEXT("Unsupported Android backup bridge argument count.");
    return false;
}
#endif
}

bool FOGAndroidBackupDocumentBridge::LaunchExport(
    const FString& SourceBackupPath,
    const FString& SuggestedFileName,
    FString& OutError)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    if (SourceBackupPath.IsEmpty() ||
        SuggestedFileName.IsEmpty())
    {
        OutError = TEXT("Backup export source/name is empty.");
        return false;
    }

    return CallPickerMethod(
        "AndroidThunkJava_OGExportBackup",
        "(Ljava/lang/String;Ljava/lang/String;)V",
        { IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*SourceBackupPath), SuggestedFileName },
        OutError);
#elif PLATFORM_WINDOWS
    FString Destination;
    if (!ChooseWindowsBackup(true, SuggestedFileName, Destination, OutError)) return false;
    return Destination.IsEmpty() || CopyWindowsBackup(SourceBackupPath, Destination, TEXT("exported"), OutError);
#else
    OutError = TEXT("External document export requires a supported platform picker.");
    return false;
#endif
}

bool FOGAndroidBackupDocumentBridge::LaunchImport(
    const FString& InternalDestinationPath,
    FString& OutError)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    if (InternalDestinationPath.IsEmpty())
    {
        OutError = TEXT("Backup import destination is empty.");
        return false;
    }

    return CallPickerMethod(
        "AndroidThunkJava_OGImportBackup",
        "(Ljava/lang/String;)V",
        { IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath) },
        OutError);
#elif PLATFORM_WINDOWS
    FString Source;
    if (!ChooseWindowsBackup(false, FString(), Source, OutError)) return false;
    return Source.IsEmpty() || CopyWindowsBackup(Source, InternalDestinationPath, TEXT("imported"), OutError);
#else
    OutError = TEXT("External document import requires a supported platform picker.");
    return false;
#endif
}

FName FOGAndroidBackupDocumentBridge::GetTransferState(
    FString& OutDetail)
{
    OutDetail.Reset();
#if PLATFORM_ANDROID
    JNIEnv* Env = FAndroidApplication::GetJavaEnv();
    if (!Env)
    {
        return FName(TEXT("error"));
    }

    jmethodID Method = FJavaWrapper::FindMethod(
        Env,
        FJavaWrapper::GameActivityClassID,
        "AndroidThunkJava_OGGetBackupTransferState",
        "()Ljava/lang/String;",
        false);
    if (!Method)
    {
        return FName(TEXT("error"));
    }

    jstring Result = static_cast<jstring>(
        FJavaWrapper::CallObjectMethod(
            Env,
            FJavaWrapper::GameActivityThis,
            Method));
    if (!Result)
    {
        return FName(TEXT("idle"));
    }

    const char* Utf = Env->GetStringUTFChars(Result, nullptr);
    FString Combined = UTF8_TO_TCHAR(Utf ? Utf : "");
    if (Utf)
    {
        Env->ReleaseStringUTFChars(Result, Utf);
    }
    Env->DeleteLocalRef(Result);

    FString State;
    if (!Combined.Split(TEXT("|"), &State, &OutDetail))
    {
        State = Combined;
    }
    return State.IsEmpty()
        ? FName(TEXT("idle"))
        : FName(*State);
#elif PLATFORM_WINDOWS
    OutDetail = DesktopTransferDetail;
    return DesktopTransferState;
#else
    return FName(TEXT("unsupported"));
#endif
}

bool FOGAndroidBackupDocumentBridge::ChooseAutomaticBackupFolder(FString& OutError)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    return CallPickerMethod("AndroidThunkJava_OGChooseBackupFolder", "()V", {}, OutError);
#else
    OutError = TEXT("Android backup folders are available on Android.");
    return false;
#endif
}

bool FOGAndroidBackupDocumentBridge::ShouldQueueAutomaticBackup()
{
#if PLATFORM_ANDROID
    if (JNIEnv* Env = FAndroidApplication::GetJavaEnv())
    {
        const jmethodID Method = FJavaWrapper::FindMethod(
            Env, FJavaWrapper::GameActivityClassID, "AndroidThunkJava_OGShouldQueueAutomaticBackup", "()Z", false);
        return Method && Env->CallBooleanMethod(FJavaWrapper::GameActivityThis, Method) == JNI_TRUE;
    }
#endif
    return false;
}

bool FOGAndroidBackupDocumentBridge::QueueAutomaticBackup(
    const FString& SourcePath, const FString& Name, FString& OutError)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    return CallPickerMethod("AndroidThunkJava_OGQueueAutomaticBackup",
        "(Ljava/lang/String;Ljava/lang/String;)V",
        { IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*SourcePath), Name }, OutError);
#else
    OutError = TEXT("Android backup folders are available on Android.");
    return false;
#endif
}

FName FOGAndroidBackupDocumentBridge::GetAutomaticBackupState()
{
#if PLATFORM_ANDROID
    if (JNIEnv* Env = FAndroidApplication::GetJavaEnv())
    {
        const jmethodID Method = FJavaWrapper::FindMethod(
            Env, FJavaWrapper::GameActivityClassID, "AndroidThunkJava_OGGetAutomaticBackupState",
            "()Ljava/lang/String;", false);
        if (Method)
        {
            const jstring Result = static_cast<jstring>(
                FJavaWrapper::CallObjectMethod(Env, FJavaWrapper::GameActivityThis, Method));
            if (Result)
            {
                const char* Utf = Env->GetStringUTFChars(Result, nullptr);
                const FName State(Utf ? UTF8_TO_TCHAR(Utf) : TEXT("no_folder"));
                if (Utf)
                {
                    Env->ReleaseStringUTFChars(Result, Utf);
                }
                Env->DeleteLocalRef(Result);
                return State;
            }
        }
    }
    return TEXT("no_folder");
#else
    return TEXT("unsupported");
#endif
}
