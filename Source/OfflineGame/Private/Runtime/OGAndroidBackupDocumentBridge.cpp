#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "HAL/FileManager.h"

#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#endif

namespace
{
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

    if (Arguments.Num() == 3)
    {
        jstring A0 = Env->NewStringUTF(TCHAR_TO_UTF8(*Arguments[0]));
        jstring A1 = Env->NewStringUTF(TCHAR_TO_UTF8(*Arguments[1]));
        jstring A2 = Env->NewStringUTF(TCHAR_TO_UTF8(*Arguments[2]));
        FJavaWrapper::CallVoidMethod(Env, FJavaWrapper::GameActivityThis, Method, A0, A1, A2);
        Env->DeleteLocalRef(A0);
        Env->DeleteLocalRef(A1);
        Env->DeleteLocalRef(A2);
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
    FString& OutError,
    const FString& ExpectedCatalogHash)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    const FName TransferState=GetTransferState(OutError);
    if (TransferState==FName(TEXT("pending_export")) || TransferState==FName(TEXT("pending_import")))
    { OutError=TEXT("Finish the pending Android document transfer first."); return false; }
    OutError.Reset();

    if (SourceBackupPath.IsEmpty() ||
        SuggestedFileName.IsEmpty())
    {
        OutError = TEXT("Backup export source/name is empty.");
        return false;
    }

    return CallPickerMethod(
        "AndroidThunkJava_OGExportBackup",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
        { IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*SourceBackupPath), SuggestedFileName, ExpectedCatalogHash },
        OutError);
#else
    OutError = TEXT("External document export is available on Android.");
    return false;
#endif
}

bool FOGAndroidBackupDocumentBridge::LaunchImport(
    const FString& InternalDestinationPath,
    FString& OutError, const FString& ExpectedSha256, int64 MaximumBytes)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    const FName TransferState=GetTransferState(OutError);
    if (TransferState==FName(TEXT("pending_export")) || TransferState==FName(TEXT("pending_import")))
    { OutError=TEXT("Finish the pending Android document transfer first."); return false; }
    OutError.Reset();

    if (InternalDestinationPath.IsEmpty())
    {
        OutError = TEXT("Backup import destination is empty.");
        return false;
    }

    if (!ExpectedSha256.IsEmpty() || MaximumBytes!=0)
    {
        bool ValidDigest=ExpectedSha256.IsEmpty() || ExpectedSha256.Len()==64;
        for (const TCHAR C:ExpectedSha256)
            if (!FChar::IsHexDigit(C)) { ValidDigest=false; break; }
        if (!ValidDigest || MaximumBytes<0)
        { OutError=TEXT("Invalid import digest or document limit."); return false; }
        return CallPickerMethod(
            "AndroidThunkJava_OGImportCheckedDocument",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
            { IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath),
              ExpectedSha256.ToLower(), LexToString(MaximumBytes) },OutError);
    }

    return CallPickerMethod(
        "AndroidThunkJava_OGImportBackup",
        "(Ljava/lang/String;)V",
        { IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath) },
        OutError);
#else
    OutError = TEXT("External document import is available on Android.");
    return false;
#endif
}

bool FOGAndroidBackupDocumentBridge::HasCompletedImport(const FString& InternalDestinationPath)
{
#if PLATFORM_ANDROID
    JNIEnv* Env = FAndroidApplication::GetJavaEnv();
    if (!Env || InternalDestinationPath.IsEmpty()) return false;
    jmethodID Method = FJavaWrapper::FindMethod(Env, FJavaWrapper::GameActivityClassID,
        "AndroidThunkJava_OGHasPublishedImport", "(Ljava/lang/String;)Z", false);
    if (!Method) return false;
    const FString AbsolutePath = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath);
    jstring Argument = Env->NewStringUTF(TCHAR_TO_UTF8(*AbsolutePath));
    if (!Argument) return false;
    const bool bPublished = Env->CallBooleanMethod(FJavaWrapper::GameActivityThis, Method, Argument) == JNI_TRUE;
    Env->DeleteLocalRef(Argument);
    return bPublished;
