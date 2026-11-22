#include "../../common.h"
#include "Headless.h"
#include "MainWindow.h"
#include "LogWindow.h"

namespace Headless
{
	bool Enabled;
	char TargetPlugin[MAX_PATH];
	bool SaveCompleted;
	bool LoadCompleted;
	bool DataDialogOpened;
	bool DataDialogAutomationDone;
	bool SaveTriggered;

	static HANDLE SaveCompletedEvent;
	static HANDLE LoadCompletedEvent;
	static HANDLE SaveFinishedEvent;
	static bool ExitRequested;
	bool HideToolWindows;

	// Parse "-ResavePlugin:<filename>" from the command line
	static bool ParseCommandLine()
	{
		const char *commandLine = GetCommandLineA();
		const char *needle = "-ResavePlugin:";

		const char *pos = commandLine;

		while ((pos = strstr(pos, needle)) != nullptr)
		{
			// Ensure this is a standalone argument (preceded by a space or start of string)
			if (pos != commandLine && pos[-1] != ' ' && pos[-1] != '\t')
			{
				pos++;
				continue;
			}

			const char *value = pos + strlen(needle);

			// Copy up to the next argument separator
			size_t length = strcspn(value, " \t");
			length = length < (MAX_PATH - 1) ? length : (MAX_PATH - 1);

			if (length == 0)
				return false;

			strncpy_s(TargetPlugin, sizeof(TargetPlugin), value, length);

			// Strip any quotes
			if (TargetPlugin[0] == '"')
			{
				memmove(TargetPlugin, TargetPlugin + 1, strlen(TargetPlugin));
				char *endQuote = strrchr(TargetPlugin, '"');

				if (endQuote)
					*endQuote = '\0';
			}

			return true;
		}

		return false;
	}

