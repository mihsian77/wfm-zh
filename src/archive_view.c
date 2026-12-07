#include "main.h"
#include <commctrl.h>
#include <stdlib.h>
#include <string.h>

// 压缩包内容查看：跑 7z l -slt 把列表收进临时文件，解析后列在窗口里，
// 勾选要的条目再用 7z x 带 @listfile 提取。只读，不改包体。

#define AV_ID_LIST            2001
#define AV_ID_EXTRACT_SEL     2002
#define AV_ID_EXTRACT_ALL     2003
#define AV_ID_CLOSE           2004

#define AV_MSG_EXTRACT_DONE   (WM_APP + 90)
#define AV_MAX_ITEMS          20000

extern HINSTANCE globalHInstance;
extern HWND hwndMain;

struct AvItem {
    wchar_t path[MAX_PATH];
    uint64_t size;
    bool isDir;
    wchar_t time[20];
};

struct AvState {
    HWND hwnd;
    HWND hList;
    HWND hBtnSel;
    HWND hBtnAll;
    HWND hBtnClose;
    wchar_t archive[MAX_PATH];
    wchar_t outDir[MAX_PATH];
    wchar_t exe7z[MAX_PATH];
    struct AvItem* items;
    int count;
    bool busy;
};

struct AvJob {
    wchar_t exe7z[MAX_PATH];
    wchar_t archive[MAX_PATH];
    wchar_t outDir[MAX_PATH];
    wchar_t listFile[MAX_PATH];
    HWND notify;
};

static struct AvState* g_av = NULL;

// 与 content_view.c 里的 find7z 是同一批候选，两边改动要一起改
static bool avFind7z(wchar_t* out) {
    out[0] = L'\0';
    if (SearchPathW(NULL, L"7z.exe", NULL, MAX_PATH, out, NULL)) return true;
    if (SearchPathW(NULL, L"7za.exe", NULL, MAX_PATH, out, NULL)) return true;
    static const wchar_t* candidates[] = {
        L"C:\\Program Files\\7-Zip\\7z.exe",
        L"C:\\Program Files (x86)\\7-Zip\\7z.exe",
        L"C:\\7-Zip\\7z.exe",
        L"C:\\opt\\apps\\7-Zip\\7z.exe",
        L"D:\\7-Zip\\7z.exe",
        L"Z:\\opt\\apps\\7-Zip\\7z.exe",
        L"Z:\\opt\\apps\\7-Zip\\7za.exe",
        L"Z:\\7-Zip\\7z.exe",
        L"Z:\\Program Files\\7-Zip\\7z.exe",
        NULL
    };
    for (int i = 0; candidates[i]; i++) {
        if (GetFileAttributesW(candidates[i]) != INVALID_FILE_ATTRIBUTES) {
            wcscpy_s(out, MAX_PATH, candidates[i]);
            return true;
        }
    }
    return false;
}

static void avMakeTempFile(wchar_t* out, const wchar_t* suffix) {
    wchar_t dir[MAX_PATH] = {0};
    GetTempPathW(MAX_PATH, dir);
    swprintf_s(out, MAX_PATH, L"%lsav_%lu.%ls", dir, (unsigned long)GetTickCount(), suffix);
}

// 跑 7z 并把 stdout/stderr 收进 outFile。useUtf8 控制 -sccUTF-8：
// 有的老版本不认这个开关会直接报错，调用方看退出码决定要不要去掉重试
static int avRunCapture(const wchar_t* exe7z, const wchar_t* archive,
                        const wchar_t* args, const wchar_t* outFile, bool useUtf8) {
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut = CreateFileW(outFile, GENERIC_WRITE, FILE_SHARE_READ, &sa,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hOut == INVALID_HANDLE_VALUE) return -1;
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                              OPEN_EXISTING, 0, NULL);

    wchar_t cmdLine[MAX_PATH * 4] = {0};
    swprintf_s(cmdLine, _countof(cmdLine), L"\"%ls\" %ls%ls \"%ls\"",
               exe7z, args, useUtf8 ? L" -sccUTF-8" : L"", archive);

    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hOut;
    si.hStdError = hOut;
    si.hStdInput = hNul != INVALID_HANDLE_VALUE ? hNul : hOut;
    PROCESS_INFORMATION pi = {0};
    int rc = -1;
    if (CreateProcessW(NULL, cmdLine, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                       NULL, NULL, &si, &pi)) {
        DWORD wait = WaitForSingleObject(pi.hProcess, 30000);
        if (wait == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 1);
            rc = -2;
        } else {
            DWORD code = 1;
            GetExitCodeProcess(pi.hProcess, &code);
            rc = (int)code;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(hOut);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
    return rc;
}

