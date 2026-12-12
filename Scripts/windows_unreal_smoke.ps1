param(
    [string]$EngineRoot = $env:UE_ROOT,
    [switch]$RequireAsterionNative
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$Project = Join-Path $Root "OfflineGame.uproject"
$SourceCommit = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $SourceCommit -notmatch '^[0-9a-fA-F]{40}$') { throw "Native qualification needs an exact source commit." }
$SourceTree = (& git -C $Root rev-parse "HEAD^{tree}").Trim()
if ($LASTEXITCODE -ne 0 -or $SourceTree -notmatch '^[0-9a-fA-F]{40}$') { throw "Native qualification needs an exact source tree." }
$TrackedChanges = @(& git -C $Root status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $TrackedChanges.Count -ne 0) { throw "Qualify an isolated committed source checkout." }
$BuildConfigDir = Join-Path $Root "Saved\UnrealBuildTool"
$BuildConfig = Join-Path $BuildConfigDir "BuildConfiguration.xml"
$GateStamp = Join-Path $Root "Saved\Automation\last_unreal_gate.json"
$RunLabel = [DateTime]::UtcNow.ToString("yyyyMMdd-HHmmss-fff")
$ReportDir = Join-Path $Root ("Saved\Automation\Reports\" + $RunLabel)
$HostScratch = Join-Path $Root "Saved\HostBuildScratch"

function Invoke-Checked {
    param(
        [Parameter(Mandatory=$true)][string]$FilePath,
        [string[]]$Arguments = @()
    )

    & $FilePath @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code ${LASTEXITCODE}: $FilePath"
    }
}

function Find-Unreal58 {
    param([string]$Preferred)

    $candidates = New-Object System.Collections.Generic.List[string]

    if ($Preferred) {
        $candidates.Add($Preferred)
    }

    $candidates.Add("C:\Program Files\Epic Games\UE_5.8")
    $candidates.Add("C:\Epic Games\UE_5.8")

    foreach ($drive in Get-PSDrive -PSProvider FileSystem) {
        $root = $drive.Root
        if (-not $root) { continue }

        $candidates.Add((Join-Path $root "Epic Games\UE_5.8"))
        $candidates.Add((Join-Path $root "UE_5.8"))
        $candidates.Add((Join-Path $root "Unreal\UE_5.8"))
    }

    foreach ($candidate in $candidates | Select-Object -Unique) {
        $buildBat = Join-Path $candidate "Engine\Build\BatchFiles\Build.bat"
        $editorCmd = Join-Path $candidate "Engine\Binaries\Win64\UnrealEditor-Cmd.exe"

        $versionFile = Join-Path $candidate "Engine\Build\Build.version"
        if ((Test-Path $buildBat) -and (Test-Path $editorCmd) -and (Test-Path $versionFile)) {
            $version = Get-Content -LiteralPath $versionFile -Raw | ConvertFrom-Json
            if ($version.MajorVersion -eq 5 -and $version.MinorVersion -eq 8) {
                return (Resolve-Path $candidate).Path
            }
        }
    }

    throw "Unreal Engine 5.8 was not found. Install the prebuilt UE 5.8 engine with Epic Games Launcher, preferably on the 512 GB storage device, then rerun. You may also set UE_ROOT."
}

Write-Host "=== Mandatory source-only prebuild validation ===" -ForegroundColor Cyan

$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) {
    $python = Get-Command py -ErrorAction SilentlyContinue
}

if (-not $python) {
    throw "Python is required for Scripts\run_prebuild_validation.py."
}

$preflight = Join-Path $Root "Scripts\run_prebuild_validation.py"

if ($python.Name -eq "py.exe") {
    Invoke-Checked -FilePath $python.Source -Arguments @("-3", $preflight)
} else {
    Invoke-Checked -FilePath $python.Source -Arguments @($preflight)
}

