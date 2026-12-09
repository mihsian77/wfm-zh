#include "main.h"
#include <commctrl.h>
#include "content_search.h"
#include "input_dialog.h"

// 内容搜索：当前目录递归翻文件内容找关键词。
// 编码不做转换：关键词按 UTF-8 和本地代码页各备一份字节，
// 中文在 UTF-8 和 GBK 文件里都能命中；按字节比较时只折 ASCII 大小写。
// 二进制文件（开头一段里有 NUL 字节）跳过，单文件上限 32MB，目录深度上限 32。

#define CS_MSG_UPDATE   (WM_APP + 91)
#define CS_MSG_DONE     (WM_APP + 92)

#define CS_MAX_RESULTS   5000
#define CS_MAX_HITS_FILE 3
#define CS_MAX_FILE      (32ull * 1024 * 1024)
#define CS_MAX_DEPTH     32

extern HINSTANCE globalHInstance;
extern HWND hwndMain;
extern struct FileNode* currPathFileNode;

struct CsResult {
    wchar_t path[MAX_PATH];     // 完整路径
    wchar_t rel[MAX_PATH];      // 相对搜索根的路径，列表里显示这个
    int line;
    wchar_t preview[120];
};

static struct {
    HWND hwnd, hList, hStatus, hBtnOpen, hBtnClose;
    struct CsResult* results;
    int count;                  // 命中数
    int files;                  // 已看文件数
    volatile bool cancel;
    bool done;
    wchar_t root[MAX_PATH];
    // 关键词的两份字节形态
    char kwUtf8[256];  int kwUtf8Len;
    char kwAcp[256];   int kwAcpLen;
} g_cs;

static unsigned char foldByte(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
}

// 在 buf[s..len) 里找下一处命中（忽略 ASCII 大小写），返回字节偏移或 -1
static int csFindNext(const char* buf, int len, int start, const char* needle, int nlen) {
    if (nlen <= 0) return -1;
    for (int i = start; i + nlen <= len; i++) {
        int k = 0;
        while (k < nlen && foldByte((unsigned char)buf[i + k]) == foldByte((unsigned char)needle[k])) k++;
        if (k == nlen) return i;
    }
    return -1;
}

// 字节串转宽字串预览：先按 UTF-8 试，带非法序列就按本地代码页
static void csBytesToWide(const char* s, int len, wchar_t* out, int cch) {
    out[0] = L'\0';
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, len, NULL, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) { cp = CP_ACP; n = MultiByteToWideChar(cp, 0, s, len, NULL, 0); }
    if (n <= 0) return;
    if (n >= cch) n = cch - 1;
    MultiByteToWideChar(cp, 0, s, len, out, n);
    out[n] = L'\0';
    // 预览里不放控制字符，免得列表画花
    for (int i = 0; out[i]; i++) {
        if (out[i] < L' ' && out[i] != L'\t') out[i] = L' ';
    }
}

// 扫一个文件：命中记 行号+预览，每个文件最多收 CS_MAX_HITS_FILE 条
static void csScanFile(const wchar_t* path, const wchar_t* rel) {
    if (g_cs.count >= CS_MAX_RESULTS) return;

    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (LONGLONG)CS_MAX_FILE) {
        CloseHandle(h);
        return;
    }
    int len = (int)sz.QuadPart;
    char* buf = (char*)malloc((size_t)len + 1);
    if (!buf) { CloseHandle(h); return; }
    DWORD rd = 0;
    ReadFile(h, buf, len, &rd, NULL);
    CloseHandle(h);
    len = (int)rd;
    buf[len] = '\0';

    // 二进制嗅探：开头 8KB 里有 NUL 就当二进制跳过
    int sniff = len < 8192 ? len : 8192;
    bool binary = false;
    for (int i = 0; i < sniff; i++) {
        if (buf[i] == '\0') { binary = true; break; }
    }
    if (binary) { free(buf); return; }

    struct { const char* nd; int nl; } needles[2];
    int nn = 0;
    needles[nn].nd = g_cs.kwUtf8; needles[nn].nl = g_cs.kwUtf8Len; nn++;
    // 两份字节一样（纯 ASCII 关键词）就只备一份
    if (!(g_cs.kwAcpLen == g_cs.kwUtf8Len &&
          memcmp(g_cs.kwAcp, g_cs.kwUtf8, (size_t)g_cs.kwUtf8Len) == 0)) {
        needles[nn].nd = g_cs.kwAcp; needles[nn].nl = g_cs.kwAcpLen; nn++;
    }

    int hits = 0;
    for (int ni = 0; ni < nn && hits < CS_MAX_HITS_FILE; ni++) {
        int pos = 0, line = 1, lineStart = 0;
        while (hits < CS_MAX_HITS_FILE && g_cs.count < CS_MAX_RESULTS && !g_cs.cancel) {
            int m = csFindNext(buf, len, pos, needles[ni].nd, needles[ni].nl);
            if (m < 0) break;

            // 行号从上一处往后数，不回头重扫
            for (int i = pos; i < m; i++) {
                if (buf[i] == '\n') { line++; lineStart = i + 1; }
            }
            int lineEnd = m;
            while (lineEnd < len && buf[lineEnd] != '\n' && buf[lineEnd] != '\r') lineEnd++;

            struct CsResult* r = &g_cs.results[g_cs.count];
            wcscpy_s(r->path, MAX_PATH, path);
            wcscpy_s(r->rel, MAX_PATH, rel);
            r->line = line;
            csBytesToWide(buf + lineStart, lineEnd - lineStart, r->preview, 120);
            g_cs.count++;
            hits++;

            pos = m + needles[ni].nl;
        }
    }
    free(buf);
}