static wchar_t* avReadFileAsWide(const wchar_t* path, bool utf8) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == INVALID_FILE_SIZE || sz > 64u * 1024u * 1024u) { CloseHandle(h); return NULL; }
    char* buf = (char*)calloc((size_t)sz + 1, 1);
    if (!buf) { CloseHandle(h); return NULL; }
    DWORD read = 0;
    ReadFile(h, buf, sz, &read, NULL);
    CloseHandle(h);

    int wlen = MultiByteToWideChar(utf8 ? CP_UTF8 : CP_ACP, 0, buf, (int)read, NULL, 0);
    if (wlen <= 0) { free(buf); return NULL; }
    wchar_t* w = (wchar_t*)calloc((size_t)wlen + 1, sizeof(wchar_t));
    if (w) MultiByteToWideChar(utf8 ? CP_UTF8 : CP_ACP, 0, buf, (int)read, w, wlen);
    free(buf);
    return w;
}

// 7z -slt 的条目是一批 "Key = Value" 行，每条从 Path 开始，
// 下一条 Path 或文件尾就是上一条的结束。只取 Path/Size/Folder/Modified
static int avParseSlt(const wchar_t* text, struct AvItem** outItems) {
    if (!text) return 0;
    struct AvItem* items = NULL;
    int count = 0, cap = 0;
    struct AvItem cur;
    memset(&cur, 0, sizeof(cur));
    bool pending = false;

    const wchar_t* p = text;
    while (*p) {
        const wchar_t* eol = p;
        while (*eol && *eol != L'\n' && *eol != L'\r') eol++;

        wchar_t line[MAX_PATH + 96] = {0};
        size_t len = (size_t)(eol - p);
        if (len >= _countof(line)) len = _countof(line) - 1;
        wmemcpy(line, p, len);
        line[len] = L'\0';

        if (wcsncmp(line, L"Path = ", 7) == 0) {
            if (pending && cur.path[0]) {
                if (count == cap) {
                    int nc = cap ? cap * 2 : 256;
                    struct AvItem* ni = (struct AvItem*)realloc(items, (size_t)nc * sizeof(struct AvItem));
                    if (!ni) break;
                    items = ni; cap = nc;
                }
                if (count < AV_MAX_ITEMS) items[count++] = cur;
            }
            memset(&cur, 0, sizeof(cur));
            wcscpy_s(cur.path, MAX_PATH, line + 7);
            pending = true;
        } else if (pending && wcsncmp(line, L"Size = ", 7) == 0) {
            cur.size = (uint64_t)_wtoi64(line + 7);
        } else if (pending && wcsncmp(line, L"Folder = ", 9) == 0) {
            cur.isDir = (line[9] == L'+');
        } else if (pending && wcsncmp(line, L"Modified = ", 11) == 0) {
            wcsncpy_s(cur.time, 20, line + 11, 19);
        }

        if (!*eol) break;
        p = eol + 1;
        while (*p == L'\r' || *p == L'\n') p++;
    }
    if (pending && cur.path[0] && count < AV_MAX_ITEMS) {
        if (count == cap) {
            int nc = cap ? cap + 1 : 1;
            struct AvItem* ni = (struct AvItem*)realloc(items, (size_t)nc * sizeof(struct AvItem));
            if (ni) { items = ni; cap = nc; }
        }
        if (count < cap) items[count++] = cur;
    }

    *outItems = items;
    return count;
}

static void avFormatSize(uint64_t sz, wchar_t* out, int cch) {
    if (sz >= 1024ull * 1024 * 1024)
        swprintf_s(out, cch, L"%.2f GB", (double)sz / (1024.0 * 1024 * 1024));
    else if (sz >= 1024ull * 1024)
        swprintf_s(out, cch, L"%.1f MB", (double)sz / (1024.0 * 1024));
    else if (sz >= 1024)
        swprintf_s(out, cch, L"%.1f KB", (double)sz / 1024.0);
    else
        swprintf_s(out, cch, L"%llu B", (unsigned long long)sz);
}