$AsterionPreparation = Join-Path $Root "Scripts\prepare_asterion_native.py"
$AsterionArgs = @($AsterionPreparation, "--platform", "Win64", "--materialize")
if ($RequireAsterionNative) { $AsterionArgs += "--require-native" }
if ($python.Name -eq "py.exe") { $AsterionArgs = @("-3") + $AsterionArgs }
$AsterionBefore = Invoke-Checked -FilePath $python.Source -Arguments $AsterionArgs | ConvertFrom-Json
Write-Host "Asterion Win64 dependency: $($AsterionBefore.binary_evidence)"
if ($AsterionBefore.binary_evidence -eq "not_bundled") {
    Write-Warning "Independent Editor qualification only: WP09 native runtime is not bundled."
}

$EngineRoot = Find-Unreal58 $EngineRoot
$BuildBat = Join-Path $EngineRoot "Engine\Build\BatchFiles\Build.bat"
$EditorCmd = Join-Path $EngineRoot "Engine\Binaries\Win64\UnrealEditor-Cmd.exe"

Write-Host "Using Unreal Engine: $EngineRoot" -ForegroundColor Green

# The former generated BuildConfiguration.xml contained invalid UE5.8 properties
# and crashed UnrealBuildTool before game code compiled. Keep user-authored
# config untouched; archive only the exact legacy script-generated variant.
if (Test-Path $BuildConfig) {
    $OldConfig = Get-Content -LiteralPath $BuildConfig -Raw
    if ($OldConfig.Contains("<bUseUnityBuild>true</bUseUnityBuild>") -and
        $OldConfig.Contains("<bAllowUBALocalExecutor>false</bAllowUBALocalExecutor>")) {
        $Backup = Join-Path $Root ("Saved\Automation\LegacyBuildConfiguration-" + $RunLabel + ".xml")
        New-Item -ItemType Directory -Force (Split-Path $Backup) | Out-Null
        Move-Item -LiteralPath $BuildConfig -Destination $Backup
    }
}
# All temporary files and newly generated DDC live alongside the worktree.
# Place the worktree on D: for machines with a full C: system drive.
New-Item -ItemType Directory -Force -Path $HostScratch | Out-Null
$env:TEMP = $HostScratch
$env:TMP = $HostScratch
$env:UE_LocalDataCachePath = Join-Path $Root "Saved\DerivedData\Local"
$env:UE_SharedDataCachePath = Join-Path $Root "Saved\DerivedData\Shared"
$env:OG_LOW_MEMORY_BUILD = "1"
New-Item -ItemType Directory -Force -Path $ReportDir | Out-Null
if (Test-Path -LiteralPath $GateStamp) {
    Move-Item -LiteralPath $GateStamp -Destination (Join-Path $ReportDir "previous_unreal_gate.json")
}

Write-Host "=== Unreal project compile (Win64 Development Editor) ===" -ForegroundColor Cyan

$buildArgs = @(
    "OfflineGameEditor",
    "Win64",
    "Development",
    $Project,
    "-WaitMutex",
    "-NoHotReloadFromIDE",
    "-MaxParallelActions=1",
    "-NoUBA"
)

$BuildLog = Join-Path $ReportDir "unreal_build.log"
Invoke-Checked -FilePath $BuildBat -Arguments ($buildArgs + @("-Log=$BuildLog"))
$ModuleManifest = Join-Path $Root "Binaries\Win64\UnrealEditor.modules"
if (-not (Test-Path -LiteralPath $ModuleManifest -PathType Leaf)) {
    throw "UBT returned without an actual OfflineGame editor module manifest."
}
$ModuleRecord = Get-Content -LiteralPath $ModuleManifest -Raw | ConvertFrom-Json
$ModuleName = [string]$ModuleRecord.Modules.OfflineGame
if (-not $ModuleName -or [IO.Path]::GetFileName($ModuleName) -ne $ModuleName -or -not $ModuleName.EndsWith(".dll")) {
    throw "Editor module manifest does not identify a local native OfflineGame DLL."
}
$ModuleBinary = Join-Path (Split-Path $ModuleManifest) $ModuleName
if (-not (Test-Path -LiteralPath $ModuleBinary -PathType Leaf)) {
    throw "UBT returned without the actual declared OfflineGame module DLL."
}
$ModuleSha256 = (Get-FileHash -LiteralPath $ModuleBinary -Algorithm SHA256).Hash.ToLowerInvariant()
$ModuleManifestSha256 = (Get-FileHash -LiteralPath $ModuleManifest -Algorithm SHA256).Hash.ToLowerInvariant()