	// Auto-answer all message boxes in headless mode. Most prompts are informational
	// or "OK to overwrite?" style confirmations, so IDYES/IDOK is the correct response.
	static int WINAPI hk_MessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType)
	{
		LogWindow::Log("[Headless] MessageBox \"%s\": \"%s\" (auto-answered)", lpCaption ? lpCaption : "", lpText ? lpText : "");

		if (uType & (MB_YESNO | MB_YESNOCANCEL))
			return IDYES;

		if (uType & (MB_OKCANCEL | MB_RETRYCANCEL))
			return IDOK;

		if (uType & MB_ABORTRETRYIGNORE)
			return IDRETRY;

		return IDOK;
	}

	static int WINAPI hk_MessageBoxW(HWND hWnd, LPCWSTR lpText, LPCWSTR lpCaption, UINT uType)
	{
		LogWindow::Log("[Headless] MessageBoxW \"%ls\" (auto-answered)", lpCaption ? lpCaption : L"");

		if (uType & (MB_YESNO | MB_YESNOCANCEL))
			return IDYES;

		if (uType & (MB_OKCANCEL | MB_RETRYCANCEL))
			return IDOK;

		if (uType & MB_ABORTRETRYIGNORE)
			return IDRETRY;

		return IDOK;
	}

	// Watchdog: waits for the save to fully complete ("SAVE COMPLETE" logged by CK), then exits with success.
	// Exits with a failure code on timeout so CI doesn't hang.
	static DWORD WINAPI WatchdogThread(LPVOID)
	{
		const uint32_t timeoutMinutes = g_INI.GetInteger("Headless", "TimeoutMinutes", 30);

		// Wait for the load first, then trigger the save from this thread (never from
		// the load/save threads themselves - blocking those deadlocks the editor).
		if (WaitForSingleObject(LoadCompletedEvent, timeoutMinutes * 60 * 1000) != WAIT_OBJECT_0)
		{
			LogWindow::Log("[Headless] Watchdog timeout waiting for load after %u minutes. Aborting.", timeoutMinutes);
			TerminateProcess(GetCurrentProcess(), 3);
			return 1;
		}

		Sleep(g_INI.GetInteger("Headless", "SaveDelayMs", 2000));
		TriggerSave(MainWindow::GetWindow());

		// Now wait for CK to log "SAVE COMPLETE"
		if (WaitForSingleObject(SaveFinishedEvent, timeoutMinutes * 60 * 1000) == WAIT_OBJECT_0)
		{
			LogWindow::Log("[Headless] Save fully complete. Exiting with code 0.");
			Shutdown(0);
			return 0;
		}

		LogWindow::Log("[Headless] Watchdog timeout waiting for save after %u minutes. Aborting.", timeoutMinutes);
		TerminateProcess(GetCurrentProcess(), 3);
		return 1;
	}

	void Initialize()
	{
		if (!ParseCommandLine())
			return;

		Enabled = true;

		LogWindow::Log("[Headless] Mode enabled. Target plugin: \"%s\"", TargetPlugin);

		SaveCompletedEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
		LoadCompletedEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
		SaveFinishedEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);

		// Auto-answer message boxes
		PatchIAT(hk_MessageBoxA, "USER32.DLL", "MessageBoxA");
		PatchIAT(hk_MessageBoxW, "USER32.DLL", "MessageBoxW");

		// Force the Steam patch in headless mode (no interactive session on CI).
		// SteamPatch is read later in Patch_TESVCreationKit, so persist it to the INI file.
		if (!g_INI.GetBoolean("CreationKit", "SteamPatch", false))
			WritePrivateProfileStringA("CreationKit", "SteamPatch", "true", "skyrim64_test.ini");

		// Start the watchdog
		CloseHandle(CreateThread(nullptr, 0, WatchdogThread, nullptr, 0, nullptr));
	}

	void OnMainWindowCreated(HWND MainWindow)
	{
		if (!Enabled)
			return;

		const bool hideWindow = g_INI.GetBoolean("Headless", "HideWindow", true);
		HideToolWindows = hideWindow;
		LogWindow::Log("[Headless] Automation active. HideWindow=%d", hideWindow);

		// Hide the main window shortly after creation (CK shows it after WM_CREATE
		// returns, so hiding here would be overridden). The hide MUST run on the
		// main window's thread - ShowWindow from a worker thread behaves
		// differently - so post a message to the WndProc instead of calling it
		// directly. CK's main loop pumps with WaitMessage(), which does NOT wake
		// up for WM_TIMER - only for real input or posted messages - so this is
		// posted from a worker thread, never a timer.
		if (hideWindow)
		{
			CreateThread(nullptr, 0, [](LPVOID param) -> DWORD
			{
				const HWND main = static_cast<HWND>(param);

				Sleep(500);
				PostMessageA(main, WM_HEADLESS_HIDE, 0, 0);

				// The render window is created through a different path (not
				// CreateDialogParamA) and is not owned by the main window, so an
				// ownership-based sweep misses it.
				// Hide ALL visible top-level windows of this process except the log window
				//  and the main window (already hidden via WM_HEADLESS_HIDE).
				Sleep(2000);

				for (int sweep = 0; sweep < 10 && !DataDialogOpened; sweep++)
				{
					EnumWindows([](HWND hwnd, LPARAM) -> BOOL
					{
						DWORD pid = 0;
						GetWindowThreadProcessId(hwnd, &pid);

						if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd))
							return TRUE;

						char className[64] = {};
						GetClassNameA(hwnd, className, sizeof(className));

						// Keep the log window visible; the main window is already hidden
						if (!_stricmp(className, "LogWindow"))
							return TRUE;

						ShowWindow(hwnd, SW_HIDE);
						LogWindow::Log("[Headless] Hid window (hwnd=%p, class=%s).", hwnd, className);

						return TRUE;
					}, 0);

					Sleep(1000);
				}

				return 0;
			}, MainWindow, 0, nullptr);
		}

		// Open the Data dialog (File > Data) to load the target plugin. CK may not be
		// ready to handle the command yet, so retry until the dialog actually opens.
		// Same WaitMessage() reasoning: retry via a worker thread that posts a
		// message every 2 seconds instead of a WM_TIMER.
		CreateThread(nullptr, 0, [](LPVOID param) -> DWORD
		{
			const HWND window = static_cast<HWND>(param);

			while (!DataDialogOpened)
			{
				Sleep(2000);
				PostMessageA(window, WM_HEADLESS_RETRY_DATA, 0, 0);
			}

			return 0;
		}, MainWindow, 0, nullptr);
	}

	void HideMainWindow(HWND MainWindow)
	{
		ShowWindow(MainWindow, SW_HIDE);
		LogWindow::Log("[Headless] Main window hidden.");
	}

	void RetryOpenDataDialog(HWND MainWindow)
	{
		if (DataDialogOpened)
			return;

		// The Data dialog's OK handler checks window ancestry/activation state and
		// bails silently when the window isn't foreground. AttachThreadInput
		// attaches our thread to the main window's thread's input queue, which
		// permits SetForegroundWindow/SetFocus even when the user isn't interacting.
		DWORD mainThreadId = GetWindowThreadProcessId(MainWindow, nullptr);
		DWORD ourThreadId = GetCurrentThreadId();

		if (mainThreadId != ourThreadId)
			AttachThreadInput(ourThreadId, mainThreadId, TRUE);

		SetForegroundWindow(MainWindow);
		SetActiveWindow(MainWindow);
		SetFocus(MainWindow);

		if (mainThreadId != ourThreadId)
			AttachThreadInput(ourThreadId, mainThreadId, FALSE);

		// CK's own File > Data flow (unmodified) - the WndProc branch opens the
		// Data dialog and, on OK, runs the entire load sequence itself.
		LogWindow::Log("[Headless] Sending File > Data command...");
		SendMessageA(MainWindow, WM_COMMAND, MAKEWPARAM(40017, 0), 0);
	}

	void OnLoadCompleted()
	{
		if (!Enabled || LoadCompleted)
			return;

			LoadCompleted = true;
		SetEvent(LoadCompletedEvent);

			LogWindow::Log("[Headless] Plugin load complete. Watchdog will trigger the save.");

			// NOTE: Do not trigger the save from here. This runs on the load thread;
			// the watchdog thread handles the save trigger and completion wait.
	}

	void TriggerSave(HWND MainWindow)
	{
		if (!Enabled || SaveTriggered)
			return;

		SaveTriggered = true;

		LogWindow::Log("[Headless] Triggering save of \"%s\"...", TargetPlugin);

		// Fake the click on "Save"
		PostMessageA(MainWindow, WM_COMMAND, 40127, 0);
	}

	void OnSaveCompleted()
	{
		if (!Enabled || SaveCompleted)
			return;

		SaveCompleted = true;
		SetEvent(SaveCompletedEvent);

		// hk_WriteTESInfo runs ON the save thread during "...Save header". Blocking or
		// terminating here would kill the save mid-write. Just note it; the watchdog
		// thread waits for CK's "SAVE COMPLETE" log and exits afterwards.
		LogWindow::Log("[Headless] Save started (active file header written). Waiting for SAVE COMPLETE...");
	}

	void OnSaveLogComplete()
	{
		if (!Enabled || !SaveTriggered)
			return;

		LogWindow::Log("[Headless] Detected save completion from CK.");
		SetEvent(SaveFinishedEvent);
	}

	void Shutdown(int ExitCode)
	{
		if (!Enabled)
			return;

		LogWindow::Log("[Headless] Exiting with code %d.", ExitCode);

		// Give the log a moment to flush
		Sleep(250);

		TerminateProcess(GetCurrentProcess(), ExitCode);
	}

	// Trampoline to the original 0x13A0910 (set at detour registration)
	void (*LoadDialogOpenTrampoline)(void *, const char *, const char *, uint32_t, uint32_t, void *);
	void (*LoadAllFilesTrampoline)(void *, void *);
	void (*LoadFileTrampoline)(void *, uint8_t);
	void (*LoadEntryTrampoline)(uint8_t, void *);
	void (*LoadAllUITrampoline)(void *, uint8_t);
	void (*LoadActiveFileTrampoline)(void *, uint8_t);

	// Hook of 0x13A0910: (rcx=mgr, rdx=title, r8=subtitle, r9d=flags,
	// [rsp+0x20]=dword, [rsp+0x28]=filenameString).
	void hk_LoadDialogOpen(void *Mgr, const char *Title, const char *Subtitle, uint32_t Flags, uint32_t Dword, void *FileListStr)
	{
		LoadDialogOpenTrampoline(Mgr, Title, Subtitle, Flags, Dword, FileListStr);
	}

	// Hook of 0x163A8F0: (rcx=handler, rdx=?) - "load all files in handler".
	void hk_LoadAllFiles(void *Handler, void *Arg2)
	{
		LoadAllFilesTrampoline(Handler, Arg2);
	}

	// Hook of 0x163B920: (rcx=handler, dl=flag) - the big per-file loader.
	void hk_LoadFile(void *Handler, uint8_t Flag)
	{
		LoadFileTrampoline(Handler, Flag);
	}

	// Hook of 0x14245B0: (cl=flag, rdx=ctx) - the runtime-dispatched load entry.
	void hk_LoadEntry(uint8_t Flag, void *Ctx)
	{
		LoadEntryTrampoline(Flag, Ctx);
	}

	// Hook of 0x140AB80: (rcx=handler, dl=flag) - the load-all UI routine.
	void hk_LoadAllUI(void *Handler, uint8_t Flag)
	{
		LoadAllUITrampoline(Handler, Flag);
	}

	// Hook of 0x140A670: the "load active file + masters" routine used by the
	// 0xCA6 progress dialog's task.
	void hk_LoadActiveFile(void *Handler, uint8_t Flag)
	{
		LoadActiveFileTrampoline(Handler, Flag);
	}

	// Hook of 0x1436D60: the "Save Plugin?" gate on the Data dialog's OK path.
	uint8_t (*SavePluginGateTrampoline)();

	// Hook of 0x1436D60: the "Save Plugin?" gate on the Data dialog's OK path.
	// The gate counts visible windows in the main window's UI-tree ancestry and
	// simulates a save hotkey (WM_KEYDOWN) - both fail when the main window is
	// hidden (HideWindow=true), making the gate return 0 and the OK handler bail
	// silently. In headless mode we always want to proceed, so force return 1.
	uint8_t hk_SavePluginGate()
	{
		// Always run the original gate so its side effects (the save-hotkey
		// simulation that drives the dialog close / load start) still happen.
		// If it decides to bail (e.g. because the main window is hidden), override
		// the result to "proceed" in headless mode.
		const uint8_t result = SavePluginGateTrampoline();

		if (Enabled && result == 0)
			return 1;

		return result;
	}
}
