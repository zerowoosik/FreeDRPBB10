param(
    [string]$QnxHost = 'C:\bbndk_api\host_10_3_1_12\win32\x86',
    [string]$QnxTarget = 'C:\bbndk_api\target_10_3_1_995\qnx6',
    [string]$PlatformVersion = '10.3.1.995',
    [string]$OutputDir,
    [string]$FreerdpInstall
)

$ErrorActionPreference = 'Stop'

$ProjectDir = $PSScriptRoot

if (-not $OutputDir) {
    $OutputDir = Join-Path $ProjectDir 'outputs'
}

if (-not $FreerdpInstall) {
    $FreerdpInstall = Join-Path $ProjectDir 'vendor\freerdp-bb10-prefix'
}

$NativeLibDir = Join-Path $ProjectDir 'native\lib'
$Make = Join-Path $QnxHost 'usr\bin\make.exe'
$Packager = Join-Path $QnxHost 'usr\bin\blackberry-nativepackager.bat'
$BarChecker = Join-Path $QnxHost 'usr\bin\blackberry-barchecker.bat'
$ReadElf = Join-Path $QnxHost 'usr\bin\ntoarmv7-readelf.exe'
$Qconfig = Join-Path $QnxTarget 'usr\include\qconfig.mk'

function Assert-File {
    param([string]$Path)

    if (-not (Test-Path $Path)) {
        throw "Required file not found: $Path"
    }
    return (Resolve-Path $Path).Path
}

function Invoke-Checked {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [string]$Label
    )

    & $FilePath @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Label failed with exit code $LASTEXITCODE"
    }
}

function Invoke-Captured {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [string]$Label
    )

    $output = & $FilePath @Arguments 2>&1
    if ($LASTEXITCODE -ne 0) {
        $text = ($output | Out-String).Trim()
        throw "$Label failed with exit code $LASTEXITCODE`n$text"
    }
    return $output
}

function Assert-TextContains {
    param(
        [string]$Text,
        [string]$Needle,
        [string]$Label
    )

    if (-not $Text.Contains($Needle)) {
        throw "$Label does not contain expected text: $Needle"
    }
}

function Get-NeededLibraries {
    param(
        [string]$ElfPath,
        [string]$Label
    )

    $dynamic = Invoke-Captured $ReadElf @('-d', $ElfPath) "readelf -d $Label"
    $needed = @()
    foreach ($line in $dynamic) {
        if ($line -match 'Shared library: \[(.+?)\]') {
            $needed += $Matches[1]
        }
    }
    return $needed | Sort-Object -Unique
}

function Assert-ReadElfHardening {
    param(
        [string]$ElfPath,
        [string]$Label
    )

    $dynamic = Invoke-Captured $ReadElf @('-d', $ElfPath) "readelf -d $Label"
    $program = Invoke-Captured $ReadElf @('-l', $ElfPath) "readelf -l $Label"
    $dynamicText = ($dynamic -join "`n")
    $programText = ($program -join "`n")

    Assert-TextContains $dynamicText 'BIND_NOW' "$Label dynamic section"
    Assert-TextContains $dynamicText 'FLAGS_1' "$Label dynamic section"
    Assert-TextContains $dynamicText 'NOW' "$Label dynamic section"
    Assert-TextContains $programText 'GNU_RELRO' "$Label program headers"
}

function Assert-DependencyClosure {
    param([string[]]$ElfPaths)

    $targetRoot = Split-Path $QnxTarget -Parent
    $targetOverrideRoot = Join-Path $targetRoot 'target-override'
    $packagedLibraries = @('libfreerdp-client3.so.3', 'libfreerdp3.so.3', 'libwinpr3.so.3')
    $sysrootLibraryDirs = @(
        (Join-Path $QnxTarget 'armle-v7\lib'),
        (Join-Path $QnxTarget 'armle-v7\usr\lib'),
        (Join-Path $targetOverrideRoot 'armle-v7\lib'),
        (Join-Path $targetOverrideRoot 'armle-v7\usr\lib'),
        (Join-Path $targetOverrideRoot 'usr\lib')
    )

    foreach ($elf in $ElfPaths) {
        $neededLibraries = Get-NeededLibraries $elf (Split-Path $elf -Leaf)
        foreach ($needed in $neededLibraries) {
            if ($packagedLibraries -contains $needed) {
                continue
            }

            $foundInSysroot = $false
            foreach ($dir in $sysrootLibraryDirs) {
                if (Test-Path (Join-Path $dir $needed)) {
                    $foundInSysroot = $true
                    break
                }
            }

            if (-not $foundInSysroot) {
                throw "$elf needs $needed, but it is neither packaged nor found in the BBNDK ARM sysroot"
            }
        }
    }
}

