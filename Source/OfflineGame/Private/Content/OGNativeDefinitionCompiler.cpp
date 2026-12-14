#include "Content/OGNativeDefinitionCompiler.h"
#include "Characters/OGNativeAttachment.h"
#include "OGNativeDefinitionEvidence.h"
#include "Content/OGDefinitionLibrary.h"
#include "Core/OGEntityId.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "JsonObjectConverter.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Misc/EngineVersion.h"
#include "Misc/AssetRegistryInterface.h"
#include "Modules/ModuleManager.h"
#include "HAL/FileManager.h"
#include "UObject/UnrealType.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#if WITH_EDITOR
#include "Animation/OGSharedMotionLibrary.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Animation/MorphTarget.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "Characters/OGNativeArticulation.h"
#include "Characters/OGNativeAccessoryDynamics.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Characters/OGNativeCharacterDetail.h"
#include "Characters/OGNativeCharacterSurface.h"
#include "Runtime/OGNarrativePresentation.h"
#include "Sound/SoundWave.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetRegistry/AssetIdentifier.h"
#include "AssetRegistry/AssetData.h"
#include "UObject/SavePackage.h"
#endif

#if WITH_EDITOR
namespace
{
bool Fail(FString& Error,const FString& Detail) { Error=Detail; return false; }
FString FullPath(const FString& Path)
{
    FString Full=FPaths::ConvertRelativePathToFull(Path); FPaths::NormalizeFilename(Full);
    return FPaths::CollapseRelativeDirectories(Full)?Full:FString();
}
bool Sha(const FString& Text)
{ if (Text.Len()!=64) return false; for (const auto C:Text) if (!FChar::IsHexDigit(C) || FChar::IsUpper(C)) return false; return true; }
bool ExactVersion(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int32& Version)
{
    double Value=0;
    if (!Object->TryGetNumberField(Key,Value) || !FMath::IsFinite(Value) || Value<1 || Value>MAX_int32 || Value!=FMath::FloorToDouble(Value)) return false;
    Version=static_cast<int32>(Value); return true;
}
bool ReadObject(const TSharedPtr<FJsonValue>& Value,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!Value || Value->Type!=EJson::Object) return Fail(Error,TEXT("Production rows must be explicit JSON objects."));
    Out=Value->AsObject(); return Out.IsValid();
}
bool Fields(const TSharedPtr<FJsonObject>& Object,const TSet<FString>& Allowed,FString& Error)
{
    for (const auto& Pair:Object->Values)
    {
        const auto* Field=Allowed.Find(Pair.Key);
        if (!Field || !Field->Equals(Pair.Key,ESearchCase::CaseSensitive))
            return Fail(Error,TEXT("Unsupported native-production field: ")+Pair.Key);
    }
    return true;
}
bool ReadPlan(const FString& Path,FString& Text,FString& Hash,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes,*Path) || Bytes.IsEmpty()) return Fail(Error,TEXT("Cannot read the complete native production plan."));
    auto Crypto=IPlatformCrypto::Get().CreateContext(); if (!Crypto) return Fail(Error,TEXT("Native production SHA256 is unavailable."));
    auto Hasher=Crypto->CreateSHA256Hasher(); uint8 Digest[32];
    if (Hasher.Init()!=EPlatformCryptoResult::Success || Hasher.Update(MakeArrayView<const uint8>(Bytes.GetData(),Bytes.Num()))!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success)
        return Fail(Error,TEXT("Cannot retain the actual production-plan byte identity."));
    Hash=BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower();
    FFileHelper::BufferToString(Text,Bytes.GetData(),Bytes.Num());
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out.IsValid();
}
struct FCompiler
{
    FString PlanHash;
    TMap<FString,FString> Pins;
    TSet<FString> NewAssets,NativeReferences;
    TArray<TStrongObjectPtr<UDataAsset>> Assets;
    TArray<TStrongObjectPtr<UDataAsset>> ExternalSources;
    TArray<TStrongObjectPtr<UPackage>> Packages;

