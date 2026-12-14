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
    FString& OutError,
    FString* OutText=nullptr)
{
    JNIEnv* Env=FAndroidApplication::GetJavaEnv();
    if (OutText) OutText->Reset();
    if (!Env || !FJavaWrapper::GameActivityThis || !FJavaWrapper::GameActivityClassID ||
        Arguments.Num()>3 || Env->ExceptionCheck())
    {
        OutError=TEXT("Android Files is not available yet.");
        return false;
    }

    // Local refs cannot outlive an Activity replacement or a failed call.
    // JNI modified UTF-8 is not regular UTF-8. Keep paths and titles in
    // UTF-16 all the way through, including supplementary characters.
    if (Env->PushLocalFrame(8)!=JNI_OK)
    {
        if (Env->ExceptionCheck()) Env->ExceptionClear();
        OutError=TEXT("Android could not prepare the file selection.");
        return false;
    }
    const bool bAccepted=[&]()
    {
        jobject Activity=Env->NewLocalRef(FJavaWrapper::GameActivityThis);
        if (!Activity || Env->ExceptionCheck()) return false;
        jmethodID Method=Env->GetMethodID(FJavaWrapper::GameActivityClassID,MethodName,Signature);
        if (!Method || Env->ExceptionCheck()) return false;
        jvalue Values[3]{};
        for (int32 I=0;I<Arguments.Num();++I)
        {
            const auto Units=StringCast<UTF16CHAR>(*Arguments[I],Arguments[I].Len());
            Values[I].l=Env->NewString(reinterpret_cast<const jchar*>(Units.Get()),Units.Length());
            if (!Values[I].l || Env->ExceptionCheck()) return false;
        }

        const char* Return=FCStringAnsi::Strchr(Signature,')');
        if (!Return) return false;
        if (Return[1]=='Z' && !OutText)
            return Env->CallBooleanMethodA(Activity,Method,Values)==JNI_TRUE;
        if (Return[1]=='V' && !OutText)
        {
            Env->CallVoidMethodA(Activity,Method,Values);
            return true;
        }
        if (!OutText || FCStringAnsi::Strcmp(Return+1,"Ljava/lang/String;")!=0) return false;
        auto Result=static_cast<jstring>(Env->CallObjectMethodA(Activity,Method,Values));
        if (!Result || Env->ExceptionCheck()) return false;
        const jsize Count=Env->GetStringLength(Result);
        if (Env->ExceptionCheck()) return false;
        if (!Count) return true;
        const jchar* Chars=Env->GetStringChars(Result,nullptr);
        if (!Chars) return false;
        const auto Converted=StringCast<TCHAR>(reinterpret_cast<const UTF16CHAR*>(Chars),Count);
        OutText->AppendChars(Converted.Get(),Converted.Length());
        Env->ReleaseStringChars(Result,Chars);
        return true;
    }();
    const bool bException=Env->ExceptionCheck();
    if (bException) Env->ExceptionClear();
    Env->PopLocalFrame(nullptr);
    if (!bAccepted || bException)
    {
        if (OutText) OutText->Reset();
        OutError=TEXT("The selection changed, Android Files is busy, or the request could not start.");
        return false;
    }
    return true;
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

    if (SourceBackupPath.IsEmpty() || ExpectedCatalogHash.IsEmpty() ||
        SuggestedFileName.IsEmpty())
    {
        OutError = TEXT("The selected export must have a source, name and approved file identity.");
        return false;
    }

    return CallPickerMethod(
        "AndroidThunkJava_OGExportBackup",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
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
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
            { IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath),
              ExpectedSha256.ToLower(), LexToString(MaximumBytes) },OutError);
    }

    return CallPickerMethod(
        "AndroidThunkJava_OGImportBackup",
        "(Ljava/lang/String;)Z",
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
    if (InternalDestinationPath.IsEmpty()) return false;
    const FString Absolute=IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath);
    FString Error;
    return !Absolute.IsEmpty() && CallPickerMethod("AndroidThunkJava_OGHasPublishedImport",
        "(Ljava/lang/String;)Z",{Absolute},Error);
#else
    return false;
#endif
}

