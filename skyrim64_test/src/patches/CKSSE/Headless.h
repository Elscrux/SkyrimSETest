#pragma once

#include "../../common.h"

namespace Headless
{
	// True if the CK was launched with a headless automation switch
	extern bool Enabled;

	// Target plugin file name (no path), e.g. "MyMod.esp"
	extern char TargetPlugin[MAX_PATH];

	// Set once the save has completed successfully
	extern bool SaveCompleted;

	// Set once the plugin load has completed
	extern bool LoadCompleted;

	// Set once the Data dialog has been opened by the automation
	extern bool DataDialogOpened;

	// Set once the automation has completed a full select/activate/confirm cycle.
	// CK may re-open the Data dialog on its own (e.g. after a load); re-running
	// the automation then would toggle the active file back off.
	extern bool DataDialogAutomationDone;

	// Set once the save has been triggered via File > Save
	extern bool SaveTriggered;

	// True when headless mode should hide CK's tool windows (Object Window,
	// Cell View, Render Window) so user hover/focus can't perturb the automation.
	extern bool HideToolWindows;

	// Custom messages posted from worker threads to drive the automation on the
	// main window's thread. CK's main loop pumps with WaitMessage(), which does
	// NOT wake up for WM_TIMER - only for real input or posted messages. So all
	// headless automation must be driven by PostMessage, never SetTimer.
	constexpr UINT WM_HEADLESS_HIDE = WM_APP + 0x48EB;
	constexpr UINT WM_HEADLESS_RETRY_DATA = WM_APP + 0x48EC;

	void Initialize();
	void OnMainWindowCreated(HWND MainWindow);
	void HideMainWindow(HWND MainWindow);
	void RetryOpenDataDialog(HWND MainWindow);
	void TriggerSave(HWND MainWindow);
	void OnSaveCompleted();
	void OnSaveLogComplete();
	void OnLoadCompleted();
	void Shutdown(int ExitCode);

	// Debug hook for the 0xCA6 load-dialog opener (0x13A0910). Logs the raw
	// arguments so the direct-load path can be replicated without the Data dialog.
	extern void (*LoadDialogOpenTrampoline)(void *, const char *, const char *, uint32_t, uint32_t, void *);
	void hk_LoadDialogOpen(void *Mgr, const char *Title, const char *Subtitle, uint32_t Flags, uint32_t Dword, void *FileListStr);

	// Debug hooks for the real file loaders. Return addresses reveal how the
	// 0xCA6 progress dialog's task reaches the actual loading code.
	extern void (*LoadAllFilesTrampoline)(void *Handler, void *ProgressStr);
	void hk_LoadAllFiles(void *Handler, void *ProgressStr);

	extern void (*LoadFileTrampoline)(void *Handler, uint8_t Flag);
	void hk_LoadFile(void *Handler, uint8_t Flag);

	// Hook of 0x14245B0: (cl=flag, rdx=ctx) - the runtime-dispatched load entry.
	extern void (*LoadEntryTrampoline)(uint8_t Flag, void *Ctx);
	void hk_LoadEntry(uint8_t Flag, void *Ctx);

	// Hook of 0x140AB80: (rcx=handler, dl=flag) - the load-all UI routine.
	extern void (*LoadAllUITrampoline)(void *Handler, uint8_t Flag);
	void hk_LoadAllUI(void *Handler, uint8_t Flag);

	// Hook of 0x140A670: the "load active file + masters" routine used by the
	// 0xCA6 progress dialog's task.
	extern void (*LoadActiveFileTrampoline)(void *Handler, uint8_t Flag);
	void hk_LoadActiveFile(void *Handler, uint8_t Flag);

	// Hook of 0x1436D60: the "Save Plugin?" gate on the Data dialog's OK path.
	// Returns 1 to proceed with the OK (close + load), 0 to bail. Logging its
	// entry/exit reveals where the headless OK gets stuck.
	extern uint8_t (*SavePluginGateTrampoline)();
	uint8_t hk_SavePluginGate();
}