Assert-File $Make | Out-Null
Assert-File $Packager | Out-Null
Assert-File $BarChecker | Out-Null
Assert-File $ReadElf | Out-Null
Assert-File $Qconfig | Out-Null
if (-not (Test-Path $FreerdpInstall)) {
    throw "FreeRDP install prefix not found at $FreerdpInstall"
}

New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
New-Item -ItemType Directory -Force -Path $NativeLibDir | Out-Null

foreach ($lib in @('libfreerdp-client3.so.3', 'libfreerdp3.so.3', 'libwinpr3.so.3')) {
    $source = Join-Path $FreerdpInstall "lib\$lib"
    if (-not (Test-Path $source)) {
        throw "Required FreeRDP runtime library not found at $source"
    }
    Copy-Item -Force -Path $source -Destination (Join-Path $NativeLibDir $lib)
}

$env:QNX_HOST = $QnxHost
$env:QNX_TARGET = $QnxTarget
$env:PATH = (Join-Path $QnxHost 'usr\bin') + ';' + $env:PATH

$FreerdpInstallArg = ($FreerdpInstall -replace '\\', '/')
$QconfigArg = ($Qconfig -replace '\\', '/')

Push-Location $ProjectDir
try {
    $releaseBar = Join-Path $OutputDir 'FreeDRPBB10-freerdp-device-release.bar'
    $debugBar = Join-Path $OutputDir 'FreeDRPBB10-freerdp-device-debug-devmode.bar'
    $releaseBinary = Join-Path $ProjectDir 'arm\o.le-v7\FreeDRPBB10'
    $debugBinary = Join-Path $ProjectDir 'arm\o.le-v7-g\FreeDRPBB10'
    $freerdpClientLib = Join-Path $NativeLibDir 'libfreerdp-client3.so.3'
    $freerdpLib = Join-Path $NativeLibDir 'libfreerdp3.so.3'
    $winprLib = Join-Path $NativeLibDir 'libwinpr3.so.3'

    Invoke-Checked $Make @('clean', "FREERDP_INSTALL=$FreerdpInstallArg", "QCONFIG=$QconfigArg") 'make clean'
    Invoke-Checked $Make @("FREERDP_INSTALL=$FreerdpInstallArg", "QCONFIG=$QconfigArg") 'make'

    foreach ($path in @($releaseBinary, $debugBinary, $freerdpClientLib, $freerdpLib, $winprLib)) {
        Assert-File $path | Out-Null
    }

    Assert-ReadElfHardening $releaseBinary 'release app'
    Assert-ReadElfHardening $debugBinary 'debug app'
    Assert-ReadElfHardening $freerdpClientLib 'libfreerdp-client3.so.3'
    Assert-ReadElfHardening $freerdpLib 'libfreerdp3.so.3'
    Assert-ReadElfHardening $winprLib 'libwinpr3.so.3'
    Assert-DependencyClosure @($releaseBinary, $debugBinary, $freerdpClientLib, $freerdpLib, $winprLib)

    Invoke-Checked $Packager @('-package', $releaseBar, '-configuration', 'Device-Release',
        '-platformVersion', $PlatformVersion, 'bar-descriptor.xml') 'package release BAR'
    Invoke-Checked $Packager @('-package', $debugBar, '-configuration', 'Device-Debug',
        '-devMode', '-platformVersion', $PlatformVersion, 'bar-descriptor.xml') 'package debug/devmode BAR'

    Invoke-Checked $BarChecker @('-platformArchitecture', 'armle-v7', '-Wpie', '-Wrelro', $releaseBar) 'barchecker release BAR'
    Invoke-Checked $BarChecker @('-platformArchitecture', 'armle-v7', '-Wpie', '-Wrelro', $debugBar) 'barchecker debug/devmode BAR'

    Get-FileHash $releaseBar -Algorithm SHA256
    Get-FileHash $debugBar -Algorithm SHA256
}
finally {
    Pop-Location
}
