# SkyrimSETest
A collection of modifications, enhancements, and reverse engineered resources for Skyrim: Special Edition

## Building `winhttp.dll`

The repository includes [build-winhttp.bat](./build-winhttp.bat), a Windows build launcher. It builds the required dependency libraries and then produces:

```text
x64\Release\winhttp.dll
```

Run it from the repository root:

```bat
build-winhttp.bat
```

The script uses the Visual Studio `v143` toolset by default. To build Debug or use the older `v142` toolset:

```bat
build-winhttp.bat -Configuration Debug
build-winhttp.bat -PlatformToolset v142
```

Dependencies must be initialized first:

```bat
git submodule update --init
```

Tracy is not required for this build because `SKYRIM64_USE_TRACY` is disabled. The build launcher therefore does not build the optional `libtracy` project.

To rebuild only the main project when dependency libraries already exist:

```bat
build-winhttp.bat -SkipDependencies
```

## Headless plugin re-save

`winhttp.dll` adds a headless automation mode to the Creation Kit: launch CK with

```text
CreationKit.exe -ResavePlugin:<PluginName>
```

and it will, with no user interaction:

1. Load `<PluginName>` (with all its masters) through the normal File > Data flow.
2. Re-save the plugin using CK's regular save logic (backup, temp file, ONAM regeneration, etc.).
3. Exit with process exit code `0` on success, `3` on watchdog timeout.

This is intended for CI pipelines that need to normalize or validate plugin files (e.g. regenerating ONAM data after master updates).

### Configuration

All settings live in the `[Headless]` section of `skyrim64_test.ini` next to `CreationKit.exe`:

```ini
[Headless]
HideWindow=true                     ; Hide all CK windows (main, render, tool windows) while running.
SaveDelayMs=2000                    ; Delay in milliseconds between load completion and triggering the save.
TimeoutMinutes=5                    ; Watchdog: exit with code 3 if the save hasn't completed within this time.
```

### Example CI usage

```bat
CreationKit.exe -ResavePlugin:MyMod.esp
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
```

### Notes

- The automation drives CK's real UI (Data dialog, save menu) via injected messages, so CK must be able to create its windows even though they are hidden.
- Message boxes that appear during load/save are answered automatically (OK/Yes).
- The plugin must exist in `Data\` and its masters must be resolvable; missing masters fail the load and the watchdog aborts with code 3.
