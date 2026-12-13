param(
    [string]$EngineRoot = $env:UE_ROOT,
    [string]$ArchiveDirectory = "",
    [switch]$AndroidFirst, # Historical invocation compatibility.
    [string]$ExpectedSignerSha256 = $env:OG_ANDROID_SIGNER_SHA256,
    [switch]$InstallOnDevice,
    [string]$DeviceSerial = "",
    [switch]$AllowFreshInstall
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$Project = Join-Path $Root "OfflineGame.uproject"
$PreviousTechnicalEvidence = Join-Path $Root "Saved\Automation\last_unreal_gate.json"
$SourceCommit = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $SourceCommit -notmatch '^[0-9a-fA-F]{40}$') {
    throw "Native Android package requires a recorded GitHub source commit."
}
$SourceTree = (& git -C $Root rev-parse "HEAD^{tree}").Trim()
if ($LASTEXITCODE -ne 0 -or $SourceTree -notmatch '^[0-9a-fA-F]{40}$') { throw "Cannot identify the Android packaging source tree." }
$TrackedChanges = @(& git -C $Root status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $TrackedChanges.Count -ne 0) {
    throw "Package from an isolated committed source checkout; do not identify modified tracked inputs as HEAD."
}
$BuildStartUtc = [DateTime]::UtcNow
$PreferredSdkRoot = if ($env:OG_ANDROID_SDK_ROOT) {
    $env:OG_ANDROID_SDK_ROOT
} else {
    "D:\Tools\AndroidSdk"
}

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

function Get-ConfiguredCarrier {
    param([string]$NativeEngineRoot)
    $Settings = Get-Content -LiteralPath (Join-Path $Root "Config\DefaultEngine.ini") -Raw
    $MatchesFound = [regex]::Matches($Settings, '(?m)^\s*GameDefaultMap\s*=\s*(/(?:Game|Engine)/[A-Za-z0-9_/-]+)(?:\.[A-Za-z0-9_]+)?\s*$')
    if ($MatchesFound.Count -ne 1) { throw "One explicit native GameDefaultMap is required." }
    $Map = $MatchesFound[0].Groups[1].Value
    if ($Map.StartsWith("/Engine/", [StringComparison]::Ordinal)) {
        $Relative = "Engine/Content/" + $Map.Substring(8) + ".umap"
        $File = Join-Path $NativeEngineRoot $Relative
        $ProjectRelative = ""
    } else {
        $Relative = "Content/" + $Map.Substring(6) + ".umap"
        $File = Join-Path $Root $Relative
        $ProjectRelative = $Relative
    }
    if (-not (Test-Path -LiteralPath $File -PathType Leaf) -or
        (Get-Item -LiteralPath $File).Length -lt 256) {
        throw "Configured native application carrier is absent or not hydrated: $File"
    }
    return @{ package = $Map; path = $ProjectRelative; sha256 = (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant() }
}

function Assert-BaseCookLfsHydrated {
    param([string]$CarrierPath)
    # Verify configured base inputs, not every optional historical character and
    # World asset. Native cooking still resolves actual transitive dependencies.
    $GameConfig = Get-Content -LiteralPath (Join-Path $Root "Config\DefaultGame.ini") -Raw
    $CookRoots = @([regex]::Matches($GameConfig, '(?m)^\s*\+DirectoriesToAlwaysCook=\(Path="(/Game/[^"]+)"\)') |
        ForEach-Object { "Content/" + $_.Groups[1].Value.Substring(6).TrimEnd('/') + "/" })
    $Tracked = @(& git -C $Root lfs ls-files -n)
    if ($LASTEXITCODE -ne 0) { throw "Git LFS is required for native source asset verification." }
    $Missing = New-Object System.Collections.Generic.List[string]
    foreach ($Name in $Tracked) {
        if (-not ($Name.EndsWith(".uasset") -or $Name.EndsWith(".umap"))) { continue }
        $Required = $Name -eq $CarrierPath
        foreach ($CookRoot in $CookRoots) {
            if ($Name.StartsWith($CookRoot, [StringComparison]::Ordinal)) { $Required = $true; break }
        }
        if (-not $Required) { continue }
        $ItemPath = Join-Path $Root $Name
        if (-not (Test-Path -LiteralPath $ItemPath -PathType Leaf) -or
            (Get-Item -LiteralPath $ItemPath).Length -lt 256) { $Missing.Add($Name) }
    }
    if ($Missing.Count -gt 0) {
        $Sample = ($Missing | Select-Object -First 5) -join ", "
        throw ("Configured base cook assets remain unhydrated: " + $Missing.Count + "; first: " + $Sample)
    }
    Write-Host "Explicit base cook source paths are hydrated; transitive dependencies remain subject to native cook."
}

function Find-Unreal58 {
    param([string]$Preferred)

    $candidates = New-Object System.Collections.Generic.List[string]
    if ($Preferred) { $candidates.Add($Preferred) }

    foreach ($drive in Get-PSDrive -PSProvider FileSystem) {
        if (-not $drive.Root) { continue }
        $candidates.Add((Join-Path $drive.Root "Epic Games\UE_5.8"))
        $candidates.Add((Join-Path $drive.Root "UE_5.8"))
        $candidates.Add((Join-Path $drive.Root "Unreal\UE_5.8"))
    }

    foreach ($candidate in $candidates | Select-Object -Unique) {
        $runUat = Join-Path $candidate "Engine\Build\BatchFiles\RunUAT.bat"
        $versionFile = Join-Path $candidate "Engine\Build\Build.version"
        if ((Test-Path $runUat) -and (Test-Path $versionFile)) {
            $version = Get-Content -LiteralPath $versionFile -Raw | ConvertFrom-Json
            if ($version.MajorVersion -eq 5 -and $version.MinorVersion -eq 8) {
                return (Resolve-Path $candidate).Path
            }
        }
    }

    throw "Unreal Engine 5.8 with RunUAT.bat was not found."
}

# Source-only validation is mandatory before native packaging.
$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) { $python = Get-Command py -ErrorAction SilentlyContinue }
if (-not $python) { throw "Python 3 is required for source-only prebuild validation." }
$preflight = Join-Path $Root "Scripts\run_prebuild_validation.py"
if ($python.Name -eq "py.exe") {
    Invoke-Checked -FilePath $python.Source -Arguments @("-3", $preflight)
} else {
    Invoke-Checked -FilePath $python.Source -Arguments @($preflight)
}

