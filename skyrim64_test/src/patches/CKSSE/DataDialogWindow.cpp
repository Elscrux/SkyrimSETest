#include "../../common.h"
#include <CommCtrl.h>
#include <Richedit.h>
#include "ObjectWindow.h"
#include "EditorUI.h"
#include "Headless.h"
#include "LogWindow.h"

namespace DataDialogWindow
{
	constexpr int VisibleGroupId = 0;
	constexpr int FilteredGroupId = 1;

	// Headless automation
	// NOTE: CK's main loop pumps with WaitMessage(), which does NOT wake up for
	// WM_TIMER - only for real input or posted messages. So the automation is
	// driven by a worker thread that posts WM_HEADLESS_TICK to the dialog.
	constexpr UINT WM_HEADLESS_TICK = WM_APP + 0x48EA;
	constexpr int SetAsActiveFileButtonId = 1121;	// CK's real "Set as Active File" handler (0x461 in dialog proc 0x13E25D0)

	DLGPROC OldDataDialogProc;

	static bool ItemMatchesPlugin(HWND ListViewHandle, int Index, const char *PluginName)
	{
		char itemText[MAX_PATH] = {};

		LVITEMA getItem
		{
			.mask = LVIF_TEXT,
			.iItem = Index,
			.iSubItem = 0,
			.pszText = itemText,
			.cchTextMax = static_cast<int>(std::ssize(itemText)),
		};

		if (!ListView_GetItem(ListViewHandle, &getItem))
			return false;

		return _stricmp(itemText, PluginName) == 0;
	}

