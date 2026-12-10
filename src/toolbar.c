#include "main.h"
#include <shellapi.h>

extern HWND hwndMain;

#define TBBUTTON_COMMAND_OFFSET (WM_APP + 100)
#define NUM_BUTTONS 11

struct ToolButton {
    wchar_t* text;
    int bmpId;
    void(*proc)();
    bool separate;
};

// 工具按钮直接发 WM_COMMAND 走主窗口既有命令分支，
// 跟「工具」菜单同一套处理，不另写一份逻辑
static void onToolNotepad(void)  { SendMessage(hwndMain, WM_COMMAND, ID_TOOL_NOTEPAD, 0); }
static void onToolCmd(void)      { SendMessage(hwndMain, WM_COMMAND, ID_TOOL_CMD, 0); }
static void onToolRegedit(void)  { SendMessage(hwndMain, WM_COMMAND, ID_TOOL_REGEDIT, 0); }
static void onToolTaskmgr(void)  { SendMessage(hwndMain, WM_COMMAND, ID_TOOL_TASKMGR, 0); }

struct ToolButton buttons[] = {
    {NULL, 0, &onMenuItemUpClick, true},
    {NULL, 1, &onMenuItemCopyClick, false},
    {NULL, 2, &onMenuItemCutClick, false},
    {NULL, 3, &onMenuItemPasteClick, false},
    {NULL, 4, &onMenuItemDeleteClick, true},
    {NULL, 5, &onMenuItemNewFolderClick, false},
    {NULL, 6, &onMenuItemNewFileClick, true},
    {NULL, 7, &onToolNotepad, false},
    {NULL, 8, &onToolCmd, false},
    {NULL, 9, &onToolRegedit, false},
    {NULL, 10, &onToolTaskmgr, false}
};

static WNDPROC OrigWndProc;

extern HINSTANCE globalHInstance;
extern HWND hwndMain;

HWND hwndToolbar = NULL;

LRESULT CALLBACK ToolbarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_ERASEBKGND && isDarkMode()) {
        // 深色下工具栏空白区垫深色底，图标本身透明底、直接压在深底上清晰可辨
        RECT rc; GetClientRect(hwnd, &rc);
        HBRUSH b = CreateSolidBrush(themeFaceBg());
        FillRect((HDC)wParam, &rc, b); DeleteObject(b);
        return 1;
    }
    return OrigWndProc(hwnd, msg, wParam, lParam);
}

// 按钮不带文字了，系统那套从按钮文字取提示的逻辑就没东西可取，
// 自己建一个 tooltip 控件，按每个按钮的位置挂上去。
static HWND tipWnd = NULL;

static void createButtonTooltips(void) {
    tipWnd = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
                             WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                             0, 0, 0, 0, hwndToolbar, NULL, globalHInstance, NULL);
    if (!tipWnd) return;
    SendMessageW(tipWnd, TTM_SETMAXTIPWIDTH, 0, 400);
    SendMessageW(tipWnd, TTM_SETDELAYTIME, TTDT_INITIAL, MAKELONG(400, 0));

    static TOOLINFOW ti[64];
    int count = (int)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0);
    if (count > 64) count = 64;
    for (int i = 0; i < count; i++) {
        TBBUTTON tb = {0};
        if (!SendMessageW(hwndToolbar, TB_GETBUTTON, i, (LPARAM)&tb)) continue;
        if (tb.fsStyle & BTNS_SEP) continue;
        int idx = (int)tb.idCommand - TBBUTTON_COMMAND_OFFSET;
        if (idx < 0 || idx >= NUM_BUTTONS || !buttons[idx].text) continue;
        RECT rc;
        if (!SendMessageW(hwndToolbar, TB_GETITEMRECT, i, (LPARAM)&rc)) continue;
        ti[i].cbSize = sizeof(TOOLINFOW);
        ti[i].hwnd = hwndToolbar;
        ti[i].uId = (UINT_PTR)tb.idCommand;
        ti[i].uFlags = TTF_SUBCLASS;
        ti[i].rect = rc;
        ti[i].lpszText = buttons[idx].text;
        SendMessageW(tipWnd, TTM_ADDTOOLW, 0, (LPARAM)&ti[i]);
    }
}

// 工具栏自绘：深色下整条垫深色底。深色下按钮只留图标（Wine 画按钮文字固定深色，
// 深底上根本看不清），文字由 toolbarApplyTheme 按主题装上或摘掉。
LRESULT toolbarCustomDraw(NMHDR* nmhdr) {
    LPNMTBCUSTOMDRAW tbcd = (LPNMTBCUSTOMDRAW)nmhdr;
    if (tbcd->nmcd.dwDrawStage == CDDS_PREPAINT) {
        RECT rc; GetClientRect(nmhdr->hwndFrom, &rc);
        HBRUSH b = CreateSolidBrush(themeFaceBg());
        FillRect(tbcd->nmcd.hdc, &rc, b); DeleteObject(b);
    }
    return CDRF_DODEFAULT;
}

static void setButtonTexts(void) {
    buttons[0].text = lc_str.up;
    buttons[1].text = lc_str.copy;
    buttons[2].text = lc_str.cut;
    buttons[3].text = lc_str.paste;
    buttons[4].text = lc_str.delete;
    buttons[5].text = lc_str.new_folder;
    buttons[6].text = lc_str.new_file;
    buttons[7].text = lc_str.tool_notepad;
    buttons[8].text = lc_str.tool_cmd;
    buttons[9].text = lc_str.tool_regedit;
    buttons[10].text = lc_str.tool_taskmgr;
}

