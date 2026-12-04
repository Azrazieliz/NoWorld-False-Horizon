using UnrealBuildTool;

[SupportedPlatforms("Android")]
public class OfflineGameXRTarget : TargetRules
{
    public OfflineGameXRTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Game;
        DefaultBuildSettings = BuildSettingsVersion.Latest;
        IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
        CustomConfig = "StandaloneXR";
        EnablePlugins.Add("OpenXR");
        ExtraModuleNames.Add("OfflineGame");
    }
}