static void avFillList(struct AvState* st) {
    for (int i = 0; i < st->count; i++) {
        wchar_t sz[32] = {0};
        if (!st->items[i].isDir) avFormatSize(st->items[i].size, sz, 32);

        LVITEMW it;
        memset(&it, 0, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = st->items[i].path;
        ListView_InsertItem(st->hList, &it);
        ListView_SetItemText(st->hList, i, 1, sz);
        ListView_SetItemText(st->hList, i, 2, st->items[i].time);
    }
}

// 拼 @listfile：勾选的（没勾就用高亮的）条目逐行写 UTF-8
static bool avBuildListFile(struct AvState* st, const wchar_t* listFile, int* outCount) {
    *outCount = 0;
    HANDLE h = CreateFileW(listFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    // 只要列表里存在勾选项，就严格按勾选来；一项没勾才退回按高亮行
    bool anyChecked = false;
    for (int i = 0; i < st->count; i++) {
        if (ListView_GetCheckState(st->hList, i) != 0) { anyChecked = true; break; }
    }

    for (int i = 0; i < st->count; i++) {
        bool picked = anyChecked
            ? (ListView_GetCheckState(st->hList, i) != 0)
            : (ListView_GetItemState(st->hList, i, LVIS_SELECTED) == LVIS_SELECTED);
        if (!picked) continue;

        int need = WideCharToMultiByte(CP_UTF8, 0, st->items[i].path, -1, NULL, 0, NULL, NULL);
        if (need <= 1) continue;
        char* mb = (char*)calloc((size_t)need, 1);
        if (!mb) continue;
        WideCharToMultiByte(CP_UTF8, 0, st->items[i].path, -1, mb, need, NULL, NULL);
        DWORD wrote = 0;
        WriteFile(h, mb, (DWORD)strlen(mb), &wrote, NULL);
        WriteFile(h, "\r\n", 2, &wrote, NULL);
        free(mb);
        (*outCount)++;
    }
    CloseHandle(h);
    return (*outCount) > 0;
}

static DWORD WINAPI avExtractThread(LPVOID param) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    struct AvJob* j = (struct AvJob*)param;

    wchar_t logFile[MAX_PATH] = {0};
    avMakeTempFile(logFile, L"log");
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut = CreateFileW(logFile, GENERIC_WRITE, FILE_SHARE_READ, &sa,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    wchar_t cmdLine[MAX_PATH * 5] = {0};
    swprintf_s(cmdLine, _countof(cmdLine), L"\"%ls\" x -y -scsUTF-8 -o\"%ls\" \"%ls\" @\"%ls\"",
               j->exe7z, j->outDir, j->archive, j->listFile);

    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hOut != INVALID_HANDLE_VALUE ? hOut : NULL;
    si.hStdError = hOut != INVALID_HANDLE_VALUE ? hOut : NULL;
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &sa, OPEN_EXISTING, 0, NULL);
    si.hStdInput = hNul;
    if (hOut == INVALID_HANDLE_VALUE) si.dwFlags = STARTF_USESHOWWINDOW;

    bool ok = false;
    PROCESS_INFORMATION pi = {0};
    if (CreateProcessW(NULL, cmdLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        DWORD wait = WaitForSingleObject(pi.hProcess, 30 * 60 * 1000);
        if (wait == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 1);
        } else {
            DWORD code = 1;
            GetExitCodeProcess(pi.hProcess, &code);
            ok = (code == 0);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    DeleteFileW(logFile);
    DeleteFileW(j->listFile);
    HWND notify = j->notify;
    free(j);

    if (notify) PostMessageW(notify, AV_MSG_EXTRACT_DONE, ok ? 1 : 0, 0);
    return 0;
}

static void avSetBusy(struct AvState* st, bool busy) {
    st->busy = busy;
    EnableWindow(st->hBtnSel, !busy);
    EnableWindow(st->hBtnAll, !busy);
    EnableWindow(st->hBtnClose, !busy);
    if (!busy) SetWindowTextW(st->hwnd, lc_str.archive_title);
}

static void avStartExtract(struct AvState* st) {
    if (st->busy) return;
    wchar_t listFile[MAX_PATH] = {0};
    avMakeTempFile(listFile, L"lst");
    int picked = 0;
    if (!avBuildListFile(st, listFile, &picked)) {
        DeleteFileW(listFile);
        MessageBoxW(st->hwnd, lc_str.archive_nothing_selected, lc_str.archive_title,
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    struct AvJob* j = (struct AvJob*)calloc(1, sizeof(struct AvJob));
    if (!j) { DeleteFileW(listFile); return; }
    wcscpy_s(j->exe7z, MAX_PATH, st->exe7z);
    wcscpy_s(j->archive, MAX_PATH, st->archive);
    wcscpy_s(j->outDir, MAX_PATH, st->outDir);
    wcscpy_s(j->listFile, MAX_PATH, listFile);
    j->notify = st->hwnd;

    avSetBusy(st, true);
    wchar_t t[MAX_PATH * 2] = {0};
    swprintf_s(t, _countof(t), L"%ls - %ls", lc_str.archive_title, lc_str.archive_extracting);
    SetWindowTextW(st->hwnd, t);

    HANDLE h = CreateThread(NULL, 0, avExtractThread, j, 0, NULL);
    if (h) CloseHandle(h);
    else {
        free(j);
        DeleteFileW(listFile);
        avSetBusy(st, false);
    }
}

static void avLayout(struct AvState* st) {
    RECT rc;
    GetClientRect(st->hwnd, &rc);
    int w = rc.right, h = rc.bottom;
    int bh = 30, pad = 8;
    int listH = h - pad * 3 - bh;
    if (listH < 60) listH = 60;
    SetWindowPos(st->hList, NULL, pad, pad, w - pad * 2, listH, SWP_NOZORDER);

    int bw = 116;
    int x = w - pad - bw;
    SetWindowPos(st->hBtnClose, NULL, x, h - pad - bh + 2, bw, bh - 4, SWP_NOZORDER);
    x -= bw + 8;
    SetWindowPos(st->hBtnAll, NULL, x, h - pad - bh + 2, bw, bh - 4, SWP_NOZORDER);
    x -= bw + 8;
    SetWindowPos(st->hBtnSel, NULL, x, h - pad - bh + 2, bw, bh - 4, SWP_NOZORDER);
}

static LRESULT CALLBACK AvWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    struct AvState* st = g_av;
    switch (msg) {
        case WM_CREATE: {
            st->hwnd = hwnd;
            st->hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL,
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS,
                0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)AV_ID_LIST, globalHInstance, NULL);
            ListView_SetExtendedListViewStyle(st->hList,
                LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
            SendMessageW(st->hList, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);

            LVCOLUMNW col;
            memset(&col, 0, sizeof(col));
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = lc_str.name; col.cx = 320;
            ListView_InsertColumn(st->hList, 0, &col);
            col.pszText = lc_str.size; col.cx = 96;
            ListView_InsertColumn(st->hList, 1, &col);
            col.pszText = lc_str.date; col.cx = 136;
            ListView_InsertColumn(st->hList, 2, &col);

            st->hBtnSel = CreateWindowW(L"BUTTON", lc_str.archive_extract_sel,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd,
                (HMENU)(INT_PTR)AV_ID_EXTRACT_SEL, globalHInstance, NULL);
            st->hBtnAll = CreateWindowW(L"BUTTON", lc_str.archive_extract_all,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd,
                (HMENU)(INT_PTR)AV_ID_EXTRACT_ALL, globalHInstance, NULL);
            st->hBtnClose = CreateWindowW(L"BUTTON", lc_str.cancel,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hwnd,
                (HMENU)(INT_PTR)AV_ID_CLOSE, globalHInstance, NULL);
            avFillList(st);
            avLayout(st);
            break;
        }
        case WM_SIZE:
            if (st && st->hList) avLayout(st);
            break;
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == AV_ID_EXTRACT_SEL) {
                avStartExtract(st);
            } else if (id == AV_ID_EXTRACT_ALL) {
                for (int i = 0; i < st->count; i++) ListView_SetCheckState(st->hList, i, TRUE);
                avStartExtract(st);
            } else if (id == AV_ID_CLOSE) {
                if (st->busy) {
                    MessageBoxW(hwnd, lc_str.archive_extracting, lc_str.archive_title,
                                MB_OK | MB_ICONINFORMATION);
                    break;
                }
                DestroyWindow(hwnd);
            }
            break;
        }
        case AV_MSG_EXTRACT_DONE: {
            if (!st) break;
            avSetBusy(st, false);
            MessageBoxW(hwnd, wParam ? lc_str.archive_extract_done : lc_str.archive_read_failed,
                        lc_str.archive_title, MB_OK | (wParam ? MB_ICONINFORMATION : MB_ICONWARNING));
            if (IsWindow(hwnd)) DestroyWindow(hwnd);
            break;
        }
        case WM_CLOSE:
            if (st && st->busy) {
                MessageBoxW(hwnd, lc_str.archive_extracting, lc_str.archive_title,
                            MB_OK | MB_ICONINFORMATION);
                break;
            }
            DestroyWindow(hwnd);
            break;
        case WM_DESTROY:
            if (hwndMain) EnableWindow(hwndMain, TRUE);
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool avRegisterWindowClass(void) {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = AvWndProc;
    wc.hInstance = globalHInstance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"WFM_ARCHIVE_VIEW";
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    if (!RegisterClassExW(&wc)) return false;
    done = true;
    return true;
}

void showArchiveContents(HWND parent, const wchar_t* archivePath, const wchar_t* outDir) {
    if (!archivePath || !archivePath[0]) return;
    if (!avRegisterWindowClass()) return;

    wchar_t exe7z[MAX_PATH] = {0};
    if (!avFind7z(exe7z)) {
        MessageBoxW(parent, lc_str.err_7z_missing, lc_str.archive_title, MB_OK | MB_ICONERROR);
        return;
    }

    // 先出列表。-sccUTF-8 有的老版本不认，失败就去掉重试，按本地代码页解
    wchar_t listFile[MAX_PATH] = {0};
    avMakeTempFile(listFile, L"txt");
    int rc = avRunCapture(exe7z, archivePath, L"l -ba -slt", listFile, true);
    bool utf8 = true;
    if (rc != 0) {
        utf8 = false;
        rc = avRunCapture(exe7z, archivePath, L"l -ba -slt", listFile, false);
    }
    if (rc != 0) {
        DeleteFileW(listFile);
        MessageBoxW(parent, lc_str.archive_read_failed, lc_str.archive_title, MB_OK | MB_ICONWARNING);
        return;
    }

    wchar_t* text = avReadFileAsWide(listFile, utf8);
    DeleteFileW(listFile);
    if (!text) {
        MessageBoxW(parent, lc_str.archive_read_failed, lc_str.archive_title, MB_OK | MB_ICONWARNING);
        return;
    }

    struct AvItem* items = NULL;
    int count = avParseSlt(text, &items);
    free(text);
    bool truncated = (count >= AV_MAX_ITEMS);
    if (count <= 0) {
        free(items);
        MessageBoxW(parent, lc_str.archive_read_failed, lc_str.archive_title, MB_OK | MB_ICONWARNING);
        return;
    }

    struct AvState st;
    memset(&st, 0, sizeof(st));
    wcscpy_s(st.archive, MAX_PATH, archivePath);
    wcscpy_s(st.exe7z, MAX_PATH, exe7z);
    if (outDir && outDir[0]) {
        wcscpy_s(st.outDir, MAX_PATH, outDir);
    } else {
        wcscpy_s(st.outDir, MAX_PATH, archivePath);
        wchar_t* slash = wcsrchr(st.outDir, L'\\');
        if (slash) *slash = L'\0';
    }
    st.items = items;
    st.count = count;

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int w = sw > 900 ? 720 : sw - 60;
    if (w < 420) w = 420;
    int h = sh > 900 ? 560 : sh - 120;
    if (h < 320) h = 320;

    RECT pr;
    if (parent && IsWindow(parent)) GetWindowRect(parent, &pr);
    else { pr.left = 0; pr.top = 0; pr.right = sw; pr.bottom = sh; }
    int x = pr.left + ((pr.right - pr.left) - w) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - h) / 2;

    if (truncated) {
        MessageBoxW(parent, lc_str.archive_truncated, lc_str.archive_title,
                    MB_OK | MB_ICONINFORMATION);
    }

    g_av = &st;
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT,
        L"WFM_ARCHIVE_VIEW", lc_str.archive_title,
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        x, y, w, h, parent, NULL, globalHInstance, NULL);
    if (!hwnd) { g_av = NULL; free(items); return; }

    if (parent) EnableWindow(parent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (IsWindow(hwnd) && GetMessageW(&msg, NULL, 0, 0)) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    g_av = NULL;
    free(items);
    if (parent) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }
    navigateRefresh();
}