# Record actual prior technical evidence when available. A former Gate or
# separate Windows game release is not an Android packaging authority.
$Win64Evidence = "not_verified_for_this_commit"
if (Test-Path -LiteralPath $PreviousTechnicalEvidence) {
    $Previous = Get-Content -LiteralPath $PreviousTechnicalEvidence -Raw | ConvertFrom-Json
    if ($Previous.commit -eq $SourceCommit -and
        $Previous.compile -eq "passed" -and $Previous.automation -eq "passed") {
        $Win64Evidence = "matching_recorded_compile_and_automation"
    }
}
$EngineRoot = Find-Unreal58 $EngineRoot
$Carrier = Get-ConfiguredCarrier -NativeEngineRoot $EngineRoot
Assert-BaseCookLfsHydrated -CarrierPath $Carrier.path
$RunUAT = Join-Path $EngineRoot "Engine\Build\BatchFiles\RunUAT.bat"

if (Test-Path $PreferredSdkRoot) {
    $env:ANDROID_HOME = $PreferredSdkRoot
    $env:ANDROID_SDK_ROOT = $PreferredSdkRoot

    $NdkRoot = Join-Path $PreferredSdkRoot "ndk\27.2.12479018"
    if (Test-Path $NdkRoot) {
        $env:NDKROOT = $NdkRoot
    }
}

$AndroidStudioJdk = "C:\Program Files\Android\Android Studio\jbr"
if (Test-Path $AndroidStudioJdk) {
    $env:JAVA_HOME = $AndroidStudioJdk
}

if (-not $ArchiveDirectory) {
    $ArchiveDirectory = Join-Path $Root "Saved\AndroidBuild"
}

# Isolate this invocation so no older APK can be selected as its output.
$RunId = $SourceCommit.Substring(0,12) + "-" + $BuildStartUtc.ToString("yyyyMMddTHHmmss") + "-" + [Guid]::NewGuid().ToString("N").Substring(0,8)
$ArchiveDirectory = Join-Path $ArchiveDirectory $RunId
New-Item -ItemType Directory -Force -Path $ArchiveDirectory | Out-Null
# Keep temporary compilation and cache files in the isolated worktree.
$HostScratch = Join-Path $Root "Saved\HostBuildScratch"
New-Item -ItemType Directory -Force -Path $HostScratch | Out-Null
$env:TEMP = $HostScratch
$env:TMP = $HostScratch
$env:UE_LocalDataCachePath = Join-Path $Root "Saved\DerivedData\Local"
$env:UE_SharedDataCachePath = Join-Path $Root "Saved\DerivedData\Shared"
$env:OG_LOW_MEMORY_BUILD = "1"