void createToolButtons() {
    setButtonTexts();

    SendMessage(hwndToolbar, TB_BUTTONSTRUCTSIZE, (WPARAM)sizeof(TBBUTTON), 0);
    SendMessage(hwndToolbar, TB_SETINDENT, 2, 0);

    HIMAGELIST hImageList = ImageList_Create(16, 16, ILC_COLOR32, NUM_BUTTONS, 0);

    static const int resIds[NUM_BUTTONS] = {
        IDI_UP, IDI_COPY, IDI_CUT, IDI_PASTE, IDI_DELETE,
        IDI_NEW_FOLDER, IDI_NEW_FILE, 0, 0, 0, 0
    };
    // 工具按钮的图标直接从对应 exe 抽，记事本/命令行/注册表/任务管理器各是各的
    static const wchar_t* exeNames[NUM_BUTTONS] = {
        NULL, NULL, NULL, NULL, NULL, NULL, NULL,
        L"notepad.exe", L"cmd.exe", L"regedit.exe", L"taskmgr.exe"
    };

    for (int i = 0; i < NUM_BUTTONS; i++) {
        HICON hi = NULL;
        if (exeNames[i]) {
            wchar_t path[MAX_PATH] = {0};
            swprintf_s(path, MAX_PATH, L"C:\\windows\\system32\\%ls", exeNames[i]);
            SHFILEINFOW sfi = {0};
            if (SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON))
                hi = sfi.hIcon;
        }
        if (!hi && resIds[i])
            hi = (HICON)LoadImage(globalHInstance, MAKEINTRESOURCE(resIds[i]),
                                  IMAGE_ICON, 16, 16, 0);
        if (hi) {
            ImageList_AddIcon(hImageList, hi);
            DestroyIcon(hi);
        } else {
            ImageList_AddIcon(hImageList, LoadIcon(NULL, IDI_APPLICATION));
        }
    }

    SendMessage(hwndToolbar, TB_SETIMAGELIST, 0, (LPARAM)hImageList);

    TBBUTTON tbbSeparator = {0};
    tbbSeparator.fsStyle = BTNS_SEP;

    TBBUTTON tbButton;
    tbButton.fsState = TBSTATE_ENABLED;
    tbButton.fsStyle = BTNS_BUTTON;

    for (int i = 0, j = 0; i < NUM_BUTTONS; i++, j++) {
        tbButton.iBitmap = buttons[i].bmpId;
        tbButton.idCommand = TBBUTTON_COMMAND_OFFSET + i;
        tbButton.iString = (INT_PTR)buttons[i].text;   // 先按原样式带文字，切浅色/深色时由 toolbarApplyTheme 决定留不留

        SendMessage(hwndToolbar, TB_INSERTBUTTON, j, (LPARAM)&tbButton);

        if (buttons[i].separate) SendMessage(hwndToolbar, TB_INSERTBUTTON, ++j, (LPARAM)&tbbSeparator);
    }   
}

// 浅色下按钮照旧带文字；深色下把文字去掉只留图标，靠 tooltip 说明。
// Wine 画工具栏按钮文字固定用系统的深色，深底上根本看不清，只能这样分。
void toolbarApplyTheme(void) {
    if (!hwndToolbar) return;
    int count = (int)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0);
    for (int i = 0; i < count; i++) {
        TBBUTTON tb = {0};
        if (!SendMessageW(hwndToolbar, TB_GETBUTTON, i, (LPARAM)&tb)) continue;
        if (tb.fsStyle & BTNS_SEP) continue;
        int idx = (int)tb.idCommand - TBBUTTON_COMMAND_OFFSET;
        if (idx < 0 || idx >= NUM_BUTTONS) continue;
        TBBUTTONINFO tbInfo = {0};
        tbInfo.cbSize = sizeof(tbInfo);
        tbInfo.dwMask = TBIF_TEXT;
        LPWSTR label = isDarkMode() ? (LPWSTR)L"" : buttons[idx].text;
        tbInfo.pszText = label;
        tbInfo.cchText = lstrlenW(label);
        SendMessageW(hwndToolbar, TB_SETBUTTONINFO, (WPARAM)tb.idCommand, (LPARAM)&tbInfo);
    }
    InvalidateRect(hwndToolbar, NULL, TRUE);
}

// 切语言后按钮文字和提示都得跟着换，否则还是上一门语言
void toolbarApplyLanguage(void) {
    setButtonTexts();
    toolbarApplyTheme();
    if (!tipWnd) return;
    for (int i = 0; i < NUM_BUTTONS; i++) {
        TOOLINFOW t = {0};
        t.cbSize = sizeof(t);
        t.hwnd = hwndToolbar;
        t.uId = (UINT_PTR)(TBBUTTON_COMMAND_OFFSET + i);
        t.lpszText = buttons[i].text;
        SendMessageW(tipWnd, TTM_UPDATETIPTEXTW, 0, (LPARAM)&t);
    }
}

void createToolbar() {
    hwndToolbar = CreateWindowEx(0, TOOLBARCLASSNAME, NULL, WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_VISIBLE | TBSTYLE_FLAT | CCS_NORESIZE, 
                                 0, 0, 0, 0, hwndMain, NULL, globalHInstance, NULL);
    SendMessage(hwndToolbar, WM_SETFONT, (WPARAM)getUIFont(), TRUE);
    createToolButtons();
    createButtonTooltips();

    OrigWndProc = (WNDPROC)SetWindowLongPtr(hwndToolbar, GWLP_WNDPROC, (LONG_PTR)ToolbarWndProc);
    toolbarApplyTheme();
    UpdateWindow(hwndToolbar);
}

void toolbarCommand(int command) {
    (buttons[command - TBBUTTON_COMMAND_OFFSET].proc)();
}