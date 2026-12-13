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
if ((Test-Path -LiteralPath $Saved) -and
    ((Get-Item -LiteralPath $Saved).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
    throw "Refuse a linked Saved directory."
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
$Gate = Get-Content -LiteralPath $GateReceipt -Raw | ConvertFrom-Json
if ($Gate.commit -ne $Commit -or $Gate.tree -ne $Tree -or
    $Gate.compile -ne "passed" -or $Gate.automation -ne "passed") {
    throw "The real UBT/Automation receipt must identify this exact source."
}
if (-not $EngineRoot) { $EngineRoot = $Gate.engine_root }
$EngineRoot = (Resolve-Path -LiteralPath $EngineRoot).Path
$Version = Get-Content -LiteralPath (Join-Path $EngineRoot "Engine\Build\Build.version") -Raw | ConvertFrom-Json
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
$Receipt = [ordered]@{
    schema = "noworld.rendered_initialization.v1"
    status = "RENDERED_OPENING_INITIALIZED"
    commit = $Commit
    tree = $Tree
    run = $Run
    engine_root = $EngineRoot
    native_module_sha256 = $ModuleHash
    native_module_manifest_sha256 = $ManifestHash
    nullrhi_automation_receipt = (Resolve-Path -LiteralPath $GateReceipt).Path
    nullrhi_automation_receipt_sha256 = (Get-FileHash -LiteralPath $GateReceipt -Algorithm SHA256).Hash.ToLowerInvariant()
    asterion_native_abi_qualified = $Gate.asterion_native_abi_qualified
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