# Preserve existing signing identity; never generate or replace a key here.
if ($ExpectedSignerSha256) {
    $ExpectedSignerSha256 = ($ExpectedSignerSha256 -replace '[:\s]', '').ToLowerInvariant()
    if ($ExpectedSignerSha256 -notmatch '^[0-9a-f]{64}$') {
        throw "Expected Android signer must be a SHA-256 certificate fingerprint."
    }
}
if ($InstallOnDevice -and (-not $ExpectedSignerSha256 -or -not $DeviceSerial)) {
    throw "Installation requires the explicitly authorized device serial and existing Android signing certificate fingerprint."
}
if ($AllowFreshInstall -and -not $InstallOnDevice) {
    throw "Fresh installation requires explicit device installation authorization."
}

$AsterionPreparation = Join-Path $Root "Scripts\prepare_asterion_native.py"
$AsterionArgs = @($AsterionPreparation, "--platform", "Android/arm64-v8a", "--materialize", "--require-native")
if ($python.Name -eq "py.exe") { $AsterionArgs = @("-3") + $AsterionArgs }
$AsterionBefore = Invoke-Checked -FilePath $python.Source -Arguments $AsterionArgs | ConvertFrom-Json
Write-Host "Asterion Android dependency: $($AsterionBefore.binary_evidence)"

Write-Host "=== Android SDK verification ===" -ForegroundColor Cyan
Invoke-Checked -FilePath $RunUAT -Arguments @(
    "Turnkey",
    "-command=VerifySdk",
    "-platform=Android",
    "-utf8output"
)

Write-Host "=== Android Development package ===" -ForegroundColor Cyan
Invoke-Checked -FilePath $RunUAT -Arguments @(
    "BuildCookRun",
    "-project=$Project",
    "-noP4",
    "-platform=Android",
    "-clientconfig=Development",
    "-build",
    "-cook",
    "-map=$($Carrier.package)",
    "-stage",
    "-package",
    "-archive",
    "-archivedirectory=$ArchiveDirectory",
    "-utf8output"
)

# A successful RunUAT exit is necessary but never sufficient: verify a real
# current generated APK before offering or attempting to install it.
$Artifacts = @(Get-ChildItem -LiteralPath $ArchiveDirectory -Recurse -Filter "*.apk" -File |
    Where-Object { $_.LastWriteTimeUtc -ge $BuildStartUtc -and $_.Length -gt 1000000 })
if ($Artifacts.Count -ne 1) {
    throw "Expected one new nontrivial Android APK for this exact ARM64 build; ambiguous or missing artifacts are rejected."
}
$Artifact = $Artifacts[0]
$AsterionVerifyArgs = @($AsterionArgs | Where-Object { $_ -ne "--materialize" })
$AsterionAfter = Invoke-Checked -FilePath $python.Source -Arguments ($AsterionVerifyArgs + @("--apk", $Artifact.FullName)) | ConvertFrom-Json
# Compare the entire native/DSP closure before packaging and after exact APK inspection.
if (($AsterionBefore.android_closure | ConvertTo-Json -Compress) -ne ($AsterionAfter.android_closure | ConvertTo-Json -Compress)) {
    throw "Asterion Android runtime closure changed during packaging."
}
if ($AsterionBefore.binary_sha256 -ne $AsterionAfter.binary_sha256) {
    throw "Asterion native dependency changed during Android packaging."
}
$AfterCommit = (& git -C $Root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $AfterCommit -ne $SourceCommit) { throw "Source commit changed during Android packaging." }
$AfterTree = (& git -C $Root rev-parse "HEAD^{tree}").Trim()
if ($LASTEXITCODE -ne 0 -or $AfterTree -ne $SourceTree) { throw "Source tree changed during Android packaging." }
$TrackedChanges = @(& git -C $Root status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $TrackedChanges.Count -ne 0) { throw "Tracked source changed during Android packaging." }
# Verify actual Android application signature and package identity.
$SdkRoot = if ($env:ANDROID_SDK_ROOT) { $env:ANDROID_SDK_ROOT } else { $PreferredSdkRoot }
$BuildTools = Get-ChildItem -LiteralPath (Join-Path $SdkRoot "build-tools") -Directory |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName "apksigner.bat") } |
    Sort-Object Name -Descending | Select-Object -First 1
