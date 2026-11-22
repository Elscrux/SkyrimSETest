[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [ValidateSet("v142", "v143")]
    [string]$PlatformToolset = "v143",
    [switch]$SkipDependencies
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$solutionDirectory = "$root\"
$msbuild = $null

$candidates = @(
    (Get-Command msbuild.exe -ErrorAction SilentlyContinue).Source,
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Enterprise\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2019\BuildTools\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2019\Community\MSBuild\Current\Bin\MSBuild.exe"
) | Where-Object { $_ -and (Test-Path $_) }
$candidates = @($candidates)

if ($candidates.Count -gt 0) {
    $msbuild = $candidates[0]
}

if (-not $msbuild) {
    throw "MSBuild.exe was not found. Install Visual Studio C++ build tools or add MSBuild to PATH."
}

function Invoke-MSBuild([string]$Project, [string[]]$ExtraProperties = @()) {
    Write-Host "`nBuilding $Project" -ForegroundColor Cyan
    $arguments = @(
        $Project,
        "/p:Configuration=$Configuration",
        "/p:Platform=x64",
        "/p:PlatformToolset=$PlatformToolset",
        "/p:SolutionDir=$solutionDirectory"
    ) + $ExtraProperties + @("/m", "/v:m", "/nologo")
    $process = Start-Process -FilePath $msbuild -ArgumentList $arguments -Wait -PassThru -NoNewWindow
    if ($process.ExitCode -ne 0) {
        throw "Build failed: $Project"
    }
}

if (-not $SkipDependencies) {
    $requiredSubmodules = @(
        "Dependencies\detours",
        "Dependencies\imgui",
        "Dependencies\libdeflate",
        "Dependencies\meshoptimizer",
        "Dependencies\tbb"
    )

    foreach ($submodule in $requiredSubmodules) {
        $path = Join-Path $root $submodule
        if (-not (Test-Path (Join-Path $path ".git")) -and
            -not (Test-Path (Join-Path $path "include"))) {
            throw "$submodule is not initialized. Run 'git submodule update --init' first."
        }
    }

    # Static-lib dependency projects enable WholeProgramOptimization (/GL) in Debug,
    # which conflicts with the default /ZI debug-info format (error D8016).
    $extraProps = @()
    if ($Configuration -eq "Debug") {
        $extraProps += "/p:WholeProgramOptimization=false"
    }

    Invoke-MSBuild "$root\Dependencies\tbb\build\vs2013\tbbmalloc.vcxproj" $extraProps
    Invoke-MSBuild "$root\Dependencies\tbb\build\vs2013\tbb.vcxproj" $extraProps
    Invoke-MSBuild "$root\Dependencies\libimgui.vcxproj" $extraProps
    Invoke-MSBuild "$root\Dependencies\libmeshoptimizer.vcxproj" $extraProps
    Invoke-MSBuild "$root\Dependencies\libmoc.vcxproj" $extraProps
    Invoke-MSBuild "$root\Dependencies\libzydis.vcxproj" $extraProps
    Invoke-MSBuild "$root\Dependencies\libdeflate.vcxproj" $extraProps
    Invoke-MSBuild "$root\Dependencies\detours\detours\detours.vcxproj" $extraProps
}

Invoke-MSBuild "$root\skyrim64_test\skyrim64_test.vcxproj"

# The main project names its output SSE_winhttp in Debug, winhttp in Release.
$outputName = if ($Configuration -eq "Debug") { "SSE_winhttp.dll" } else { "winhttp.dll" }
$output = Join-Path $root "x64\$Configuration\$outputName"
if (-not (Test-Path $output)) {
    throw "Build completed but output was not found: $output"
}

Write-Host "`nBuild succeeded:" -ForegroundColor Green
Write-Host $output
if ($Configuration -eq "Debug") {
    Write-Host "`nNote: the Debug output is named SSE_winhttp.dll. Rename it to winhttp.dll when copying it next to CreationKit.exe." -ForegroundColor Yellow
}