// 递归翻目录。rel 是相对根的目录路径（空串=根）
static void csWalk(const wchar_t* dir, const wchar_t* rel, int depth) {
    if (g_cs.cancel || depth > CS_MAX_DEPTH || g_cs.count >= CS_MAX_RESULTS) return;

    wchar_t pattern[MAX_PATH + 4] = {0};
    swprintf_s(pattern, MAX_PATH + 4, L"%ls\\*", dir);

    WIN32_FIND_DATAW wfd;
    HANDLE h = FindFirstFileW(pattern, &wfd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (g_cs.cancel || g_cs.count >= CS_MAX_RESULTS) break;
        if (wcscmp(wfd.cFileName, L".") == 0 || wcscmp(wfd.cFileName, L"..") == 0) continue;
        if (wfd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;  // 防循环链接

        wchar_t path[MAX_PATH] = {0};
        swprintf_s(path, MAX_PATH, L"%ls\\%ls", dir, wfd.cFileName);
        wchar_t rel2[MAX_PATH] = {0};
        if (rel[0]) swprintf_s(rel2, MAX_PATH, L"%ls\\%ls", rel, wfd.cFileName);
        else wcscpy_s(rel2, MAX_PATH, wfd.cFileName);

        if (wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            csWalk(path, rel2, depth + 1);
        } else {
            g_cs.files++;
            if ((g_cs.files & 0xFF) == 0 && g_cs.hwnd)
                PostMessageW(g_cs.hwnd, CS_MSG_UPDATE, (WPARAM)g_cs.files, 0);
            csScanFile(path, rel2);
        }
    } while (FindNextFileW(h, &wfd));
    FindClose(h);
}

static DWORD WINAPI csThread(LPVOID param) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    csWalk(g_cs.root, L"", 0);
    g_cs.done = true;
    if (g_cs.hwnd) PostMessageW(g_cs.hwnd, CS_MSG_DONE, 0, 0);
    return 0;
}

static void csLayout(void) {
    RECT rc;
    GetClientRect(g_cs.hwnd, &rc);
    int w = rc.right, h = rc.bottom, bh = 30, pad = 8;
    int listH = h - pad * 3 - bh;
    if (listH < 60) listH = 60;
    SetWindowPos(g_cs.hList, NULL, pad, pad, w - pad * 2, listH, SWP_NOZORDER);
    SetWindowPos(g_cs.hStatus, NULL, pad, h - pad - bh + 4, w - pad * 3 - 2 * 116 - 16, bh - 8, SWP_NOZORDER);
    int x = w - pad - 116;
    SetWindowPos(g_cs.hBtnClose, NULL, x, h - pad - bh + 2, 116, bh - 4, SWP_NOZORDER);
    x -= 116 + 8;
    SetWindowPos(g_cs.hBtnOpen, NULL, x, h - pad - bh + 2, 116, bh - 4, SWP_NOZORDER);
}