if (-not $BuildTools) { throw "No Android SDK apksigner available." }
$ApkSigner = Join-Path $BuildTools.FullName "apksigner.bat"
$SignatureOutput = @(& $ApkSigner verify --print-certs $Artifact.FullName)
if ($LASTEXITCODE -ne 0) { throw "Android APK signature verification failed." }
$SignerHashes = @($SignatureOutput | ForEach-Object {
    if ($_ -match '^Signer #\d+ certificate SHA-256 digest:\s*([0-9a-fA-F]{64})\s*$') {
        $Matches[1].ToLowerInvariant()
    }
})
if ($SignerHashes.Count -eq 0) { throw "APK signature verification did not identify a signer." }
if ($ExpectedSignerSha256 -and $ExpectedSignerSha256 -notin $SignerHashes) {
    throw "APK signer differs from the specified existing signing identity. Do not install."
}
$Aapt = Join-Path $BuildTools.FullName "aapt2.exe"
if (-not (Test-Path -LiteralPath $Aapt)) { throw "Android SDK aapt2 required to verify packaged application identity." }
$Badging = @(& $Aapt dump badging $Artifact.FullName)
if ($LASTEXITCODE -ne 0) { throw "Cannot inspect actual APK application identity." }
$ActualPackage = @($Badging | Where-Object { $_ -match "^package: name='[^']+'" })
$PackageConfig = Get-Content -LiteralPath (Join-Path $Root "Config\DefaultEngine.ini") -Raw
$ExpectedPackage = [regex]::Match($PackageConfig, '(?m)^\s*PackageName=([A-Za-z0-9_.]+)\s*$').Groups[1].Value
if (-not $ExpectedPackage -or $ActualPackage.Count -ne 1 -or
    $ActualPackage[0] -notmatch ("^package: name='" + [regex]::Escape($ExpectedPackage) + "'")) {
    throw "Built APK identity does not match the existing configured Android application."
}
$ReceiptPath = Join-Path $ArchiveDirectory "noworld_android_build_receipt.json"
$Receipt = [ordered]@{
    schema = "noworld.android.build_receipt.v1"
    source_commit = $SourceCommit
    source_tree = $SourceTree
    build_started_utc = $BuildStartUtc.ToString("o")
    apk_path = $Artifact.FullName
    apk_sha256 = (Get-FileHash -LiteralPath $Artifact.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    apk_size_bytes = [long]$Artifact.Length
    native_build = "RunUAT BuildCookRun"
    asterion_dependency = $AsterionAfter
    application_carrier = $Carrier.package
    application_carrier_sha256 = $Carrier.sha256
    win64_technical_evidence = $Win64Evidence
    android_package = $ExpectedPackage
    apk_signature_verified = $true
    signer_sha256 = @($SignerHashes)
    signing_continuity_verified = [bool]$ExpectedSignerSha256
    delivered_to_owner = $false
    device_execution_verified = $false
    owner_phone_accepted = $false
}
$Receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $ReceiptPath -Encoding UTF8
Write-Host "Signed Android package generated and verified; delivery and gameplay acceptance are separate." -ForegroundColor Green
Write-Host "Build receipt: $ReceiptPath"
Write-Host "APK: $($Artifact.FullName)" -ForegroundColor Green
Write-Host "APK size (bytes): $($Artifact.Length)"

if ($InstallOnDevice) {
    $Adb = Join-Path $SdkRoot "platform-tools\adb.exe"
    if (-not (Test-Path $Adb)) { throw "ADB missing from configured SDK." }
    $InstallReceipt = Join-Path $ArchiveDirectory "android_install_receipt.json"
    $InstallArgs = @((Join-Path $Root "Scripts\android_compatible_install.py"),
        "--adb", $Adb, "--aapt", $Aapt, "--apksigner", $ApkSigner,
        "--serial", $DeviceSerial, "--apk", $Artifact.FullName,
        "--package", $ExpectedPackage, "--signer", $ExpectedSignerSha256,
        "--sha256", $Receipt.apk_sha256, "--receipt", $InstallReceipt)
    if ($AllowFreshInstall) { $InstallArgs += "--allow-fresh-install" }
    if ($python.Name -eq "py.exe") { $InstallArgs = @("-3") + $InstallArgs }
    Invoke-Checked -FilePath $python.Source -Arguments $InstallArgs
    $InstallEvidence = Get-Content -LiteralPath $InstallReceipt -Raw | ConvertFrom-Json
    if ($InstallEvidence.status -ne "INSTALLED_BYTES_VERIFIED") {
        throw "Installation has no exact post-install APK evidence; consult the local installation receipt."
    }
    $Receipt["installed_on_authorized_device"] = $true
    $Receipt["install_receipt"] = $InstallReceipt
    $Receipt["installed_apk_sha256"] = $InstallEvidence.installed_sha256
    $Receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $ReceiptPath -Encoding UTF8
    Write-Host "Exact signed APK installed and verified on the authorized device; execution is not yet verified." -ForegroundColor Green
    Write-Host "Owner gameplay acceptance remains outstanding." -ForegroundColor Yellow
}
