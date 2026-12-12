param(
    [string]$EngineRoot = $env:UE_ROOT
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$Project = Join-Path $Root "OfflineGame.uproject"
$SourceCommit = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $SourceCommit -notmatch '^[0-9a-fA-F]{40}$') { throw "Native qualification needs an exact source commit." }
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

        if ((Test-Path $buildBat) -and (Test-Path $editorCmd)) {
            return (Resolve-Path $candidate).Path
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
if ($python.Name -eq "py.exe") { $AsterionArgs = @("-3") + $AsterionArgs }
$AsterionBefore = Invoke-Checked -FilePath $python.Source -Arguments $AsterionArgs | ConvertFrom-Json
Write-Host "Asterion Win64 dependency: $($AsterionBefore.binary_evidence)"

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
Remove-Item -Path $GateStamp -Force -ErrorAction SilentlyContinue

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

Invoke-Checked -FilePath $BuildBat -Arguments $buildArgs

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
    "-ReportExportPath=$ReportDir"
)

Invoke-Checked -FilePath $EditorCmd -Arguments $testArgs

$Head = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $Head -ne $SourceCommit) { throw "Source commit changed during qualification." }
$TrackedChanges = @(& git -C $Root status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $TrackedChanges.Count -ne 0) { throw "Tracked source changed during qualification." }
$ReportIndex = Join-Path $ReportDir "index.json"
$ReportVerifier = Join-Path $Root "Scripts\production\qualification\verify_native_smoke_report.py"
if ($python.Name -eq "py.exe") {
    Invoke-Checked -FilePath $python.Source -Arguments @("-3", $ReportVerifier, $ReportIndex)
} else {
    Invoke-Checked -FilePath $python.Source -Arguments @($ReportVerifier, $ReportIndex)
}
$AsterionVerifyArgs = @($AsterionArgs | Where-Object { $_ -ne "--materialize" })
$AsterionAfter = Invoke-Checked -FilePath $python.Source -Arguments $AsterionVerifyArgs | ConvertFrom-Json
if ($AsterionBefore.binary_sha256 -ne $AsterionAfter.binary_sha256) {
    throw "Asterion native dependency changed during Unreal qualification."
}
$GateRecord = [ordered]@{
    commit = $Head
    engine_root = $EngineRoot
    completed_utc = [DateTime]::UtcNow.ToString("o")
    compile = "passed"
    automation = "passed"
    asterion_dependency = $AsterionAfter
    automation_report = $ReportIndex
    automation_report_sha256 = (Get-FileHash -LiteralPath $ReportIndex -Algorithm SHA256).Hash.ToLowerInvariant()
}
$GateRecord | ConvertTo-Json -Depth 5 | Set-Content -Path $GateStamp -Encoding UTF8

Write-Host "Unreal compile + OfflineGame automation tests completed." -ForegroundColor Green
Write-Host "Reports: $ReportDir"
Write-Host "Gate stamp: $GateStamp"