Write-Host "=== OfflineGame automation tests ===" -ForegroundColor Cyan

$testArgs = @(
    $Project,
    "-unattended",
    "-nop4",
    "-nosplash",
    "-nosound",
    "-NullRHI",
    "-stdout",
    "-FullStdOutLogOutput",
    "-ExecCmds=Automation RunTests OfflineGame",
    "-TestExit=Automation Test Queue Empty",
    "-ReportExportPath=$ReportDir",
    "-abslog=$(Join-Path $ReportDir 'unreal_editor.log')"
)

Invoke-Checked -FilePath $EditorCmd -Arguments $testArgs

$Head = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $Head -ne $SourceCommit) { throw "Source commit changed during qualification." }
$TrackedChanges = @(& git -C $Root status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $TrackedChanges.Count -ne 0) { throw "Tracked source changed during qualification." }
$ReportIndex = Join-Path $ReportDir "index.json"
$ReportVerifier = Join-Path $Root "Scripts\production\qualification\verify_native_smoke_report.py"
if ($python.Name -eq "py.exe") {
    $NativeReport = Invoke-Checked -FilePath $python.Source -Arguments @("-3", $ReportVerifier, $ReportIndex, "--root", $Root) | ConvertFrom-Json
} else {
    $NativeReport = Invoke-Checked -FilePath $python.Source -Arguments @($ReportVerifier, $ReportIndex, "--root", $Root) | ConvertFrom-Json
}
$NativeReport | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $ReportDir "native_report_verification.json") -Encoding UTF8
if ((Get-FileHash -LiteralPath $ModuleBinary -Algorithm SHA256).Hash.ToLowerInvariant() -ne $ModuleSha256 -or
    (Get-FileHash -LiteralPath $ModuleManifest -Algorithm SHA256).Hash.ToLowerInvariant() -ne $ModuleManifestSha256) {
    throw "Native OfflineGame editor binary or module manifest changed during qualification."
}
$AsterionVerifyArgs = @($AsterionArgs | Where-Object { $_ -ne "--materialize" })
$AsterionAfter = Invoke-Checked -FilePath $python.Source -Arguments $AsterionVerifyArgs | ConvertFrom-Json
if ($AsterionBefore.binary_sha256 -ne $AsterionAfter.binary_sha256) {
    throw "Asterion native dependency changed during Unreal qualification."
}
$GateRecord = [ordered]@{
    commit = $Head
    tree = $SourceTree
    engine_root = $EngineRoot
    engine_version = (Get-Content -LiteralPath (Join-Path $EngineRoot "Engine\Build\Build.version") -Raw | ConvertFrom-Json)
    native_module = $ModuleBinary
    native_module_sha256 = $ModuleSha256
    native_module_manifest_sha256 = $ModuleManifestSha256
    automation_report_required = $NativeReport.required
    automation_report_reported = $NativeReport.reported
    automation_report_verification = Join-Path $ReportDir "native_report_verification.json"
    completed_utc = [DateTime]::UtcNow.ToString("o")
    compile = "passed"
    automation = "passed"
    asterion_dependency = $AsterionAfter
    asterion_native_abi_qualified = ($AsterionAfter.binary_evidence -eq "actual_win64_abi_version_and_exports")
    rendered_gameplay_verified = $false
    automation_report = $ReportIndex
    automation_report_sha256 = (Get-FileHash -LiteralPath $ReportIndex -Algorithm SHA256).Hash.ToLowerInvariant()
}
$GateRecord | ConvertTo-Json -Depth 5 | Set-Content -Path $GateStamp -Encoding UTF8

Write-Host "Unreal compile + OfflineGame automation tests completed." -ForegroundColor Green
Write-Host "Reports: $ReportDir"
Write-Host "Gate stamp: $GateStamp"