	// Drives the Data dialog without user interaction:
	// select the target plugin, click "Set as Active File", then confirm with OK.
	static void HeadlessTick(HWND DialogHwnd)
	{
		const int stage = static_cast<int>(GetWindowLongPtrA(DialogHwnd, GWLP_USERDATA));
		HWND pluginListHandle = GetDlgItem(DialogHwnd, UI_DATA_DIALOG_PLUGINLISTVIEW);

		switch (stage)
		{
		case 0:
		{
			const int itemCount = ListView_GetItemCount(pluginListHandle);

			for (int i = 0; i < itemCount; i++)
			{
				if (ItemMatchesPlugin(pluginListHandle, i, Headless::TargetPlugin))
				{
					// The list is multi-select and the first entry is selected by default.
					// Clear all selections first so ONLY the target plugin is selected.
					ListView_SetItemState(pluginListHandle, -1, 0, LVIS_SELECTED);
					ListView_SetItemState(pluginListHandle, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
					ListView_EnsureVisible(pluginListHandle, i, FALSE);

					SetWindowLongPtrA(DialogHwnd, GWLP_USERDATA, 1);
					LogWindow::Log("[Headless] Selected \"%s\" (item %d of %d) in the Data dialog.", Headless::TargetPlugin, i, itemCount);
					return;
				}
			}
			break;
		}
		case 1:
			PostMessageA(DialogHwnd, WM_COMMAND, MAKEWPARAM(SetAsActiveFileButtonId, BN_CLICKED), 0);
			SetWindowLongPtrA(DialogHwnd, GWLP_USERDATA, 2);
			LogWindow::Log("[Headless] Clicked \"Set as Active File\".");
			break;

		case 2:
			SetWindowLongPtrA(DialogHwnd, GWLP_USERDATA, 3);
			Headless::DataDialogAutomationDone = true;
			LogWindow::Log("[Headless] Confirming Data dialog with OK. Loading plugin and masters...");
			PostMessageA(DialogHwnd, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
			break;
		}
	}

	// Worker thread that drives the Data dialog automation by posting
	// WM_HEADLESS_TICK every 250ms until the automation is done. Posted messages
	// wake CK's WaitMessage() pump; WM_TIMER does not.
	static DWORD WINAPI HeadlessTickThread(LPVOID param)
	{
		const HWND dialog = static_cast<HWND>(param);

		// Drive the automation stages.
		while (IsWindow(dialog) && !Headless::DataDialogAutomationDone)
		{
			PostMessageA(dialog, WM_HEADLESS_TICK, 0, 0);
			Sleep(250);
		}

		// After the OK is posted, CK's dialog-close depends on its UI update cycle,
		// which is driven by INPUT events - posted WM_NULL wake-ups reach the proc
		// but do not trigger it (verified: 8 WM_NULLs received, dialog stayed open
		// until the user hovered a CK window). Post input-like WM_MOUSEMOVE events
		// to the dialog until it is destroyed.
		while (IsWindow(dialog))
		{
			PostMessageA(dialog, WM_MOUSEMOVE, 0, MAKELPARAM(10, 10));
			Sleep(100);
		}

		return 0;
	}

	INT_PTR CALLBACK DataDialogProc(HWND DialogHwnd, UINT Message, WPARAM wParam, LPARAM lParam)
	{
		if (Headless::Enabled)
		{
			if (Message == WM_INITDIALOG)
			{
				Headless::DataDialogOpened = true;
				LogWindow::Log("[Headless] Data dialog created (hwnd=%p).", DialogHwnd);
			}
			else if (Message == WM_DESTROY || Message == WM_NCDESTROY)
				LogWindow::Log("[Headless] Data dialog destroyed (msg=%u).", Message);
		}

		if (Message == WM_INITDIALOG)
		{
			// Headless: start driving the dialog BEFORE calling the original proc.
			// The original WM_INITDIALOG handler blocks in a nested message loop
			// while the plugin list populates, so anything after it would never run
			// until user input wakes the pump. Stage 0 tolerates an empty list.
			// Only for the FIRST dialog - CK can re-open the Data dialog on its own
			// (e.g. after a load) and re-running the automation would toggle the
			// active file back off. Subsequent dialogs are cancelled automatically.
			if (Headless::Enabled)
			{
				if (!Headless::DataDialogAutomationDone)
				{
					SetWindowLongPtrA(DialogHwnd, GWLP_USERDATA, 0);
					CloseHandle(CreateThread(nullptr, 0, HeadlessTickThread, DialogHwnd, 0, nullptr));
				}
				else if (Headless::LoadCompleted)
				{
					// During the save phase CK legitimately re-opens Data-style
					// dialogs - leave those alone. Only pre-load re-opens get
					// cancelled (re-running the automation would toggle the
					// active file back off).
					LogWindow::Log("[Headless] Data dialog re-opened after load; leaving it alone.");
				}
				else
				{
					LogWindow::Log("[Headless] CK re-opened the Data dialog after automation; cancelling it.");
					PostMessageA(DialogHwnd, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
				}
			}

			INT_PTR result = OldDataDialogProc(DialogHwnd, Message, wParam, lParam);
			HWND pluginListHandle = GetDlgItem(DialogHwnd, UI_DATA_DIALOG_PLUGINLISTVIEW);

			// Subscribe to notifications when the user types in the filter text box
			SendMessageA(GetDlgItem(DialogHwnd, UI_DATA_DIALOG_FILTERBOX), EM_SETEVENTMASK, 0, ENM_CHANGE);

			// Prevent flickering & adjust width to fit file names
			ListView_SetExtendedListViewStyleEx(pluginListHandle, LVS_EX_DOUBLEBUFFER, LVS_EX_DOUBLEBUFFER);
			ListView_SetColumnWidth(pluginListHandle, 0, 250);

			// Create two separate list view groups: one for default items and one for hidden (filtered) items. This has to be run
			// after WM_INITDIALOG because list views can't have groups with no items present.
			LVGROUP defaultGroup
			{
				.cbSize = sizeof(LVGROUP),
				.mask = LVGF_GROUPID,
				.iGroupId = VisibleGroupId,
			};

			LVGROUP hiddenGroup
			{
				.cbSize = sizeof(LVGROUP),
				.mask = LVGF_GROUPID | LVGF_STATE,
				.iGroupId = FilteredGroupId,
				.stateMask = LVGS_HIDDEN,
				.state = LVGS_HIDDEN,
			};

			ListView_InsertGroup(pluginListHandle, -1, &defaultGroup);
			ListView_InsertGroup(pluginListHandle, -1, &hiddenGroup);

			return result;
		}
		else if (Message == WM_HEADLESS_TICK)
		{
			if (Headless::Enabled)
			{
				HeadlessTick(DialogHwnd);
				return 1;
			}
		}
		else if (Message == WM_COMMAND)
		{
			// Text boxes use WM_COMMAND instead of WM_NOTIFY. Why? Well, who knows.
			if (HIWORD(wParam) == EN_CHANGE && LOWORD(wParam) == UI_DATA_DIALOG_FILTERBOX)
			{
				HWND pluginListHandle = GetDlgItem(DialogHwnd, UI_DATA_DIALOG_PLUGINLISTVIEW);
				char filter[1024] = {};

				GetWindowTextA(reinterpret_cast<HWND>(lParam), filter, static_cast<int>(std::ssize(filter)));

				if (strlen(filter) <= 0)
				{
					// No filtering
					SendMessageA(pluginListHandle, LVM_ENABLEGROUPVIEW, FALSE, 0);
				}
				else
				{
					SendMessageA(pluginListHandle, LVM_ENABLEGROUPVIEW, TRUE, 0);

					// Iterate over each item in the list, compare its file name text, then assign it to the relevant group
					int itemCount = ListView_GetItemCount(pluginListHandle);

					for (int i = 0; i < itemCount; i++)
					{
						char itemText[MAX_PATH] = {};

						LVITEMA getItem
						{
							.mask = LVIF_TEXT,
							.iItem = i,
							.iSubItem = 0,
							.pszText = itemText,
							.cchTextMax = static_cast<int>(std::ssize(itemText)),
						};

						ListView_GetItem(pluginListHandle, &getItem);

						// Case insensitive strstr
						bool isVisible = [&]()
						{
							for (auto c = getItem.pszText; *c != '\0'; c++)
							{
								if (_strnicmp(c, filter, strlen(filter)) == 0)
									return true;
							}

							return false;
						}();

						LVITEMA setItem
						{
							.mask = LVIF_GROUPID,
							.iItem = i,
							.iGroupId = isVisible ? VisibleGroupId : FilteredGroupId,
						};

						ListView_SetItem(pluginListHandle, &setItem);
					}
				}

				return 1;
			}
		}

		return OldDataDialogProc(DialogHwnd, Message, wParam, lParam);
	}
}