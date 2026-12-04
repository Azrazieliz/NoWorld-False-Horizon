using UnrealBuildTool;
using System.Collections.Generic;

public class OfflineGameTarget : TargetRules
{
    public OfflineGameTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Game;
        DefaultBuildSettings = BuildSettingsVersion.Latest;
        IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
        if (Target.Platform == UnrealTargetPlatform.Android)
            DisablePlugins.Add("OpenXR");
        ExtraModuleNames.Add("OfflineGame");
    }
}