static void csFillList(void) {
    ListView_DeleteAllItems(g_cs.hList);
    for (int i = 0; i < g_cs.count; i++) {
        LVITEMW it;
        memset(&it, 0, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = g_cs.results[i].rel;
        ListView_InsertItem(g_cs.hList, &it);
        wchar_t lineNo[16] = {0};
        swprintf_s(lineNo, 16, L"%d", g_cs.results[i].line);
        ListView_SetItemText(g_cs.hList, i, 1, lineNo);
        ListView_SetItemText(g_cs.hList, i, 2, g_cs.results[i].preview);
    }
}

static void csOpenSelectedDir(void) {
    int sel = ListView_GetNextItem(g_cs.hList, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= g_cs.count) return;
    wchar_t dir[MAX_PATH] = {0};
    wcscpy_s(dir, MAX_PATH, g_cs.results[sel].path);
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (slash) *slash = L'\0';
    navigateToPath(dir);
}

static LRESULT CALLBACK CsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_cs.hwnd = hwnd;
            g_cs.hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL,
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL,
                0, 0, 10, 10, hwnd, NULL, globalHInstance, NULL);
            ListView_SetExtendedListViewStyle(g_cs.hList,
                LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
            SendMessageW(g_cs.hList, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);

            LVCOLUMNW col;
            memset(&col, 0, sizeof(col));
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = lc_str.name; col.cx = 260;
            ListView_InsertColumn(g_cs.hList, 0, &col);
            col.pszText = lc_str.find_content_line; col.cx = 56;
            ListView_InsertColumn(g_cs.hList, 1, &col);
            col.pszText = lc_str.find_content_text; col.cx = 380;
            ListView_InsertColumn(g_cs.hList, 2, &col);

            g_cs.hStatus = CreateWindowW(L"STATIC", L"",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, hwnd, NULL, globalHInstance, NULL);
            SendMessageW(g_cs.hStatus, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);

            g_cs.hBtnOpen = CreateWindowW(L"BUTTON", lc_str.find_content_open_dir,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd,
                (HMENU)(INT_PTR)1, globalHInstance, NULL);
            g_cs.hBtnClose = CreateWindowW(L"BUTTON", lc_str.cancel,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd,
                (HMENU)(INT_PTR)2, globalHInstance, NULL);
            csLayout();
            {
                wchar_t t[96] = {0};
                swprintf_s(t, 96, lc_str.find_content_searching, 0);
                SetWindowTextW(g_cs.hStatus, t);
            }
            break;
        }
        case WM_SIZE:
            if (g_cs.hList) csLayout();
            break;
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == 1) csOpenSelectedDir();
            else if (id == 2) DestroyWindow(hwnd);
            break;
        }
        case WM_NOTIFY: {
            NMHDR* nm = (NMHDR*)lParam;
            if (nm->hwndFrom == g_cs.hList && nm->code == NM_DBLCLK) {
                int sel = ListView_GetNextItem(g_cs.hList, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < g_cs.count)
                    ShellExecuteW(hwnd, L"open", g_cs.results[sel].path, NULL, NULL, SW_SHOW);
            }
            break;
        }
        case CS_MSG_UPDATE: {
            wchar_t t[96] = {0};
            swprintf_s(t, 96, lc_str.find_content_searching, (int)wParam);
            SetWindowTextW(g_cs.hStatus, t);
            break;
        }
        case CS_MSG_DONE: {
            csFillList();
            wchar_t t[96] = {0};
            if (g_cs.count == 0) {
                wcscpy_s(t, 96, lc_str.find_content_none);
            } else {
                swprintf_s(t, 96, lc_str.find_content_done, g_cs.count, g_cs.files);
            }
            SetWindowTextW(g_cs.hStatus, t);
            break;
        }
        case WM_CLOSE:
            // 停止搜索再关：线程只往静态结构里写，退出前等它收尾
            g_cs.cancel = true;
            DestroyWindow(hwnd);
            break;
        case WM_DESTROY:
            g_cs.hwnd = NULL;
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void csShowDialog(void) {
    // 包内虚拟目录没有真实文件可搜
    if (currPathFileNode && currPathFileNode->isArch) {
        MessageBoxW(hwndMain, lc_str.archive_readonly, lc_str.archive_title,
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (g_cs.hwnd) { SetForegroundWindow(g_cs.hwnd); return; }
    if (!currPathFileNode) return;

    wchar_t* keyword = InputDialog(lc_str.find_content_title, lc_str.find_content_prompt,
                                   L"", true);
    if (!keyword || !keyword[0]) return;

    wchar_t root[MAX_PATH] = {0};
    getFileNodePath(currPathFileNode, root);
    if (!root[0]) return;

    // 静态结构复用：上一轮的结果留到这轮开头才释放，线程退出后不会写到已释放的内存
    free(g_cs.results);
    memset(&g_cs, 0, sizeof(g_cs));
    wcscpy_s(g_cs.root, MAX_PATH, root);

    WideCharToMultiByte(CP_UTF8, 0, keyword, -1, g_cs.kwUtf8, (int)sizeof(g_cs.kwUtf8), NULL, NULL);
    g_cs.kwUtf8Len = (int)strlen(g_cs.kwUtf8);
    WideCharToMultiByte(CP_ACP, 0, keyword, -1, g_cs.kwAcp, (int)sizeof(g_cs.kwAcp), NULL, NULL);
    g_cs.kwAcpLen = (int)strlen(g_cs.kwAcp);
    if (g_cs.kwUtf8Len == 0) return;

    g_cs.results = (struct CsResult*)calloc(CS_MAX_RESULTS, sizeof(struct CsResult));
    if (!g_cs.results) return;

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = CsWndProc;
        wc.hInstance = globalHInstance;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"WFM_CONTENT_SEARCH";
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int w = sw > 900 ? 760 : sw - 60;
    if (w < 420) w = 420;
    int h = sh > 800 ? 520 : sh - 120;
    if (h < 300) h = 300;

    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT,
        L"WFM_CONTENT_SEARCH", lc_str.find_content_title,
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        (sw - w) / 2, (sh - h) / 2, w, h, hwndMain, NULL, globalHInstance, NULL);
    if (!hwnd) return;

    if (hwndMain) EnableWindow(hwndMain, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    HANDLE hThread = CreateThread(NULL, 0, csThread, NULL, 0, NULL);

    MSG msg;
    while (IsWindow(hwnd) && GetMessageW(&msg, NULL, 0, 0)) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    g_cs.cancel = true;
    if (hThread) {
        WaitForSingleObject(hThread, 30000);
        CloseHandle(hThread);
    }
    if (hwndMain) {
        EnableWindow(hwndMain, TRUE);
        SetForegroundWindow(hwndMain);
    }
}