FName FOGAndroidBackupDocumentBridge::GetImportOutcome(const FString& InternalDestinationPath)
{
#if PLATFORM_ANDROID
    if (InternalDestinationPath.IsEmpty()) return NAME_None;
    const FString Absolute=IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*InternalDestinationPath);
    FString Error,Outcome;
    if (Absolute.IsEmpty() || !CallPickerMethod("AndroidThunkJava_OGImportOutcome",
            "(Ljava/lang/String;)Ljava/lang/String;",{Absolute},Error,&Outcome) || Outcome.IsEmpty()) return NAME_None;
    return FName(*Outcome);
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
    return CallPickerMethod("AndroidThunkJava_OGImportDeliveryFolder","(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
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
    FString Error,Status;
    if (!CallPickerMethod("AndroidThunkJava_OGDeliveryFolderStatus","()Ljava/lang/String;",{},Error,&Status))
        return false;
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
    FString Combined;
    if (!CallPickerMethod("AndroidThunkJava_OGGetBackupTransferState",
            "()Ljava/lang/String;",{},OutDetail,&Combined) || Combined.IsEmpty())
        return FName(TEXT("error"));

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
    return CallPickerMethod("AndroidThunkJava_OGChooseBackupFolder", "()Z", {}, OutError);
#else
    OutError = TEXT("Android backup folders are available on Android.");
    return false;
#endif
}

bool FOGAndroidBackupDocumentBridge::ShouldQueueAutomaticBackup()
{
#if PLATFORM_ANDROID
    FString Error;
    return CallPickerMethod("AndroidThunkJava_OGShouldQueueAutomaticBackup","()Z",{},Error);
#else
    return false;
#endif
}

bool FOGAndroidBackupDocumentBridge::ReserveAutomaticBackup(
    const FString& SourcePath,const FString& Name,FString& OutToken,bool& bOutResumed,FString& OutError)
{
    OutToken.Reset(); bOutResumed=false; OutError.Reset();
#if PLATFORM_ANDROID
    FString Result;
    if (!CallPickerMethod("AndroidThunkJava_OGReserveAutomaticBackup",
        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
        {IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*SourcePath),Name},
        OutError,&Result)) return false;
    if (Result.Equals(TEXT("resumed"),ESearchCase::CaseSensitive))
    {
        bOutResumed=true;
        return true;
    }
    FGuid Parsed;
    if (Result.Len()!=32 || !FGuid::ParseExact(Result,EGuidFormats::Digits,Parsed) || !Parsed.IsValid() ||
        !Parsed.ToString(EGuidFormats::Digits).ToLower().Equals(Result,ESearchCase::CaseSensitive))
    {
        OutError=TEXT("Automatic backup needs a verified folder and unused staging slot.");
        return false;
    }
    OutToken=MoveTemp(Result);
    return true;
#else
    OutError=TEXT("Android backup folders are available on Android.");
    return false;
#endif
}

bool FOGAndroidBackupDocumentBridge::PinAutomaticBackup(const FString& Token,FString& OutError)
{
#if PLATFORM_ANDROID
    return CallPickerMethod("AndroidThunkJava_OGPinAutomaticBackup","(Ljava/lang/String;)Z",{Token},OutError);
#else
    OutError=TEXT("Android backup folders are available on Android.");
    return false;
#endif
}

void FOGAndroidBackupDocumentBridge::RefuseAutomaticBackup(const FString& Token)
{
#if PLATFORM_ANDROID
    FString Error;
    if (!Token.IsEmpty()) CallPickerMethod("AndroidThunkJava_OGRefuseAutomaticBackup",
        "(Ljava/lang/String;)V",{Token},Error);
#endif
}

bool FOGAndroidBackupDocumentBridge::QueueAutomaticBackup(
    const FString& SourcePath,const FString& Name,const FString& Token,FString& OutError)
{
    OutError.Reset();
#if PLATFORM_ANDROID
    return CallPickerMethod("AndroidThunkJava_OGQueueAutomaticBackup",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
        {IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*SourcePath),Name,Token},OutError);
#else
    OutError = TEXT("Android backup folders are available on Android.");
    return false;
#endif
}

FName FOGAndroidBackupDocumentBridge::GetAutomaticBackupState()
{
#if PLATFORM_ANDROID
    FString Error,State;
    return CallPickerMethod("AndroidThunkJava_OGGetAutomaticBackupState",
        "()Ljava/lang/String;",{},Error,&State) && !State.IsEmpty()?FName(*State):FName(TEXT("no_folder"));
#else
    return TEXT("unsupported");
#endif
}