    bool Pin(const TSharedPtr<FJsonObject>& Row,FString& Error)
    {
        FString Path,Hash;
        if (!Fields(Row,{TEXT("path"),TEXT("sha256")},Error) || !Row->TryGetStringField(TEXT("path"),Path) || Path.IsEmpty() || FPaths::IsRelative(Path) ||
            !Row->TryGetStringField(TEXT("sha256"),Hash) || !Sha(Hash))
            return Fail(Error,TEXT("Every native-production input requires its absolute file path and exact lowercase SHA256."));
        const FString Full=FullPath(Path); FString Actual;
        if (Full.IsEmpty() || Pins.Contains(Full) || !FOGLocallyInstalledPackageProvider::HashFileSha256(Full,Actual,Error) || Actual!=Hash)
        { if (Error.IsEmpty()) Error=TEXT("Native-production input is duplicate, unavailable or changed from its source pin."); return false; }
        Pins.Add(Full,Hash); return true;
    }
    bool VerifyPins(FString& Error) const
    {
        for (const auto& Pair:Pins)
        {
            FString Hash; if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Pair.Key,Hash,Error) || Hash!=Pair.Value)
                return Fail(Error,TEXT("A source input changed during native definition production: ")+Pair.Key);
        }
        return true;
    }
    bool Reference(const FString& Path,FString& Error)
    {
        if (Path.IsEmpty()) return true;
        const FSoftObjectPath AssetPath(Path);
        if (!AssetPath.IsValid() || !AssetPath.GetSubPathString().IsEmpty() ||
            (!Path.StartsWith(TEXT("/Game/")) && !Path.StartsWith(TEXT("/Script/"))))
            return Fail(Error,TEXT("Native references must name exact installed assets or existing compiled native types: ")+Path);
        NativeReferences.Add(Path);
        if (Path.StartsWith(TEXT("/Script/")) || NewAssets.Contains(Path)) return true;
        FString Filename;
        if (!FPackageName::DoesPackageExist(AssetPath.GetLongPackageName(),&Filename,false))
            return Fail(Error,TEXT("Native definition references an absent source asset: ")+Path);
        const FString Full=FullPath(Filename); const auto* Expected=Pins.Find(Full); FString Actual;
        if (!Expected || !FOGLocallyInstalledPackageProvider::HashFileSha256(Full,Actual,Error) || *Expected!=Actual)
            return Fail(Error,TEXT("A native asset reference has no matching immutable input pin: ")+Path);
        return true;
    }
    bool Shape(FProperty* Property,const TSharedPtr<FJsonValue>& Value,FString& Error,bool MapKey=false)
    {
        if (!Property || !Value || Property->HasAnyPropertyFlags(CPF_Transient|CPF_Deprecated|CPF_InstancedReference))
            return Fail(Error,TEXT("A production property is transient, deprecated, instanced or unavailable."));
        if (auto* Object=CastField<FObjectPropertyBase>(Property))
        {
            if (Value->Type==EJson::Null) return true;
            FString Path;
            if (!Value->TryGetString(Path) || !Reference(Path,Error))
            { if (Error.IsEmpty()) Error=TEXT("Inline UObject construction is not a native definition source contract."); return false; }
            return true;
        }
        if (CastField<FInterfaceProperty>(Property) || CastField<FDelegateProperty>(Property) || CastField<FMulticastDelegateProperty>(Property))
            return Fail(Error,TEXT("Native definitions cannot import executable delegate or interface state."));
        if (auto* Array=CastField<FArrayProperty>(Property))
        {
            const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
            if (!Value->TryGetArray(Items)) return Fail(Error,TEXT("An authored native array must be a JSON array."));
            for (const auto& Item:*Items) if (!Shape(Array->Inner,Item,Error)) return false;
            return true;
        }
        if (auto* Set=CastField<FSetProperty>(Property))
        {
            const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
            if (!Value->TryGetArray(Items)) return Fail(Error,TEXT("An authored native set must be a JSON array."));
            for (const auto& Item:*Items) if (!Shape(Set->ElementProp,Item,Error)) return false;
            return true;
        }
        if (auto* Map=CastField<FMapProperty>(Property))
        {
            TSharedPtr<FJsonObject> Object; if (!ReadObject(Value,Object,Error)) return false;
            for (const auto& Pair:Object->Values)
                if (!Shape(Map->KeyProp,MakeShared<FJsonValueString>(Pair.Key),Error,true) || !Shape(Map->ValueProp,Pair.Value,Error)) return false;
            return true;
        }
        if (auto* Struct=CastField<FStructProperty>(Property))
        {
            // Text export is supported for engine value types such as Guid.
            // Object-bearing structures must use their explicit property object.
            if (Value->Type==EJson::String)
            {
                if (Struct->Struct==FOGContentId::StaticStruct() || Struct->Struct==FOGEntityId::StaticStruct()) return true;
                const TSet<FName> ScalarTypes={TEXT("Guid"),TEXT("Vector"),TEXT("Vector2D"),TEXT("Vector4"),TEXT("Quat"),
                    TEXT("Rotator"),TEXT("Transform"),TEXT("LinearColor"),TEXT("Color"),TEXT("IntPoint"),TEXT("IntVector")};
                return (Struct->Struct->GetOutermost()->GetName()==TEXT("/Script/CoreUObject") && ScalarTypes.Contains(Struct->Struct->GetFName())) ||
                    Fail(Error,TEXT("Source structures require explicit properties; text import is limited to known native value types."));
            }
            TSharedPtr<FJsonObject> Object; return ReadObject(Value,Object,Error) && Properties(Struct->Struct,Object,false,Error);
        }
        UEnum* Enum=nullptr;
        if (auto* Enumeration=CastField<FEnumProperty>(Property)) Enum=Enumeration->GetEnum();
        else if (auto* Byte=CastField<FByteProperty>(Property)) Enum=Byte->Enum;
        if (Enum)
        {
            FString Name;
            if (!Value->TryGetString(Name))
                return Fail(Error,TEXT("Native enums require an existing exact enumerator name: ")+Property->GetName());
            const int64 Raw=Enum->GetValueByNameString(Name);
            if (!Enum->IsValidEnumValue(Raw) ||
                (!Name.Equals(Enum->GetNameStringByValue(Raw),ESearchCase::CaseSensitive) &&
                 (MapKey || !Name.Equals(Enum->GetNameByValue(Raw).ToString(),ESearchCase::CaseSensitive))))
                return Fail(Error,TEXT("Native enums require an existing exact enumerator name: ")+Property->GetName());
            return true;
        }
        if (auto* Numeric=CastField<FNumericProperty>(Property))
        {
            // JSON numbers have double precision. Exact 64-bit integers are
            // imported separately from canonical decimal strings below.
            if (CastField<FInt64Property>(Property) || CastField<FUInt64Property>(Property))
                return Value->Type==EJson::String || Fail(Error,TEXT("64-bit native integers require exact decimal strings."));
            double Number=0;
            FString KeyText;
            const bool Parsed=MapKey && Value->TryGetString(KeyText)?LexTryParseString(Number,*KeyText):
                (Value->Type==EJson::Number && Value->TryGetNumber(Number));
            if (!Parsed || !FMath::IsFinite(Number))
                return Fail(Error,TEXT("Native numeric properties require finite JSON numbers: ")+Property->GetName());
            if (Numeric->IsInteger())
            {
                double Minimum=MIN_int32,Maximum=MAX_int32;
                if (CastField<FByteProperty>(Property)) { Minimum=0; Maximum=MAX_uint8; }
                else if (CastField<FInt8Property>(Property)) { Minimum=MIN_int8; Maximum=MAX_int8; }
                else if (CastField<FInt16Property>(Property)) { Minimum=MIN_int16; Maximum=MAX_int16; }
                else if (CastField<FUInt16Property>(Property)) { Minimum=0; Maximum=MAX_uint16; }
                else if (CastField<FUInt32Property>(Property)) { Minimum=0; Maximum=MAX_uint32; }
                if (Number<Minimum || Number>Maximum || Number!=FMath::FloorToDouble(Number))
                    return Fail(Error,TEXT("A native integer is fractional or outside its exact storage range."));
                if (MapKey && KeyText!=LexToString(static_cast<int64>(Number)))
                    return Fail(Error,TEXT("Integer map keys require canonical decimal names without aliases."));
            }
            else if (CastField<FFloatProperty>(Property) && FMath::Abs(Number)>MAX_flt)
                return Fail(Error,TEXT("A native float would overflow its actual storage range."));
            else if (MapKey)
            {
                const double Projected=CastField<FFloatProperty>(Property)?static_cast<float>(Number):Number;
                if (!KeyText.Equals(LexToString(Projected==0.?0.:Projected),ESearchCase::CaseSensitive))
                    return Fail(Error,TEXT("Floating-point map keys require their unique native representation."));
            }
            return true;
        }
        if (CastField<FBoolProperty>(Property) && Value->Type!=EJson::Boolean)
            return Fail(Error,TEXT("Native boolean properties require JSON booleans."));
        return true;
    }
    bool Properties(const UStruct* Type,const TSharedPtr<FJsonObject>& Values,bool Top,FString& Error)
    {
        for (const auto& Pair:Values->Values)
        {
            auto* Property=FindFProperty<FProperty>(Type,FName(*Pair.Key));
            if (!Property || !Property->GetName().Equals(Pair.Key,ESearchCase::CaseSensitive) ||
                (Top && !Property->HasAnyPropertyFlags(CPF_Edit)) ||
                !Shape(Property,Pair.Value,Error))
            { if (Error.IsEmpty()) Error=TEXT("Unknown, differently cased or non-authorable native property: ")+Pair.Key; return false; }
        }
        return true;
    }
    bool Import(UDataAsset& Asset,const TSharedPtr<FJsonObject>& Values,FString& Error)
    {
        if (!Properties(Asset.GetClass(),Values,true,Error)) return false;
        FString ImportError;
        FJsonObjectConverter::CustomImportCallback Callback=FJsonObjectConverter::CustomImportCallback::CreateLambda(
            [&](const TSharedPtr<FJsonValue>& Json,FProperty* Property,void* Value)
            {
                if (auto* Struct=CastField<FStructProperty>(Property);Struct && Json->Type==EJson::String)
                {
                    const FString Text=Json->AsString();
                    if (Struct->Struct==FOGContentId::StaticStruct())
                    {
                        const FOGContentId Id(Text);
                        if (!Text.IsEmpty() && !Id.IsValid()) ImportError=TEXT("Invalid stable native content identity.");
                        else *static_cast<FOGContentId*>(Value)=Id;
                        return true;
                    }
                    if (Struct->Struct==FOGEntityId::StaticStruct())
                    {
                        FGuid Id;
                        if (!Text.IsEmpty() && (!FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Id) || !Id.IsValid()))
                            ImportError=TEXT("Invalid explicit native entity identity.");
                        else *static_cast<FOGEntityId*>(Value)=FOGEntityId(Id);
                        return true;
                    }
                }
                if (auto* Number=CastField<FNumericProperty>(Property);Number && (CastField<FInt64Property>(Property) || CastField<FUInt64Property>(Property)))
                {
                    FString Text;
                    if (!Json->TryGetString(Text)) { ImportError=TEXT("64-bit native integers require exact decimal strings: ")+Property->GetName(); return true; }
                    if (CastField<FUInt64Property>(Property))
                    {
                        uint64 Parsed=0;
                        if (!LexTryParseString(Parsed,*Text) || Text!=LexToString(Parsed)) ImportError=TEXT("Invalid exact unsigned native integer.");
                        else Number->SetIntPropertyValue(Value,Parsed);
                    }
                    else
                    {
                        int64 Parsed=0;
                        if (!LexTryParseString(Parsed,*Text) || Text!=LexToString(Parsed)) ImportError=TEXT("Invalid exact signed native integer.");
                        else Number->SetIntPropertyValue(Value,static_cast<uint64>(Parsed));
                    }
                    return true;
                }
                auto* Object=CastField<FObjectPropertyBase>(Property); if (!Object) return false;
                FString Path; if (Json->Type!=EJson::Null && !Json->TryGetString(Path))
                { ImportError=TEXT("Native object source is not an explicit asset path."); return true; }
                UObject* Resolved=Path.IsEmpty()?nullptr:FSoftObjectPath(Path).TryLoad();
                if (!Path.IsEmpty() && (!Resolved || !Resolved->GetPathName().Equals(Path,ESearchCase::CaseSensitive) ||
                    !Resolved->IsA(Object->PropertyClass) ||
                    (!NewAssets.Contains(Path) && Resolved->GetOutermost()->IsDirty())))
                { ImportError=TEXT("Native reference has the wrong type, unresolved bytes or unsaved editor state: ")+Path; return true; }
                if (auto* Class=CastField<FClassProperty>(Property))
                {
                    auto* Selected=Cast<UClass>(Resolved);
                    if (Selected && !Selected->IsChildOf(Class->MetaClass))
                    { ImportError=TEXT("Native class source does not satisfy its required base class."); return true; }
                }
                if (auto* Class=CastField<FSoftClassProperty>(Property))
                {
                    auto* Selected=Cast<UClass>(Resolved);
                    if (Selected && !Selected->IsChildOf(Class->MetaClass))
                    { ImportError=TEXT("Native soft-class source does not satisfy its required base class."); return true; }
                }
                if (auto* Soft=CastField<FSoftObjectProperty>(Property)) Soft->SetPropertyValue(Value,FSoftObjectPtr(FSoftObjectPath(Path)));
                else Object->SetObjectPropertyValue(Value,Resolved);
                return true;
            });
        FText Reason;
        if (!FJsonObjectConverter::JsonObjectToUStruct(Values.ToSharedRef(),Asset.GetClass(),&Asset,0,CPF_Transient|CPF_Deprecated,false,&Reason,&Callback) || !ImportError.IsEmpty())
            return Fail(Error,!ImportError.IsEmpty()?ImportError:Reason.ToString());
        return true;
    }
    UDataAsset* Allocate(UClass* Class,const FString& PackagePath,FString& Error)
    {
        const FString Name=FPackageName::GetShortName(PackagePath),ObjectPath=PackagePath+TEXT(".")+Name;
        if (!Class || !Class->IsChildOf(UDataAsset::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract|CLASS_Deprecated) ||
            !FPackageName::IsValidLongPackageName(PackagePath) || FindObject<UObject>(nullptr,*ObjectPath) ||
            FindObject<UPackage>(nullptr,*PackagePath) || FPackageName::DoesPackageExist(PackagePath))
        { Fail(Error,TEXT("Native production never replaces an existing source/output asset or constructs an unsupported class: ")+PackagePath); return nullptr; }
        UPackage* Package=CreatePackage(*PackagePath);
        auto* Asset=Package?NewObject<UDataAsset>(Package,Class,FName(*Name),RF_Public|RF_Standalone):nullptr;
        if (!Asset) { Fail(Error,TEXT("Could not allocate the native output definition.")); return nullptr; }
        Packages.Emplace(Package); Assets.Emplace(Asset); NewAssets.Add(ObjectPath); return Asset;
    }
};