#else
    return false;
#endif
}

FName FOGAndroidBackupDocumentBridge::GetImportOutcome(const FString& InternalDestinationPath)
{
#if PLATFORM_ANDROID
    JNIEnv* Env=FAndroidApplication::GetJavaEnv();
    if (!Env || !FJavaWrapper::GameActivityThis || InternalDestinationPath.IsEmpty()) return NAME_None;
    const jmethodID Method=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,
        "AndroidThunkJava_OGImportOutcome","(Ljava/lang/String;)Ljava/lang/String;",false);
    if (!Method) return NAME_None;
    const FString Absolute=IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath);
    jstring Destination=Env->NewStringUTF(TCHAR_TO_UTF8(*Absolute));
    if (!Destination) return NAME_None;
    jstring Result=static_cast<jstring>(FJavaWrapper::CallObjectMethod(
        Env,FJavaWrapper::GameActivityThis,Method,Destination));
    Env->DeleteLocalRef(Destination);
    if (!Result) return NAME_None;
    const char* Utf=Env->GetStringUTFChars(Result,nullptr);
    const FName Outcome=Utf && *Utf?FName(UTF8_TO_TCHAR(Utf)):NAME_None;
    if (Utf) Env->ReleaseStringUTFChars(Result,Utf);
    Env->DeleteLocalRef(Result);
    return Outcome;
#else
    return NAME_None;
#endif
}

bool FOGAndroidBackupDocumentBridge::LaunchDeliveryFolder(const FString& StagingRoot,FString& OutError,const FString& CatalogChoice)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    const FName TransferState=GetTransferState(OutError);
    if (TransferState==TEXT("pending_export") || TransferState==TEXT("pending_import") || StagingRoot.IsEmpty())
    { OutError=TEXT("Finish the pending transfer before choosing a delivery folder."); return false; }
    OutError.Reset();
    const FString Root=IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*StagingRoot);
    if (Root.IsEmpty()) { OutError=TEXT("An internal staging directory is required."); return false; }
    return CallPickerMethod("AndroidThunkJava_OGImportDeliveryFolder","(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
        {Root,LexToString(FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters),CatalogChoice},OutError);
#else
    OutError=TEXT("Delivery folder selection is available on Android."); return false;
#endif
}

void FOGAndroidBackupDocumentBridge::CancelDeliveryFolder()
{
#if PLATFORM_ANDROID
    FString Error;
    CallPickerMethod("AndroidThunkJava_OGCancelDeliveryFolder","()V",{},Error);
#endif
}

bool FOGAndroidBackupDocumentBridge::DeliveryFolderStatus(FString& StageId,int32& Complete,int32& Total,FName& Problem)
{
    StageId.Reset(); Complete=0; Total=0; Problem=NAME_None;
#if PLATFORM_ANDROID
    JNIEnv* Env=FAndroidApplication::GetJavaEnv();
    if (!Env || !FJavaWrapper::GameActivityThis) return false;
    const jmethodID Method=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,
        "AndroidThunkJava_OGDeliveryFolderStatus","()Ljava/lang/String;",false);
    if (!Method) return false;
    jstring Result=static_cast<jstring>(FJavaWrapper::CallObjectMethod(Env,FJavaWrapper::GameActivityThis,Method));
    if (!Result) return false;
    const char* Utf=Env->GetStringUTFChars(Result,nullptr);
    const FString Status=UTF8_TO_TCHAR(Utf?Utf:"");
    if (Utf) Env->ReleaseStringUTFChars(Result,Utf);
    Env->DeleteLocalRef(Result);
    TArray<FString> Fields;
    Status.ParseIntoArray(Fields,TEXT("|"),false);
    if (Fields.Num()!=4 || !LexTryParseString(Complete,*Fields[1]) || !LexTryParseString(Total,*Fields[2]) ||
        Complete<0 || Complete>Total) return false;
    if (Fields[0]!=TEXT("-")) StageId=Fields[0];
    if (Fields[3]!=TEXT("-")) Problem=FName(*Fields[3]);
    return true;
#else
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
