# Headless CK re-save test automation.
# Copies the Debug DLL (+ its TBB runtime dependencies) next to CreationKit.exe,
# launches CK with -ResavePlugin, waits for exit, and reports whether the plugin
# was rewritten. CKLog.txt is printed for debugging.
[CmdletBinding()]
param(
    [string]$Plugin = "BSAssets.esm",
    [int]$TimeoutSeconds = 1800,
    [switch]$NoCopy
)

$ErrorActionPreference = "Stop"

$repo      = Split-Path -Parent $MyInvocation.MyCommand.Path
$ckDir     = "D:\Steam\steamapps\common\Skyrim Special Edition"
$ckExe     = Join-Path $ckDir "CreationKit.exe"
$ckLog     = Join-Path $ckDir "CKLog.txt"
$pluginPath = Join-Path $ckDir "Data\$Plugin"

$dllSource = Join-Path $repo "x64\Debug\SSE_winhttp.dll"
$dllTarget = Join-Path $ckDir "winhttp.dll"

# Runtime DLLs the Debug build needs (Release build links release TBB which is
# statically found next to the DLL as well; Debug needs the _debug variants).
$runtimeDlls = @("tbb_debug.dll", "tbbmalloc_debug.dll")

if (-not (Test-Path $ckExe))     { throw "CreationKit.exe not found: $ckExe" }
if (-not (Test-Path $dllSource)) { throw "Debug DLL not found: $dllSource (run build-winhttp-debug.bat first)" }
if (-not (Test-Path $pluginPath)) { throw "Plugin not found: $pluginPath" }

# --- Deploy ---
if (-not $NoCopy) {
    Copy-Item $dllSource $dllTarget -Force
    Write-Host "Deployed: $dllSource -> $dllTarget" -ForegroundColor Cyan

    foreach ($dll in $runtimeDlls) {
        $src = Join-Path $repo "x64\Debug\$dll"
        if (Test-Path $src) {
            Copy-Item $src (Join-Path $ckDir $dll) -Force
            Write-Host "Deployed: $dll" -ForegroundColor Cyan
        } else {
            Write-Warning "Missing runtime DLL: $src"
        }
    }

    # Ensure the CK-side INI has the [Headless] section (older copies lack it).
    $iniPath = Join-Path $ckDir "skyrim64_test.ini"
    $ini = Get-Content $iniPath -Raw
    if ($ini -notmatch '(?m)^\[Headless\]') {
        Add-Content $iniPath @"

[Headless]
HideWindow=false                     ; Hide the main window while running headless.
SaveDelayMs=2000                     ; Delay in milliseconds between load completion and triggering the save.
TimeoutMinutes=5                     ; Watchdog: exit with code 3 if the save hasn't completed within this time.
"@
        Write-Host "Added [Headless] section to $iniPath" -ForegroundColor Cyan
    }
}

# --- Baseline ---
$before = Get-Item $pluginPath
$beforeHash = $null
try { $beforeHash = (Get-FileHash $pluginPath -Algorithm MD5 -ErrorAction Stop).Hash } catch { $beforeHash = $null }
if (-not $beforeHash) {
    # Fallback for older PowerShell without Get-FileHash
    $md5 = New-Object System.Security.Cryptography.MD5CryptoServiceProvider
    $beforeHash = [BitConverter]::ToString($md5.ComputeHash([IO.File]::ReadAllBytes($pluginPath))).Replace("-", "")
}
$beforeTime = $before.LastWriteTime
Write-Host "`nPlugin before: LastWrite=$beforeTime" -ForegroundColor Gray

# Clear the log so we only see this run's output
if (Test-Path $ckLog) { Remove-Item $ckLog -Force }

# --- Run CK ---
Write-Host "`nLaunching CK with -ResavePlugin:$Plugin ..." -ForegroundColor Cyan
$sw = [Diagnostics.Stopwatch]::StartNew()
$proc = Start-Process -FilePath $ckExe -ArgumentList "-ResavePlugin:$Plugin" -WorkingDirectory $ckDir -PassThru

$exited = $proc.WaitForExit($TimeoutSeconds * 1000)
$sw.Stop()

if (-not $exited) {
    Write-Host "TIMEOUT after $TimeoutSeconds s - killing CK (PID $($proc.Id))" -ForegroundColor Red
    Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
    $exitCode = "timeout"
} else {
    $exitCode = $proc.ExitCode
}

Write-Host "CK exited after $([int]$sw.Elapsed.TotalSeconds)s with exit code: $exitCode" -ForegroundColor $(if ($exitCode -eq 0) { "Green" } else { "Red" })

# --- Verify plugin changed ---
$after = Get-Item $pluginPath
$md5 = New-Object System.Security.Cryptography.MD5CryptoServiceProvider
$afterHash = [BitConverter]::ToString($md5.ComputeHash([IO.File]::ReadAllBytes($pluginPath))).Replace("-", "")
$changed = ($after.LastWriteTime -ne $beforeTime) -or ($afterHash -ne $beforeHash)

Write-Host "Plugin after:  LastWrite=$($after.LastWriteTime)"
if ($changed) {
    Write-Host "RESULT: Plugin was RE-SAVED (timestamp/hash changed)." -ForegroundColor Green
} else {
    Write-Host "RESULT: Plugin was NOT re-saved." -ForegroundColor Red
}

# --- Dump CKLog ---
if (Test-Path $ckLog) {
    Write-Host "`n===== CKLog.txt =====" -ForegroundColor Yellow
    # CKLog.txt may still be locked by CK (no share flags) - open with shared read access.
    $fs = [IO.FileStream]::new($ckLog, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
    $sr = [IO.StreamReader]::new($fs)
    $sr.ReadToEnd()
    $sr.Close()
    Write-Host "===== end CKLog =====" -ForegroundColor Yellow
} else {
    Write-Host "CKLog.txt was not created - the DLL probably never loaded." -ForegroundColor Red
}