// Production-only measurements. Identity, profiles, wardrobe privacy, semantic
// roles, offsets and expression bindings remain the authored definition's job.
bool MeasureAppearance(FCompiler& Compiler,UDataAsset& Asset,const TSharedPtr<FJsonObject>& Request,FString& Error)
{
    auto* Appearance=Cast<UOGCharacterAppearanceDefinition>(&Asset);
    if (!Appearance || !Request || !Fields(Request,{TEXT("source_segments"),TEXT("measure_mobile_detail")},Error))
        return Fail(Error,TEXT("Rig measurement requires a native appearance definition and exact options."));
    bool bMeasureDetail=false;
    if (Request->HasField(TEXT("measure_mobile_detail")) &&
        (!Request->HasTypedField<EJson::Boolean>(TEXT("measure_mobile_detail")) ||
         !Request->TryGetBoolField(TEXT("measure_mobile_detail"),bMeasureDetail)))
        return Fail(Error,TEXT("Mobile render measurement is an explicit Boolean option."));
    TSet<FString> SavedDependencies;
    for (auto& Wardrobe:Appearance->Wardrobes)
    {
        if (Wardrobe.ExpectedPartCount!=0 && Wardrobe.ExpectedPartCount!=Wardrobe.Parts.Num())
            return Fail(Error,TEXT("Measured wardrobe differs from the original part count."));
        Wardrobe.ExpectedPartCount=Wardrobe.Parts.Num();
        for (auto& Part:Wardrobe.Parts)
        {
            const FString MeshPath=Part.Mesh.ToSoftObjectPath().ToString();
            if (MeshPath.IsEmpty() || !Compiler.Reference(MeshPath,Error)) return false;
            auto* Mesh=Part.Mesh.LoadSynchronous();
            if (!Mesh || Mesh->GetPathName()!=MeshPath || Mesh->GetOutermost()->IsDirty() || !Mesh->GetSkeleton())
                return Fail(Error,TEXT("A measured part requires its actual clean skeletal mesh and Skeleton."));
            auto* Skeleton=Mesh->GetSkeleton();
            if (!Compiler.Reference(Skeleton->GetPathName(),Error) || Skeleton->GetOutermost()->IsDirty() ||
                (!Part.NativeSkeleton.IsNull() && Part.NativeSkeleton.ToSoftObjectPath().ToString()!=Skeleton->GetPathName()))
                return Fail(Error,TEXT("Measured Skeleton differs from its pinned source."));
            Part.NativeSkeleton=Skeleton;
            const auto& Rig=Mesh->GetRefSkeleton();
            const auto& Basis=Skeleton->GetReferenceSkeleton();
            const int32 Count=Rig.GetNum();
            if (Count<1 || Count!=Basis.GetNum() || Count!=Basis.GetRefBonePose().Num() || Count!=Rig.GetRefBonePose().Num() ||
                (!Part.ReferenceLocalTransforms.IsEmpty() && Part.ReferenceLocalTransforms.Num()!=Count))
                return Fail(Error,TEXT("Native mesh and Skeleton must retain the same complete rest pose."));
            TArray<FName> Names,Morphs;
            TArray<int32> Parents;
            for (int32 Index=0;Index<Count;++Index)
            {
                const auto& Rest=Rig.GetRefBonePose()[Index];
                if (Rig.GetBoneName(Index)!=Basis.GetBoneName(Index) || Rig.GetParentIndex(Index)!=Basis.GetParentIndex(Index) ||
                    !Rest.Equals(Basis.GetRefBonePose()[Index],0.0001f) ||
                    (!Part.ReferenceLocalTransforms.IsEmpty() && !Rest.Equals(Part.ReferenceLocalTransforms[Index],0.0001f)))
                    return Fail(Error,TEXT("Measured rig and rest transforms disagree with the source contract."));
                Names.Add(Rig.GetBoneName(Index)); Parents.Add(Rig.GetParentIndex(Index));
            }
            for (const UMorphTarget* Morph:Mesh->GetMorphTargets())
            {
                if (!Morph || !Mesh->FindMorphTarget(Morph->GetFName()))
                    return Fail(Error,TEXT("A measured morph is missing from its native part."));
                Morphs.Add(Morph->GetFName());
            }
            if ((!Part.BoneNames.IsEmpty() && Part.BoneNames!=Names) ||
                (!Part.BoneParentIndices.IsEmpty() && Part.BoneParentIndices!=Parents) ||
                (!Part.MorphTargets.IsEmpty() && Part.MorphTargets!=Morphs))
                return Fail(Error,TEXT("Measured bones or morphs conflict with supplied inventories."));
            Part.BoneNames=MoveTemp(Names); Part.BoneParentIndices=MoveTemp(Parents);
            Part.MorphTargets=MoveTemp(Morphs); Part.ReferenceLocalTransforms=Rig.GetRefBonePose();
            for (const auto& Child:Wardrobe.Parts)
                if (Child.ParentPartId==Part.PartId && !Child.ParentSocket.IsNone() &&
                    !OGNativeAttachment::Source(Mesh,Child.ParentSocket))
                    return Fail(Error,TEXT("A composed part requires a noncollapsed parent socket on a measured native bone."));
            if (Part.bRequireNativeCloth && Mesh->GetMeshClothingAssets().IsEmpty())
                return Fail(Error,TEXT("Production cloth consumer requires an actual imported native clothing asset."));
            for (const auto& Entry:Wardrobe.Equipment)
            {
                if (Entry.PartId!=Part.PartId) continue;
                const FString Path=Entry.Mesh.ToSoftObjectPath().ToString();
                if (Path.IsEmpty() || !Compiler.Reference(Path,Error)) return false;
                const auto* Art=Entry.Mesh.LoadSynchronous();
                if (!Art || Art->GetPathName()!=Path || Art->GetOutermost()->IsDirty() ||
                    !OGNativeAttachment::Source(Mesh,Entry.Socket))
                    return Fail(Error,TEXT("Worn accessories require the exact clean native mesh and an actual source socket or bone."));
                if (Entry.Suspension.bEnabled)
                {
                    const auto Surface=Entry.Suspension.PhysicalMaterial.ToSoftObjectPath();
                    if (!Surface.IsValid() || !Compiler.Reference(Surface.ToString(),Error)) return false;
                    const auto* Material=Entry.Suspension.PhysicalMaterial.LoadSynchronous();
                    if (!FOGNativeAccessoryDynamics::ValidSource(Entry,Art,Material) || Material->GetOutermost()->IsDirty())
                        return Fail(Error,TEXT("A suspended piece requires a clean physical material and imported simple collision shapes."));
                }
            }
            for (const auto& Pair:Part.MaterialOverrides)
            {
                const FString Path=Pair.Value.ToSoftObjectPath().ToString();
                if (!Compiler.Reference(Path,Error)) return false;
                const auto* Material=Pair.Value.LoadSynchronous(); int32 Slots=0;
                for (const auto& Slot:Mesh->GetMaterials()) if (Slot.MaterialSlotName==Pair.Key) ++Slots;
                if (!Material || Material->GetPathName()!=Path || Material->GetOutermost()->IsDirty() || Slots!=1)
                    return Fail(Error,TEXT("Production material binding requires one actual named slot and pinned clean material."));
                if (!FOGNativeCharacterSurface::ValidateMaterial(Part,Pair.Key,Material,Error)) return false;
            }
            if (bMeasureDetail || Part.PhoneDetail.HasBudget())
            {
                if (!FOGNativeCharacterDetail::MeasureImport(Part,*Mesh,Error)) return false;
                for (const auto* Resources:{&Part.ImportedDetail.Materials,&Part.ImportedDetail.Textures})
                    for (const auto& Resource:*Resources)
                    {
                        if (SavedDependencies.Contains(Resource)) continue;
                        if (Resource.StartsWith(TEXT("/Game/"),ESearchCase::CaseSensitive))
                        { if (!Compiler.Reference(Resource,Error)) return false; }
                        else if (!Resource.StartsWith(TEXT("/Engine/"),ESearchCase::CaseSensitive) ||
                            Resource.StartsWith(TEXT("/Engine/Transient")))
                            return Fail(Error,TEXT("A measured material or texture lacks immutable native provenance."));
                        SavedDependencies.Add(Resource);
                    }
            }
            if (!Part.PhysicsAsset.IsNull())
            {
                const FString Path=Part.PhysicsAsset.ToSoftObjectPath().ToString();
                if (!Compiler.Reference(Path,Error)) return false;
                const auto* Physics=Part.PhysicsAsset.LoadSynchronous();
                if (!Physics || Physics->GetPathName()!=Path || Physics->GetOutermost()->IsDirty() || Physics->SkeletalBodySetups.IsEmpty())
                    return Fail(Error,TEXT("Production physics binding requires its exact clean native body asset."));
                if (!FOGNativeArticulation::Validate(Part,Physics,Error)) return false;
                TSet<FName> Bodies;
                for (const auto& Setup:Physics->SkeletalBodySetups)
                {
                    if (!Setup || Bodies.Contains(Setup->BoneName) || Rig.FindBoneIndex(Setup->BoneName)==INDEX_NONE || Setup->AggGeom.GetElementCount()==0)
                        return Fail(Error,TEXT("Production physics body is missing an actual compatible native shape or joint."));
                    Bodies.Add(Setup->BoneName);
                }
            }
        }
    }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Request->HasField(TEXT("source_segments"))) return true;
    if (!Request->TryGetArrayField(TEXT("source_segments"),Rows) || !Rows)
        return Fail(Error,TEXT("Source segment measurements require explicit source rigs and joints."));
    for (const auto& Value:*Rows)
    {
        TSharedPtr<FJsonObject> Row;
        FString WardrobeName,Path,PartName;
        const TArray<TSharedPtr<FJsonValue>>* Joints=nullptr;
        if (!ReadObject(Value,Row,Error) || !Fields(Row,{TEXT("wardrobe"),TEXT("part"),TEXT("skeleton"),TEXT("joints")},Error) ||
            !Row->TryGetStringField(TEXT("wardrobe"),WardrobeName) || !Row->TryGetStringField(TEXT("skeleton"),Path) ||
            !Row->TryGetArrayField(TEXT("joints"),Joints) || !Joints || Joints->IsEmpty() || Path.IsEmpty() ||
            !Compiler.Reference(Path,Error)) return Fail(Error,TEXT("A proportional source needs a pinned Skeleton and exact joint list."));
        auto* Wardrobe=Appearance->Wardrobes.FindByPredicate([&](const auto& Item){return Item.WardrobeId.ToString()==WardrobeName;});
        const auto* Source=Cast<USkeleton>(FSoftObjectPath(Path).TryLoad());
        if (!Wardrobe || !Source || Source->GetPathName()!=Path || Source->GetOutermost()->IsDirty())
            return Fail(Error,TEXT("Missing exact wardrobe or original clean source Skeleton."));
        auto* Aliases=&Wardrobe->SourceBoneAliases; auto* Lengths=&Wardrobe->SourceSegmentLengths;
        if (Row->HasField(TEXT("part")))
        {
            if (!Row->TryGetStringField(TEXT("part"),PartName) || PartName.IsEmpty())
                return Fail(Error,TEXT("Part segment measurement requires an exact part id."));
            auto* Part=Wardrobe->Parts.FindByPredicate([&](const auto& P){return P.PartId.ToString()==PartName;});
            if (!Part || !Part->bUsePartSourceRig) return Fail(Error,TEXT("Part source rig must be explicitly authored before measurement."));
            Aliases=&Part->PartSourceBoneAliases; Lengths=&Part->PartSourceSegmentLengths;
        }
        const auto& Rig=Source->GetReferenceSkeleton();
        for (const auto& Joint:*Joints)
        {
            FString Name;
            if (!Joint || !Joint->TryGetString(Name) || Name.IsEmpty())
                return Fail(Error,TEXT("An explicit source joint name is required."));
            const FName Key(*Name);
            const int32 Index=Rig.FindBoneIndex(Key);
            if (!Aliases->Contains(Key) || Lengths->Contains(Key) ||
                Index==INDEX_NONE || Rig.GetParentIndex(Index)==INDEX_NONE || !Rig.GetRefBonePose().IsValidIndex(Index))
                return Fail(Error,TEXT("A source segment needs a unique mapped joint with an actual parent."));
            const double Length=Rig.GetRefBonePose()[Index].GetTranslation().Size();
            if (!FMath::IsFinite(Length) || Length<=SMALL_NUMBER)
                return Fail(Error,TEXT("The measured source joint has no valid rest length."));
            Lengths->Add(Key,Length);
        }
    }
    return true;
}
}
#endif

