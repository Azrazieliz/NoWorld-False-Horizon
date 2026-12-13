param(
    [string]$EngineRoot = $env:UE_ROOT,
    [switch]$IsolatedDevelopmentCheckout,
    [string]$GateReceipt = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
if (-not $IsolatedDevelopmentCheckout) {
    throw "Rendered qualification must explicitly target an isolated Development checkout with no existing World saves."
}
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$Project = Join-Path $Root "OfflineGame.uproject"
$Saved = Join-Path $Root "Saved"
foreach ($Directory in @($Saved, (Join-Path $Saved "Automation"), (Join-Path $Saved "Automation\RenderedInitialization"))) {
    if ((Test-Path -LiteralPath $Directory) -and
        ((Get-Item -LiteralPath $Directory -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Refuse a linked qualification directory: $Directory"
    }
}
if (Test-Path -LiteralPath (Join-Path $Saved "OfflineGame")) {
    throw "Existing canonical Saved/OfflineGame must remain untouched. Use a fresh isolated checkout."
}
$Commit = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $Commit -notmatch '^[0-9a-f]{40}$') { throw "Exact source commit required." }
$Tree = (& git -C $Root rev-parse "HEAD^{tree}").Trim()
if ($LASTEXITCODE -ne 0 -or $Tree -notmatch '^[0-9a-f]{40}$') { throw "Exact source tree required." }
$Changes = @(& git -C $Root status --porcelain --untracked-files=all -- Source Config Content Build Plugins Database Scripts OfflineGame.uproject)
if ($LASTEXITCODE -ne 0 -or $Changes.Count -ne 0) { throw "Rendered initialization requires clean committed source inputs." }
if (-not $GateReceipt) { $GateReceipt = Join-Path $Saved "Automation\last_unreal_gate.json" }
$GateReceipt = (Resolve-Path -LiteralPath $GateReceipt).Path
$GateHash = (Get-FileHash -LiteralPath $GateReceipt -Algorithm SHA256).Hash.ToLowerInvariant()
$Gate = Get-Content -LiteralPath $GateReceipt -Raw | ConvertFrom-Json
$AutomationReport = (Resolve-Path -LiteralPath $Gate.automation_report).Path
$AutomationHash = (Get-FileHash -LiteralPath $AutomationReport -Algorithm SHA256).Hash.ToLowerInvariant()
if ($AutomationHash -ne $Gate.automation_report_sha256) {
    throw "The underlying NullRHI report differs from the native gate receipt."
}
if ($Gate.commit -ne $Commit -or $Gate.tree -ne $Tree -or
    $Gate.compile -ne "passed" -or $Gate.automation -ne "passed") {
    throw "The real UBT/Automation receipt must identify this exact source."
}
if (-not $EngineRoot) { $EngineRoot = $Gate.engine_root }
$EngineRoot = (Resolve-Path -LiteralPath $EngineRoot).Path
if ($EngineRoot -ne (Resolve-Path -LiteralPath $Gate.engine_root).Path) {
    throw "Rendered qualification must use the same engine installation as the native gate."
}
$VersionPath = Join-Path $EngineRoot "Engine\Build\Build.version"
$EngineVersionHash = (Get-FileHash -LiteralPath $VersionPath -Algorithm SHA256).Hash.ToLowerInvariant()
$Version = Get-Content -LiteralPath $VersionPath -Raw | ConvertFrom-Json
if (($Version | ConvertTo-Json -Compress) -ne ($Gate.engine_version | ConvertTo-Json -Compress)) {
    throw "Engine build version changed since the native gate."
}
if ($Version.MajorVersion -ne 5 -or $Version.MinorVersion -ne 8) { throw "Exact UE 5.8 required." }
$Editor = Join-Path $EngineRoot "Engine\Binaries\Win64\UnrealEditor.exe"
if (-not (Test-Path -LiteralPath $Editor -PathType Leaf)) { throw "Actual rendered UnrealEditor executable required." }
$Manifest = Join-Path $Root "Binaries\Win64\UnrealEditor.modules"
$ModuleName = [string](Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json).Modules.OfflineGame
if (-not $ModuleName -or [IO.Path]::GetFileName($ModuleName) -ne $ModuleName -or -not $ModuleName.EndsWith(".dll")) {
    throw "Local compiled OfflineGame module manifest is invalid."
}
$Module = Join-Path (Split-Path $Manifest) $ModuleName
$ModuleHash = (Get-FileHash -LiteralPath $Module -Algorithm SHA256).Hash.ToLowerInvariant()
$ManifestHash = (Get-FileHash -LiteralPath $Manifest -Algorithm SHA256).Hash.ToLowerInvariant()
if ($ModuleHash -ne $Gate.native_module_sha256 -or $ManifestHash -ne $Gate.native_module_manifest_sha256) {
    throw "Local native module differs from the real qualification receipt."
}

# Reuse the exact pinned native admission check. Do not materialize or build
# a different dependency while qualifying a previously compiled game.
$Python = Get-Command python -ErrorAction SilentlyContinue
if (-not $Python) { $Python = Get-Command py -ErrorAction SilentlyContinue }
if (-not $Python) { throw "Python is required to verify the exact native dependency." }
$VerifyArgs = @((Join-Path $Root "Scripts\prepare_asterion_native.py"), "--platform", "Win64")
if ($Gate.asterion_native_abi_qualified) { $VerifyArgs += "--require-native" }
if ($Python.Name -eq "py.exe") { $VerifyArgs = @("-3") + $VerifyArgs }
$RuntimeDll = Join-Path (Split-Path $Manifest) "asterion_store.dll"
function Verify-RenderedDependency {
    $Result = & $Python.Source @VerifyArgs
    if ($LASTEXITCODE -ne 0) { throw "Pinned Win64 native dependency re-verification failed." }
    $Record = $Result | ConvertFrom-Json
    foreach ($Field in @("source_revision", "source_tree", "source_materialized", "platform", "binary_sha256", "binary_evidence")) {
        if ($Record.$Field -ne $Gate.asterion_dependency.$Field) {
            throw "Dependency identity changed since native qualification: $Field"
        }
    }
    if ($Record.binary_evidence -eq "actual_win64_abi_version_and_exports") {
        if (-not $Gate.asterion_native_abi_qualified -or
            -not (Test-Path -LiteralPath $RuntimeDll -PathType Leaf) -or
            (Get-FileHash -LiteralPath $RuntimeDll -Algorithm SHA256).Hash.ToLowerInvariant() -ne $Record.binary_sha256) {
            throw "The runtime-staged Asterion DLL does not match the admitted dependency."
        }
    } elseif ($Record.binary_evidence -eq "not_bundled") {
        if ($Gate.asterion_native_abi_qualified -or (Test-Path -LiteralPath $RuntimeDll)) {
            throw "An independent diagnostic cannot use an ambiguous or stale runtime DLL."
        }
    } else {
        throw "Unrecognized Win64 dependency evidence."
    }
    return $Record
}
$AsterionBefore = Verify-RenderedDependency

$Run = [Guid]::NewGuid().ToString("N")
$Output = Join-Path $Saved ("Automation\RenderedInitialization\" + $Run)
New-Item -ItemType Directory -Path $Output | Out-Null
Set-Content -LiteralPath (Join-Path $Output "request.txt") -Value $Run -Encoding ASCII
$Log = Join-Path $Output "unreal_rendered.log"
# Use real game mode, real RHI and the configured neutral carrier. Do not use
# -NullRHI, automation shortcuts, existing saves, or authored World selection.
$Arguments = @(
    ('"' + $Project + '"'), "-game", "-windowed", "-ResX=1280", "-ResY=720",
    "-unattended", "-nop4", "-nosplash", "-nosound",
    "-NoWorldRenderedInitialization=$Run", ('-abslog="' + $Log + '"')
)
$Process = Start-Process -FilePath $Editor -ArgumentList $Arguments -WorkingDirectory $Root -PassThru
if (-not $Process.WaitForExit(240000)) {
    # Only the process created by this invocation is terminated; preserve all
    # local evidence. No other Editor or device process is touched.
    Stop-Process -Id $Process.Id
    throw "Rendered initialization timed out; local logs and isolated save remain."
}
if ($Process.ExitCode -ne 0) { throw "Actual rendered Unreal game failed with exit code $($Process.ExitCode)." }

$ObservationPath = Join-Path $Output "observation.json"
$Observation = Get-Content -LiteralPath $ObservationPath -Raw | ConvertFrom-Json
if ($Observation.schema -ne "noworld.rendered_initialization.observation.v1" -or
    $Observation.run -ne $Run -or $Observation.status -ne "OPENING_OBSERVED" -or
    -not $Observation.map -or $Observation.gameplay_accepted -or $Observation.android_verified) {
    throw "No matching native opening readiness observation."
}
$Screenshot = Join-Path $Output "opening.png"
# Decode the actual Slate-inclusive frame on Windows; a file name or a single
# flat-color placeholder is not sufficient. This checks initialization only,
# not art quality, interactive behavior, Android GPU performance or acceptance.
Add-Type -AssemblyName System.Drawing
$Image = [Drawing.Bitmap]::new($Screenshot)
try {
    if ($Image.Width -le 0 -or $Image.Height -le 0 -or
        $Image.Width -ne $Observation.viewport_width -or $Image.Height -ne $Observation.viewport_height) {
        throw "Captured frame dimensions differ from the observed real viewport."
    }
    $Colors = New-Object 'System.Collections.Generic.HashSet[int]'
    for ($Y = 0; $Y -lt $Image.Height; $Y += [Math]::Max(1, [int]($Image.Height / 32))) {
        for ($X = 0; $X -lt $Image.Width; $X += [Math]::Max(1, [int]($Image.Width / 32))) {
            [void]$Colors.Add($Image.GetPixel($X,$Y).ToArgb())
        }
    }
    if ($Colors.Count -lt 2) { throw "Rendered frame is uniform at sampled viewport coordinates." }
} finally { $Image.Dispose() }

$After = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $After -ne $Commit -or
    (Get-FileHash -LiteralPath $Module -Algorithm SHA256).Hash.ToLowerInvariant() -ne $ModuleHash -or
    (Get-FileHash -LiteralPath $Manifest -Algorithm SHA256).Hash.ToLowerInvariant() -ne $ManifestHash) {
    throw "Compiled source identity changed during rendered initialization."
}
$Changes = @(& git -C $Root status --porcelain --untracked-files=all -- Source Config Content Build Plugins Database Scripts OfflineGame.uproject)
if ($LASTEXITCODE -ne 0 -or $Changes.Count -ne 0) { throw "Source input changes invalidate rendered initialization." }
$AsterionAfter = Verify-RenderedDependency
if (($AsterionAfter | ConvertTo-Json -Compress) -ne ($AsterionBefore | ConvertTo-Json -Compress) -or
    (Get-FileHash -LiteralPath $GateReceipt -Algorithm SHA256).Hash.ToLowerInvariant() -ne $GateHash -or
    (Get-FileHash -LiteralPath $AutomationReport -Algorithm SHA256).Hash.ToLowerInvariant() -ne $AutomationHash -or
    (Get-FileHash -LiteralPath $VersionPath -Algorithm SHA256).Hash.ToLowerInvariant() -ne $EngineVersionHash) {
    throw "Native dependency, engine or qualification evidence changed during rendered initialization."
}
$Receipt = [ordered]@{
    schema = "noworld.rendered_initialization.v1"
    status = "RENDERED_OPENING_INITIALIZED"
    commit = $Commit
    tree = $Tree
    run = $Run
    engine_root = $EngineRoot
    native_module_sha256 = $ModuleHash
    native_module_manifest_sha256 = $ManifestHash
    engine_build_version_sha256 = $EngineVersionHash
    nullrhi_automation_receipt = $GateReceipt
    nullrhi_automation_receipt_sha256 = $GateHash
    nullrhi_automation_report_sha256 = $AutomationHash
    asterion_dependency = $AsterionAfter
    asterion_native_abi_qualified = ($AsterionAfter.binary_evidence -eq "actual_win64_abi_version_and_exports")
    asterion_native_game_invocation_verified = $false
    observation_sha256 = (Get-FileHash -LiteralPath $ObservationPath -Algorithm SHA256).Hash.ToLowerInvariant()
    screenshot_sha256 = (Get-FileHash -LiteralPath $Screenshot -Algorithm SHA256).Hash.ToLowerInvariant()
    log_sha256 = (Get-FileHash -LiteralPath $Log -Algorithm SHA256).Hash.ToLowerInvariant()
    map = $Observation.map
    viewport_width = $Observation.viewport_width
    viewport_height = $Observation.viewport_height
    rendered_gameplay_verified = $false
    android_verified = $false
    owner_acceptance = $false
}
$Receipt | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $Output "receipt.json") -Encoding UTF8
Write-Host "Rendered Development opening initialized. No gameplay or Android acceptance is asserted."
Write-Host "Evidence: $Output"
