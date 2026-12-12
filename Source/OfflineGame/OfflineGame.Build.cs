using UnrealBuildTool;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

public class OfflineGame : ModuleRules
{
    public OfflineGame(ReadOnlyTargetRules Target) : base(Target)
    {
        // This 8 GB Android build workstation cannot compile Unreal's shared PCH
        // without paging into a full system drive. Leave normal developer builds
        // untouched; use truly single-file incremental compilation when requested.
        bool LowMemoryBuild = System.Environment.GetEnvironmentVariable("OG_LOW_MEMORY_BUILD") == "1";
        PCHUsage = LowMemoryBuild ? PCHUsageMode.NoPCHs : PCHUsageMode.UseExplicitOrSharedPCHs;
        if (LowMemoryBuild)
        {
            // Small incremental unity batches amortize header parsing without
            // a monolithic shared PCH or large all-module unity translation unit.
            bUseUnity = true;
            NumIncludedBytesPerUnityCPPOverride = 128 * 1024;
        }

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "PhysicsCore",
            "GameplayTags",
            "ProceduralMeshComponent"
        });

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "AIModule",
            "AndroidPermission",
            "ApplicationCore",
            "AssetRegistry",
            "EngineSettings",
            "InputCore",
            "Json",
            "JsonUtilities",
            "PakFile",
            "PlatformCrypto",
            "PlatformCryptoContext",
            "PlatformCryptoTypes",
            "SQLiteCore",
            "Slate",
            "SlateCore",
            "UMG"
        });

        // Delivery authority is built into the application, never read from a Pak or save.
        string DeliveryTrust = Path.GetFullPath(Path.Combine(ModuleDirectory, "../../Config/OptionalContent/DeliveryTrust.ed25519"));
        ExternalDependencies.Add(DeliveryTrust);
        var DeliveryKeys = new System.Collections.Generic.HashSet<string>(System.StringComparer.Ordinal);
        foreach (string Raw in File.ReadAllLines(DeliveryTrust))
        {
            string Key = Raw.Trim();
            if (Key.Length == 0 || Key.StartsWith("#", System.StringComparison.Ordinal)) continue;
            if (!System.Text.RegularExpressions.Regex.IsMatch(Key, "^[0-9a-f]{64}$") || !DeliveryKeys.Add(Key))
                throw new BuildException("Invalid or duplicate content-delivery public key.");
        }
        var OrderedDeliveryKeys = new System.Collections.Generic.List<string>(DeliveryKeys);
        OrderedDeliveryKeys.Sort(System.StringComparer.Ordinal);
        PrivateDefinitions.Add("OG_CONTENT_DELIVERY_TRUST_KEYS=\"" + string.Join(",", OrderedDeliveryKeys) + "\"");

        // Header is consumed directly from the exact pinned SDK. A gitlink alone
        // is not a materialized dependency, and an arbitrary ABI-compatible DLL
        // is not evidence that the required source was used.
        string AsterionSource = Path.GetFullPath(Path.Combine(ModuleDirectory, "../../ThirdParty/AsterionFiles"));
        string AsterionHeader = Path.Combine(AsterionSource, "native/include/asterion.h");
        if (!File.Exists(AsterionHeader))
            throw new BuildException("Materialize the pinned ThirdParty/AsterionFiles submodule before compiling NoWorld.");
        PrivateIncludePaths.Add(Path.GetDirectoryName(AsterionHeader));
        ExternalDependencies.Add(AsterionHeader);
        string AsterionPlatform = Target.Platform == UnrealTargetPlatform.Android ? "Android/arm64-v8a" : Target.Platform.ToString();
        string AsterionBinaryName = Target.Platform == UnrealTargetPlatform.Win64 ? "asterion_store.dll" : "libasterion_store.so";
        string AsterionBinary = Path.GetFullPath(Path.Combine(ModuleDirectory, "../../Binaries/ThirdParty/Asterion", AsterionPlatform, AsterionBinaryName));
        string AsterionReceipt = AsterionBinary + ".json";
        bool HasAsterion = File.Exists(AsterionBinary) && File.Exists(AsterionReceipt);
        if (File.Exists(AsterionBinary) != File.Exists(AsterionReceipt))
            throw new BuildException("Asterion native binary and its exact source/build receipt must be supplied together.");
        if (HasAsterion)
        {
            // An Android resource copy does not create a C++ link dependency.
            // Make rule caching observe actual staged binary and receipt changes.
            ExternalDependencies.Add(AsterionBinary);
            ExternalDependencies.Add(AsterionReceipt);
            using (JsonDocument Receipt = JsonDocument.Parse(File.ReadAllText(AsterionReceipt)))
            {
                JsonElement R = Receipt.RootElement;
                string ActualHash;
                using (SHA256 Hash = SHA256.Create())
                using (FileStream Binary = File.OpenRead(AsterionBinary))
                    ActualHash = System.BitConverter.ToString(Hash.ComputeHash(Binary)).Replace("-", "").ToLowerInvariant();
                if (R.GetProperty("schema").GetString() != "noworld.asterion-native-build.v1" ||
                    R.GetProperty("source_revision").GetString() != "1b1bc80aaef70f090361bf777487633ce5cd329c" ||
                    R.GetProperty("source_tree").GetString() != "957ac73d06690d3ccc4216603e45945fb3dd8559" ||
                    R.GetProperty("abi_version").GetInt32() != 1 ||
                    R.GetProperty("platform").GetString() != AsterionPlatform ||
                    R.GetProperty("sha256").GetString() != ActualHash)
                    throw new BuildException("Asterion native build receipt does not identify the pinned WP09 source, ABI, platform and actual bytes.");
                PrivateDefinitions.Add("OG_ASTERION_BINARY_SHA256=\"" + ActualHash + "\"");
            }
            if (Target.Platform == UnrealTargetPlatform.Android)
                AdditionalPropertiesForReceipt.Add("AndroidPlugin", Path.Combine(ModuleDirectory, "OfflineGame_Asterion_APL.xml"));
            else
                RuntimeDependencies.Add("$(TargetOutputDir)/" + AsterionBinaryName, AsterionBinary, StagedFileType.NonUFS);
        }
        PrivateDefinitions.Add("OG_ASTERION_BUNDLED=" + (HasAsterion ? "1" : "0"));

        RuntimeDependencies.Add(
            "$(ProjectDir)/Content/Data/FoundationClockPolicy.json",
            StagedFileType.UFS);

        RuntimeDependencies.Add(
            "$(ProjectDir)/Config/Foundation/CharacterVisualDiagnostic.json",
            StagedFileType.UFS);

        // Shared native animation definitions must be available offline in
        // packaged Win64 and Android builds, not only inside the Editor.
        RuntimeDependencies.Add(
            "$(ProjectDir)/Content/NoWorld/Animation/SharedMotionCatalog.json",
            StagedFileType.UFS);
        RuntimeDependencies.Add(
            "$(ProjectDir)/Content/NoWorld/Animation/LegacyInstalledMotionDerivatives.json",
            StagedFileType.UFS);

        // Shared source packets are ordinary offline UFS content, never per-character assets.
        string SharedMotionRoot = Path.GetFullPath(Path.Combine(ModuleDirectory,
            "../../Content/NoWorld/Animation/SharedSource"));
        if (Directory.Exists(SharedMotionRoot))
            foreach (string MotionFile in Directory.EnumerateFiles(SharedMotionRoot, "*", SearchOption.AllDirectories))
                RuntimeDependencies.Add(MotionFile, StagedFileType.UFS);

        // Character and World payloads are package content. Never add native
        // build receipt dependencies on an individual character or region.
        if (Target.Platform == UnrealTargetPlatform.Android)
        {
            AdditionalPropertiesForReceipt.Add(
                "AndroidPlugin",
                Path.Combine(ModuleDirectory, "OfflineGame_APL.xml"));
        }
    }
}