bool UOGNativeDefinitionCompiler::CompileCollection(const FString& PlanPath,const FString& ReceiptPath,FString& Error)
{
#if WITH_EDITOR
    Error.Reset();
    if (!IsInGameThread() || !IsRunningCommandlet() || FPaths::IsRelative(PlanPath) || FPaths::IsRelative(ReceiptPath) ||
        IFileManager::Get().FileExists(*ReceiptPath))
        return Fail(Error,TEXT("Definition production requires a fresh explicit editor worker, absolute paths and an unused receipt path."));
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return Fail(Error,TEXT("The native definition-library contract is unavailable."));
    FString Text,Schema,Root,PackageId,BundleId,BundleName; TSharedPtr<FJsonObject> Plan; FCompiler Compiler;
    if (!ReadPlan(PlanPath,Text,Compiler.PlanHash,Plan,Error)) return false;
    if (!Fields(Plan,{TEXT("schema"),TEXT("output_root"),TEXT("package_id"),TEXT("bundle_id"),TEXT("bundle_name"),
        TEXT("version"),TEXT("sources"),TEXT("definitions"),TEXT("external_bundles"),TEXT("catalogs")},Error)) return false;
    int32 Version=0;
    if (!Plan->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native-definitions/1") ||
        !Plan->TryGetStringField(TEXT("output_root"),Root) || !Root.StartsWith(TEXT("/Game/NoWorld/Packages/")) ||
        Root.EndsWith(TEXT("/")) || !FPackageName::IsValidLongPackageName(Root) ||
        !Plan->TryGetStringField(TEXT("package_id"),PackageId) || !FOGContentId(PackageId).IsValid() ||
        !Plan->TryGetStringField(TEXT("bundle_id"),BundleId) || !FOGContentId(BundleId).IsValid() ||
        !Plan->TryGetStringField(TEXT("bundle_name"),BundleName) || BundleName.IsEmpty() || BundleName.Contains(TEXT("/")) || BundleName.Contains(TEXT(".")) ||
        !ExactVersion(Plan,TEXT("version"),Version))
        return Fail(Error,TEXT("Definition production needs its exact schema, isolated optional-package output root and stable package/bundle revision."));
    const TArray<TSharedPtr<FJsonValue>> *Sources=nullptr,*Rows=nullptr,*External=nullptr,*Catalogs=nullptr;
    if (!Plan->TryGetArrayField(TEXT("sources"),Sources) || Sources->IsEmpty() || !Plan->TryGetArrayField(TEXT("definitions"),Rows))
        return Fail(Error,TEXT("Native production requires immutable original/native inputs and an explicit definition list."));
    for (const auto& Value:*Sources) { TSharedPtr<FJsonObject> Row; if (!ReadObject(Value,Row,Error) || !Compiler.Pin(Row,Error)) return false; }
    TArray<FOGDefinitionProductionBundle> Collection; TArray<FOGDefinitionBundleDependency> Dependencies; TArray<FOGContentId> Owners;
    if (Plan->TryGetArrayField(TEXT("external_bundles"),External)) for (const auto& Value:*External)
    {
        TSharedPtr<FJsonObject> Row; FString Path,Owner; int32 ExpectedVersion=0;
        if (!ReadObject(Value,Row,Error) || !Fields(Row,{TEXT("asset"),TEXT("package_id"),TEXT("version"),TEXT("dependencies")},Error) ||
            !Row->TryGetStringField(TEXT("asset"),Path) || !Row->TryGetStringField(TEXT("package_id"),Owner) ||
            (!Owner.IsEmpty() && !FOGContentId(Owner).IsValid()) || !ExactVersion(Row,TEXT("version"),ExpectedVersion) || !Compiler.Reference(Path,Error)) return false;
        auto* Bundle=Cast<UOGDefinitionBundle>(FSoftObjectPath(Path).TryLoad());
        if (!Bundle || !Bundle->GetPathName().Equals(Path,ESearchCase::CaseSensitive) ||
            Bundle->Version!=ExpectedVersion || Bundle->GetOutermost()->IsDirty())
            return Fail(Error,TEXT("An external native bundle has no matching clean source revision."));
        Compiler.ExternalSources.Emplace(Bundle);
        for (const auto& Entry:Bundle->Assets)
        {
            const FString DefinitionPath=Entry.Asset.ToSoftObjectPath().ToString();
            if (DefinitionPath.IsEmpty() || !Compiler.Reference(DefinitionPath,Error)) return false;
            auto* Definition=Entry.Asset.LoadSynchronous();
            if (!Definition || !Definition->GetPathName().Equals(DefinitionPath,ESearchCase::CaseSensitive) ||
                Definition->GetOutermost()->IsDirty())
                return Fail(Error,TEXT("An external bundle member has no clean, pinned native source asset."));
            Compiler.ExternalSources.Emplace(Definition);
        }
        FOGDefinitionProductionBundle Source; Source.Bundle=Bundle; Source.PackageOwner=FOGContentId(Owner);
        const TArray<TSharedPtr<FJsonValue>>* Allowed=nullptr;
        if (Row->TryGetArrayField(TEXT("dependencies"),Allowed)) for (const auto& Item:*Allowed)
        { FString Id; if (!Item || !Item->TryGetString(Id) || !FOGContentId(Id).IsValid()) return Fail(Error,TEXT("External production dependencies require exact package IDs.")); Source.AllowedPackageOwners.AddUnique(FOGContentId(Id)); }
        Collection.Add(MoveTemp(Source)); if (!Owner.IsEmpty()) Owners.AddUnique(FOGContentId(Owner));
        FOGDefinitionBundleDependency Dependency; Dependency.BundleId=Bundle->BundleId; Dependency.MinimumVersion=ExpectedVersion; Dependencies.Add(Dependency);
    }
    auto* Bundle=Cast<UOGDefinitionBundle>(Compiler.Allocate(UOGDefinitionBundle::StaticClass(),Root/BundleName,Error));
    if (!Bundle) return false;
    Bundle->BundleId=FOGContentId(BundleId); Bundle->Version=Version; Bundle->Dependencies=Dependencies;
    TArray<TSharedPtr<FJsonObject>> Properties; TArray<UDataAsset*> Definitions;
    for (const auto& Value:*Rows)
    {
        TSharedPtr<FJsonObject> Row; const TSharedPtr<FJsonObject>* Values=nullptr; FString Name,ClassPath,System,Id; int32 AssetVersion=0;
        if (!ReadObject(Value,Row,Error) || !Fields(Row,{TEXT("asset_name"),TEXT("native_class"),TEXT("system"),TEXT("definition_id"),TEXT("version"),TEXT("properties"),TEXT("dependencies"),TEXT("measure_appearance")},Error) ||
            !Row->TryGetStringField(TEXT("asset_name"),Name) || Name.IsEmpty() || Name.Contains(TEXT("/")) || Name.Contains(TEXT(".")) ||
            !Row->TryGetStringField(TEXT("native_class"),ClassPath) || !ClassPath.StartsWith(TEXT("/Script/OfflineGame.")) ||
            !Row->TryGetStringField(TEXT("system"),System) || System.IsEmpty() || !Row->TryGetStringField(TEXT("definition_id"),Id) || !FOGContentId(Id).IsValid() ||
            !ExactVersion(Row,TEXT("version"),AssetVersion) || !Row->TryGetObjectField(TEXT("properties"),Values))
            return Fail(Error,TEXT("A native definition requires its existing compiled class, stable key, version and explicit authored properties."));
        auto* Class=FindObject<UClass>(nullptr,*ClassPath); auto* Asset=Compiler.Allocate(Class,Root/Name,Error); if (!Asset) return false;
        if (auto* Reusable=Cast<UOGReusableDefinition>(Asset)) { Reusable->System=FName(*System); Reusable->DefinitionId=FOGContentId(Id); }
        Definitions.Add(Asset); Properties.Add(*Values);
        FOGDefinitionAssetEntry Entry; Entry.System=FName(*System); Entry.Id=FOGContentId(Id); Entry.Version=AssetVersion; Entry.Asset=Asset;
        const TArray<TSharedPtr<FJsonValue>>* Required=nullptr;
        if (Row->TryGetArrayField(TEXT("dependencies"),Required)) for (const auto& ValueRef:*Required)
        {
            TSharedPtr<FJsonObject> Ref; FString RefSystem,RefId; int32 Minimum=0;
            if (!ReadObject(ValueRef,Ref,Error) || !Fields(Ref,{TEXT("system"),TEXT("definition_id"),TEXT("minimum_version")},Error) ||
                !Ref->TryGetStringField(TEXT("system"),RefSystem) || RefSystem.IsEmpty() || !Ref->TryGetStringField(TEXT("definition_id"),RefId) ||
                !FOGContentId(RefId).IsValid() || !ExactVersion(Ref,TEXT("minimum_version"),Minimum)) return false;
            FOGDefinitionReference Dependency; Dependency.System=FName(*RefSystem); Dependency.Id=FOGContentId(RefId); Dependency.MinimumVersion=Minimum;
            Entry.Dependencies.Add(Dependency);
        }
        Bundle->Assets.Add(Entry);
    }
    for (int32 I=0;I<Definitions.Num();++I)
    {
        if (!Compiler.Import(*Definitions[I],Properties[I],Error)) return false;
        if (const auto* Discourse=Cast<UOGNarrativePresentationDefinition>(Definitions[I]))
        {
            for (const auto& Cue:Discourse->Cues) if (Cue.NeedsWaveform())
            {
                USoundBase* Recording=Cue.Voice.Sound.Get();
                if (!Recording) Recording=Cue.Voice.SoftSound.LoadSynchronous();
                const auto* Wave=Cast<USoundWave>(Recording);
                if (!Cue.ValidateTimedWave(Wave,Error)) return false;
                if (Wave->GetOutermost()->IsDirty() || !Compiler.Reference(Wave->GetPathName(),Error))
                    return Fail(Error,TEXT("Voice timing requires a clean recording in the admitted source inventory."));
            }
        }
        const auto Row=(*Rows)[I]->AsObject();
        if (const auto* Appearance=Cast<UOGCharacterAppearanceDefinition>(Definitions[I]))
            for (const auto& Wardrobe:Appearance->Wardrobes) for (const auto& Part:Wardrobe.Parts)
            {
                const auto& Imported=Part.ImportedDetail;
                if (!Imported.Levels.IsEmpty() || !Imported.Materials.IsEmpty() || !Imported.Textures.IsEmpty() ||
                    !Imported.BoundsOriginCm.IsZero() || !Imported.BoundsExtentCm.IsZero() ||
                    Imported.LargestTexture2DSide!=0 || Imported.UniqueTexture2DTexels!=0)
                    return Fail(Error,TEXT("Native render evidence must be measured, not supplied by an author."));
                if (Part.PhoneDetail.HasBudget() && !Row->HasField(TEXT("measure_appearance")))
                    return Fail(Error,TEXT("A phone detail budget requires native appearance measurement."));
            }
        if (Row->HasField(TEXT("measure_appearance")))
        {
            const TSharedPtr<FJsonObject>* Request=nullptr;
            if (!Row->TryGetObjectField(TEXT("measure_appearance"),Request) || !Request)
                return Fail(Error,TEXT("Expected explicit native appearance measurement options."));
            if (!MeasureAppearance(Compiler,*Definitions[I],*Request,Error)) return false;
        }
    }
    if (Plan->TryGetArrayField(TEXT("catalogs"),Catalogs)) for (const auto& Value:*Catalogs)
    {
        TSharedPtr<FJsonObject> Row; FString System,Json;
        if (!ReadObject(Value,Row,Error) || !Fields(Row,{TEXT("system"),TEXT("json")},Error) || !Row->TryGetStringField(TEXT("system"),System) || System.IsEmpty() ||
            !Row->TryGetStringField(TEXT("json"),Json) || !UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error)) return false;
        FOGDefinitionCatalogFragment Fragment; Fragment.System=FName(*System); Fragment.Json=Json; Bundle->Catalogs.Add(Fragment);
    }
    if (Bundle->Assets.IsEmpty() && Bundle->Catalogs.IsEmpty()) return Fail(Error,TEXT("An empty native production collection has no executable consumer."));
    FOGDefinitionProductionBundle Current; Current.Bundle=Bundle; Current.PackageOwner=FOGContentId(PackageId); Current.AllowedPackageOwners=Owners; Collection.Add(Current);
    TMap<FString,FString> Provenance; TMap<FString,TArray<FOGDefinitionReference>> RequiredReferences,ObservedReferences;
    if (!Library->ValidateProductionBundles(Collection,Provenance,Error,&RequiredReferences,&ObservedReferences) || !Compiler.VerifyPins(Error)) return false;
    // Morph timing is expressed on the same source clock as the cooked body.
    // Validate the actual clip before saving any package in this collection.
    for (const auto* Definition:Definitions)
    if (const auto* Motion=Cast<UOGSharedMotionLibrary>(Definition))
    for (const auto& Entry:Motion->Motions)
    {
        if (Entry.MorphTracks.IsEmpty()) continue;
        const auto* Sequence=Entry.NativeSequence.LoadSynchronous();
        if (!Sequence || !FMath::IsFinite(Sequence->GetPlayLength()) || Sequence->GetPlayLength()<=0.f)
            return Fail(Error,TEXT("A native morph route requires a resolved source sequence with positive duration."));
        for (const auto& Track:Entry.MorphTracks)
            if (Track.Keys.IsEmpty() || Track.Keys.Last().TimeSeconds>Sequence->GetPlayLength()+KINDA_SMALL_NUMBER)
                return Fail(Error,TEXT("A native morph track exceeds the exact source sequence duration."));
    }
    auto Receipt=MakeShared<FJsonObject>(); Receipt->SetStringField(TEXT("schema"),TEXT("noworld.native-definitions-receipt/1"));
    Receipt->SetStringField(TEXT("plan_sha256"),Compiler.PlanHash); Receipt->SetStringField(TEXT("engine"),FEngineVersion::Current().ToString());
    Receipt->SetStringField(TEXT("package_id"),PackageId); Receipt->SetNumberField(TEXT("version"),Version); Receipt->SetStringField(TEXT("bundle_asset"),Bundle->GetPathName());
    Receipt->SetArrayField(TEXT("sources"),*Sources); TArray<TSharedPtr<FJsonValue>> Outputs; TMap<FString,FString> ProducedPins;
    // Definitions precede their root bundle. No output overwrites a previous
    // revision; incomplete attempts remain unreceipted and are never cook inputs.
    TArray<UDataAsset*> Saving=Definitions; Saving.Add(Bundle);
    for (auto* Asset:Saving)
    {
        const FString Filename=FPackageName::LongPackageNameToFilename(Asset->GetOutermost()->GetName(),FPackageName::GetAssetPackageExtension());
        if (IFileManager::Get().FileExists(*Filename)) return Fail(Error,TEXT("A native output path appeared during production; replacement is refused."));
        IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename),true);
        FSavePackageArgs Arguments; Arguments.TopLevelFlags=RF_Public|RF_Standalone; Arguments.SaveFlags=SAVE_None;
        if (!UPackage::SavePackage(Asset->GetOutermost(),Asset,*Filename,Arguments)) return Fail(Error,TEXT("Native definition package could not be saved: ")+Filename);
        FString Hash; if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Filename,Hash,Error)) return false;
        FAssetRegistryModule::AssetCreated(Asset); auto Output=MakeShared<FJsonObject>();
        Output->SetStringField(TEXT("asset"),Asset->GetPathName()); Output->SetStringField(TEXT("path"),FullPath(Filename));
        Output->SetStringField(TEXT("sha256"),Hash); Output->SetStringField(TEXT("bytes"),LexToString(IFileManager::Get().FileSize(*Filename)));
        Outputs.Add(MakeShared<FJsonValueObject>(Output));
        ProducedPins.Add(FullPath(Filename),Hash);
    }
    if (!Compiler.VerifyPins(Error)) return false;
    FString FinalPlanHash;
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(PlanPath,FinalPlanHash,Error) || FinalPlanHash!=Compiler.PlanHash)
        return Fail(Error,TEXT("The original native production plan changed before publication."));
    Receipt->SetArrayField(TEXT("outputs"),Outputs); auto DefinitionSources=MakeShared<FJsonObject>();
    for (const auto& Pair:Provenance) DefinitionSources->SetStringField(Pair.Key,Pair.Value);
    Receipt->SetObjectField(TEXT("definition_sources"),DefinitionSources);
    TArray<FString> Native=Compiler.NativeReferences.Array(); Native.Sort(); TArray<TSharedPtr<FJsonValue>> NativeRows;
    for (const auto& Path:Native) NativeRows.Add(MakeShared<FJsonValueString>(Path)); Receipt->SetArrayField(TEXT("native_references"),NativeRows);
    const auto Descriptor=OGExportProducedBundle(*Bundle,RequiredReferences,ObservedReferences,Native);
    if (!Descriptor) return Fail(Error,TEXT("The native collection could not export its exact produced definition descriptors."));
    TArray<TSharedPtr<FJsonValue>> BaseDescriptorRows;
    for (const auto& External:Collection)
    {
        if (External.PackageOwner.IsValid()) continue;
        const auto BaseDescriptor=OGExportProducedBundle(*External.Bundle,RequiredReferences,ObservedReferences,{});
        if (!BaseDescriptor) return Fail(Error,TEXT("A validated base bundle has no exact native definition descriptor."));
        BaseDescriptorRows.Append(BaseDescriptor->GetArrayField(TEXT("bundles")));
    }
    Descriptor->SetArrayField(TEXT("base_bundles"),BaseDescriptorRows);
    Receipt->SetObjectField(TEXT("definition_descriptors"),Descriptor);
    // Export actual saved native packages through the real source registry.
    // The later Android cooked registry remains independently mandatory.
    TArray<FString> NativeFiles; const FString NativeRoot=FPackageName::LongPackageNameToFilename(Root);
    IFileManager::Get().FindFilesRecursive(NativeFiles,*NativeRoot,TEXT("*.uasset"),true,false,true);
    IFileManager::Get().FindFilesRecursive(NativeFiles,*NativeRoot,TEXT("*.umap"),true,false,false);
    NativeFiles.Sort(); TMap<FString,FString> SourcePackagePins;
    for (auto& Filename:NativeFiles)
    {
        Filename=FullPath(Filename); FString Hash;
        const FString* Expected=ProducedPins.Find(Filename); if (!Expected) Expected=Compiler.Pins.Find(Filename);
        if (!Expected || !FOGLocallyInstalledPackageProvider::HashFileSha256(Filename,Hash,Error) || Hash!=*Expected)
            return Fail(Error,TEXT("An owning native source root contains an unpinned or changed package: ")+Filename);
        SourcePackagePins.Add(Filename,Hash);
    }
    TArray<FString> SidecarFiles;
    const TCHAR* SidecarPatterns[]={TEXT("*.uexp"),TEXT("*.ubulk"),TEXT("*.uptnl")};
    for (const TCHAR* Pattern:SidecarPatterns)
        IFileManager::Get().FindFilesRecursive(SidecarFiles,*NativeRoot,Pattern,true,false,false);
    SidecarFiles.Sort(); TArray<TSharedPtr<FJsonValue>> SourceSidecars;
    for (const auto& File:SidecarFiles)
    {
        const FString Filename=FullPath(File); FString Stem=FPaths::GetBaseFilename(Filename,false);
        if (Filename.EndsWith(TEXT(".m.ubulk"),ESearchCase::CaseSensitive)) Stem.LeftChopInline(2);
        const FString* Expected=Compiler.Pins.Find(Filename); FString Actual;
        if ((!SourcePackagePins.Contains(Stem+TEXT(".uasset")) && !SourcePackagePins.Contains(Stem+TEXT(".umap"))) ||
            !Expected || !FOGLocallyInstalledPackageProvider::HashFileSha256(Filename,Actual,Error) || Actual!=*Expected)
            return Fail(Error,TEXT("A native sidecar has no pinned owning package source: ")+Filename);
        auto Input=MakeShared<FJsonObject>(); Input->SetStringField(TEXT("path"),Filename); Input->SetStringField(TEXT("sha256"),Actual);
        SourceSidecars.Add(MakeShared<FJsonValueObject>(Input));
    }
    auto& Registry=FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    Registry.ScanFilesSynchronous(NativeFiles,true);
    auto Graph=MakeShared<FJsonObject>(); auto ExternalImports=MakeShared<FJsonObject>();
    auto EditorOnlyImports=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> SourcePackages;
    TSet<FName> PackageNames;
    for (const auto& Filename:NativeFiles)
    {
        FString Package;
        if (!FPackageName::TryConvertFilenameToLongPackageName(Filename,Package) || !Package.StartsWith(Root+TEXT("/")))
            return Fail(Error,TEXT("A native source package escaped its actual owning root."));
        const FName PackageName(*Package);
        if (PackageNames.Contains(PackageName)) return Fail(Error,TEXT("Multiple source files share one native logical package: ")+Package);
        PackageNames.Add(PackageName);
        TArray<FAssetData> Assets; TArray<FAssetDependency> References;
        if (!Registry.GetAssetsByPackageName(PackageName,Assets,true,false) || Assets.IsEmpty() ||
            !Registry.GetDependencies(FAssetIdentifier(PackageName),References,
                UE::AssetRegistry::EDependencyCategory::Package,UE::AssetRegistry::FDependencyQuery()))
            return Fail(Error,TEXT("The actual saved native package has no source registry dependency evidence: ")+Package);
        TArray<FString> Internal,Outside,EditorOnly;
        for (const auto& Reference:References)
        {
            const auto Dependency=Reference.AssetId.PackageName;
            if (!Reference.AssetId.IsPackage() || Dependency.IsNone())
                return Fail(Error,TEXT("The native package registry returned an unresolved package edge."));
            const FString Path=Dependency.ToString();
            if (Path==Package) continue;
            if (!(static_cast<uint8>(Reference.Properties) & static_cast<uint8>(UE::AssetRegistry::EDependencyProperty::Game)))
            { EditorOnly.AddUnique(Path); continue; }
            (Path.StartsWith(TEXT("/Game/"))?Internal:Outside).AddUnique(Path);
        }
        Internal.Sort(); Outside.Sort(); EditorOnly.Sort(); TArray<TSharedPtr<FJsonValue>> Edges,Imports,BuildImports;
        for (const auto& Path:Internal) Edges.Add(MakeShared<FJsonValueString>(Path));
        for (const auto& Path:Outside) Imports.Add(MakeShared<FJsonValueString>(Path));
        for (const auto& Path:EditorOnly) BuildImports.Add(MakeShared<FJsonValueString>(Path));
        Graph->SetArrayField(Package,Edges); ExternalImports->SetArrayField(Package,Imports);
        EditorOnlyImports->SetArrayField(Package,BuildImports);
        FString Actual;
        if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Filename,Actual,Error) || Actual!=SourcePackagePins.FindChecked(Filename))
            return Fail(Error,TEXT("Native source package changed while its registry evidence was exported."));
        auto Input=MakeShared<FJsonObject>(); Input->SetStringField(TEXT("path"),Filename); Input->SetStringField(TEXT("sha256"),Actual);
        SourcePackages.Add(MakeShared<FJsonValueObject>(Input));
    }
    Receipt->SetObjectField(TEXT("source_asset_graph"),Graph);
    Receipt->SetObjectField(TEXT("source_imports_outside_game"),ExternalImports);
    Receipt->SetObjectField(TEXT("source_editor_only_imports"),EditorOnlyImports);
    Receipt->SetArrayField(TEXT("source_package_inputs"),SourcePackages);
    Receipt->SetArrayField(TEXT("source_native_sidecar_inputs"),SourceSidecars);
    if (!Compiler.VerifyPins(Error) || !FOGLocallyInstalledPackageProvider::HashFileSha256(PlanPath,FinalPlanHash,Error) ||
        FinalPlanHash!=Compiler.PlanHash)
        return Fail(Error,TEXT("Original source inputs changed before the completed native evidence could be published."));
    FString Json; FJsonSerializer::Serialize(Receipt.ToSharedRef(),TJsonWriterFactory<>::Create(&Json));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(ReceiptPath),true);
    const FString TemporaryReceipt=ReceiptPath+TEXT(".pending.")+FGuid::NewGuid().ToString(EGuidFormats::Digits);
    TUniquePtr<FArchive> Writer(IFileManager::Get().CreateFileWriter(*TemporaryReceipt,FILEWRITE_NoReplaceExisting));
    if (!Writer) return Fail(Error,TEXT("Cannot exclusively publish the completed native-production receipt."));
    FTCHARToUTF8 Utf8(*Json); Writer->Serialize(const_cast<ANSICHAR*>(Utf8.Get()),Utf8.Length()); Writer->Flush();
    const bool Flushed=!Writer->IsError(); const bool Closed=Writer->Close(); Writer.Reset();
    if (!Flushed || !Closed || !IFileManager::Get().Move(*ReceiptPath,*TemporaryReceipt,false,false,false,true))
        return Fail(Error,TEXT("Native output was produced but its complete receipt could not be published."));
    return true;
#else
    Error=TEXT("Native definition compilation is an editor production responsibility, not an installed-game operation."); return false;
#endif
}
