using UnrealBuildTool;
using System.IO;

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
