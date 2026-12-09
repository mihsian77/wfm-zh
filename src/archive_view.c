#include "main.h"
#include <commctrl.h>
#include <stdlib.h>
#include <string.h>

// 压缩包内容查看：跑 7z l -slt 把列表收进临时文件，解析后列在窗口里，
// 勾选要的条目再用 7z x 带 @listfile 提取。只读，不改包体。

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

struct AvJob {
    wchar_t exe7z[MAX_PATH];
    wchar_t archive[MAX_PATH];
    wchar_t outDir[MAX_PATH];
    wchar_t listFile[MAX_PATH];
    HWND notify;
};

extern struct FileNode* currPathFileNode;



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

static DWORD WINAPI avExtractThread(LPVOID param) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    struct AvJob* j = (struct AvJob*)param;

    wchar_t logFile[MAX_PATH] = {0};
    avMakeTempFile(logFile, L"log");
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut = CreateFileW(logFile, GENERIC_WRITE, FILE_SHARE_READ, &sa,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    wchar_t cmdLine[MAX_PATH * 5] = {0};
    if (j->listFile[0])
        swprintf_s(cmdLine, _countof(cmdLine), L"\"%ls\" x -y -scsUTF-8 -o\"%ls\" \"%ls\" @\"%ls\"",
                   j->exe7z, j->outDir, j->archive, j->listFile);
    else
        swprintf_s(cmdLine, _countof(cmdLine), L"\"%ls\" x -y -scsUTF-8 -o\"%ls\" \"%ls\"",
                   j->exe7z, j->outDir, j->archive);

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
    if (j->listFile[0]) DeleteFileW(j->listFile);
    HWND notify = j->notify;
    free(j);

    if (notify) PostMessageW(notify, AV_MSG_EXTRACT_DONE, ok ? 1 : 0, 0);
    return 0;
}


// ============ 虚拟目录式进包浏览 ============
// 包当目录逛：列表数据来自一次 7z l 全量缓存，子项按当前虚拟子目录过滤现造。
// 节点的 isArch 置位后，buildChildNodes 自动转到 avBuildChildren，
// 上层导航/列表代码不用知道自己在包里。

static struct AvItem* g_cache = NULL;
static int g_cacheCount = 0;
static wchar_t g_cacheZip[MAX_PATH] = {0};

bool avIsVirtual(const struct FileNode* node) {
    return node && node->isArch;
}

// 与 content_view.c 的 isArchiveExt 同一份后缀表，改动要一起改
bool avIsArchiveExt(const wchar_t* path) {
    if (!path) return false;
    static const wchar_t* exts[] = {
        L"zip", L"7z", L"rar", L"tar", L"gz", L"bz2", L"xz", L"zst",
        L"tgz", L"tbz2", L"txz", L"iso", L"cab", L"lzh", L"arj", NULL
    };
    const wchar_t* dot = wcsrchr(path, L'.');
    if (!dot) return false;
    for (int i = 0; exts[i]; i++) {
        if (_wcsicmp(dot + 1, exts[i]) == 0) return true;
    }
    return false;
}

// 7z 的 Modified 形如 "2024-01-02 03:04:05"，解析失败就留空时间
static void avParseTime(const wchar_t* t, FILETIME* out) {
    memset(out, 0, sizeof(FILETIME));
    if (!t || !t[0]) return;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (swscanf(t, L"%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return;
    SYSTEMTIME st = {0};
    st.wYear = (WORD)y; st.wMonth = (WORD)mo; st.wDay = (WORD)d;
    st.wHour = (WORD)h; st.wMinute = (WORD)mi; st.wSecond = (WORD)se;
    SystemTimeToFileTime(&st, out);
}

// 包根的 name 就是包全路径，往上走到头就是
static struct FileNode* avRootOf(struct FileNode* n) {
    while (n && n->parent) n = n->parent;
    return n;
}

// 节点在包内的相对路径（不含包根），包根自身返回空串
static void avRelPath(struct FileNode* n, wchar_t* out, int cch) {
    out[0] = L'\0';
    struct FileNode* root = avRootOf(n);
    if (!root || n == root) return;
    const int MAXD = 32;
    struct FileNode* segs[MAXD];
    int depth = 0;
    for (struct FileNode* cur = n; cur && cur != root && depth < MAXD; cur = cur->parent)
        segs[depth++] = cur;
    for (int i = depth - 1; i >= 0; i--) {
        if (out[0]) wcsncat_s(out, cch, L"\\", _TRUNCATE);
        wcsncat_s(out, cch, segs[i]->name, _TRUNCATE);
    }
}

// 列表缓存：同一个包只跑一次 7z l
static bool avLoadCache(const wchar_t* zip) {
    if (g_cache && _wcsicmp(g_cacheZip, zip) == 0) return true;
    wchar_t exe7z[MAX_PATH] = {0};
    if (!avFind7z(exe7z)) return false;

    wchar_t listFile[MAX_PATH] = {0};
    avMakeTempFile(listFile, L"txt");
    // -sccUTF-8 有的老版本不认，失败就去掉重试，按本地代码页解
    int rc = avRunCapture(exe7z, zip, L"l -ba -slt", listFile, true);
    bool utf8 = true;
    if (rc != 0) {
        utf8 = false;
        rc = avRunCapture(exe7z, zip, L"l -ba -slt", listFile, false);
    }
    if (rc != 0) { DeleteFileW(listFile); return false; }

    wchar_t* text = avReadFileAsWide(listFile, utf8);
    DeleteFileW(listFile);
    if (!text) return false;

    free(g_cache);
    g_cache = NULL;
    g_cacheCount = avParseSlt(text, &g_cache);
    free(text);
    wcscpy_s(g_cacheZip, MAX_PATH, zip);
    return g_cacheCount > 0;
}

bool avBuildChildren(struct FileNode* parent) {
    if (!parent || !parent->isArch) return false;
    freeChildNodes(parent);
    struct FileNode* root = avRootOf(parent);
    if (!root || !avLoadCache(root->name)) return false;

    wchar_t sub[MAX_PATH] = {0};
    avRelPath(parent, sub, MAX_PATH);
    size_t subLen = wcslen(sub);

    for (int i = 0; i < g_cacheCount; i++) {
        // 路径分隔符归一成反斜杠
        wchar_t ep[MAX_PATH] = {0};
        wcsncpy_s(ep, MAX_PATH, g_cache[i].path, _TRUNCATE);
        for (wchar_t* q = ep; *q; q++) if (*q == L'/') *q = L'\\';

        const wchar_t* rest = ep;
        if (subLen > 0) {
            if (_wcsnicmp(ep, sub, subLen) != 0 || ep[subLen] != L'\\') continue;
            rest = ep + subLen + 1;
        }
        if (!rest[0]) continue;   // 目录自身的条目

        const wchar_t* sep = wcschr(rest, L'\\');
        if (sep) {
            // 中间层目录：同名只建一次
            wchar_t dirName[MAX_PATH] = {0};
            size_t nlen = (size_t)(sep - rest);
            if (nlen >= MAX_PATH) nlen = MAX_PATH - 1;
            wmemcpy(dirName, rest, nlen);
            struct FileNode* c = parent->children;
            while (c) {
                if (c->type == TYPE_DIR && _wcsicmp(c->name, dirName) == 0) break;
                c = c->sibling;
            }
            if (!c) makeVirtualNode(dirName, TYPE_DIR, parent, 0, NULL);
        } else {
            FILETIME ft;
            avParseTime(g_cache[i].time, &ft);
            makeVirtualNode(rest, g_cache[i].isDir ? TYPE_DIR : TYPE_FILE,
                            parent, g_cache[i].size, &ft);
        }
    }
    return true;
}

void avBrowseArchive(const wchar_t* zipPath) {
    if (!zipPath || !zipPath[0]) return;
    if (!avLoadCache(zipPath)) {
        wchar_t exe7z[MAX_PATH] = {0};
        if (!avFind7z(exe7z))
            MessageBoxW(hwndMain, lc_str.err_7z_missing, lc_str.archive_title, MB_OK | MB_ICONERROR);
        else
            MessageBoxW(hwndMain, lc_str.archive_read_failed, lc_str.archive_title, MB_OK | MB_ICONWARNING);
        return;
    }

    struct FileNode* root = makeVirtualNode(zipPath, TYPE_DIR, NULL, 0, NULL);
    setCurrPathFileNode(root);   // 只留副本，临时根用完就拆
    freeChildNodes(root);
    free(root->name);
    free(root);
    navigateRefresh();
}

// 通知窗口：提取在工作线程跑，完成后往这里投结果
static HWND g_notify = NULL;

static LRESULT CALLBACK avNotifyProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == AV_MSG_EXTRACT_DONE) {
        MessageBoxW(hwndMain,
                    wParam ? lc_str.archive_extract_done : lc_str.archive_read_failed,
                    lc_str.archive_title, MB_OK | (wParam ? MB_ICONINFORMATION : MB_ICONWARNING));
        navigateRefresh();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND avNotifyWindow(void) {
    if (g_notify && IsWindow(g_notify)) return g_notify;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = avNotifyProc;
        wc.hInstance = globalHInstance;
        wc.lpszClassName = L"WFM_AV_NOTIFY";
        if (!RegisterClassExW(&wc)) return NULL;
        registered = true;
    }
    g_notify = CreateWindowExW(0, L"WFM_AV_NOTIFY", L"", WS_OVERLAPPED,
                               0, 0, 0, 0, HWND_MESSAGE, NULL, globalHInstance, NULL);
    return g_notify;
}

// 把选中条目展开成包内条目路径写进 @listfile；目录展开整棵子树
static bool avWriteListFile(struct FileNode** nodes, int count, const wchar_t* listFile) {
    HANDLE h = CreateFileW(listFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    int written = 0;

    for (int i = 0; i < count; i++) {
        wchar_t rel[MAX_PATH] = {0};
        avRelPath(nodes[i], rel, MAX_PATH);
        if (!rel[0]) continue;

        if (nodes[i]->type == TYPE_DIR) {
            // 子树：从缓存里挑同前缀的条目
            wchar_t prefix[MAX_PATH + 2] = {0};
            swprintf_s(prefix, MAX_PATH + 2, L"%ls\\", rel);
            size_t plen = wcslen(prefix);
            for (int k = 0; k < g_cacheCount; k++) {
                wchar_t ep[MAX_PATH] = {0};
                wcsncpy_s(ep, MAX_PATH, g_cache[k].path, _TRUNCATE);
                for (wchar_t* q = ep; *q; q++) if (*q == L'/') *q = L'\\';
                if (_wcsnicmp(ep, prefix, plen) != 0) continue;
                int need = WideCharToMultiByte(CP_UTF8, 0, ep, -1, NULL, 0, NULL, NULL);
                if (need <= 1) continue;
                char* mb = (char*)calloc((size_t)need, 1);
                if (!mb) continue;
                WideCharToMultiByte(CP_UTF8, 0, ep, -1, mb, need, NULL, NULL);
                DWORD wrote = 0;
                WriteFile(h, mb, (DWORD)strlen(mb), &wrote, NULL);
                WriteFile(h, "\r\n", 2, &wrote, NULL);
                free(mb);
                written++;
            }
        } else {
            int need = WideCharToMultiByte(CP_UTF8, 0, rel, -1, NULL, 0, NULL, NULL);
            if (need <= 1) continue;
            char* mb = (char*)calloc((size_t)need, 1);
            if (!mb) continue;
            WideCharToMultiByte(CP_UTF8, 0, rel, -1, mb, need, NULL, NULL);
            DWORD wrote = 0;
            WriteFile(h, mb, (DWORD)strlen(mb), &wrote, NULL);
            WriteFile(h, "\r\n", 2, &wrote, NULL);
            free(mb);
            written++;
        }
    }
    CloseHandle(h);
    return written > 0;
}

void avExtractNodes(struct FileNode** nodes, int count) {
    struct FileNode* base = (count > 0 && nodes && nodes[0]) ? nodes[0] : currPathFileNode;
    struct FileNode* root = avRootOf(base);
    if (!root || !root->isArch) return;

    wchar_t zip[MAX_PATH] = {0};
    wcscpy_s(zip, MAX_PATH, root->name);
    wchar_t outDir[MAX_PATH] = {0};
    wcscpy_s(outDir, MAX_PATH, zip);
    wchar_t* slash = wcsrchr(outDir, L'\\');
    if (slash) *slash = L'\0'; else wcscpy_s(outDir, MAX_PATH, L"C:\\");

    wchar_t exe7z[MAX_PATH] = {0};
    if (!avFind7z(exe7z)) {
        MessageBoxW(hwndMain, lc_str.err_7z_missing, lc_str.archive_title, MB_OK | MB_ICONERROR);
        return;
    }

    wchar_t listFile[MAX_PATH] = {0};
    if (count > 0) {
        avMakeTempFile(listFile, L"lst");
        if (!avWriteListFile(nodes, count, listFile)) {
            DeleteFileW(listFile);
            MessageBoxW(hwndMain, lc_str.archive_nothing_selected, lc_str.archive_title,
                        MB_OK | MB_ICONINFORMATION);
            return;
        }
    }

    HWND notify = avNotifyWindow();
    if (!notify) {
        if (listFile[0]) DeleteFileW(listFile);
        return;
    }
    struct AvJob* j = (struct AvJob*)calloc(1, sizeof(struct AvJob));
    if (!j) {
        if (listFile[0]) DeleteFileW(listFile);
        return;
    }
    wcscpy_s(j->exe7z, MAX_PATH, exe7z);
    wcscpy_s(j->archive, MAX_PATH, zip);
    wcscpy_s(j->outDir, MAX_PATH, outDir);
    wcscpy_s(j->listFile, MAX_PATH, listFile);
    j->notify = notify;

    HANDLE h = CreateThread(NULL, 0, avExtractThread, j, 0, NULL);
    if (h) CloseHandle(h);
    else {
        free(j);
        if (listFile[0]) DeleteFileW(listFile);
    }
}

void avExtractAndOpen(struct FileNode* node) {
    if (!node || !node->isArch || node->type != TYPE_FILE) return;
    struct FileNode* root = avRootOf(node);
    if (!root) return;

    wchar_t zip[MAX_PATH] = {0};
    wcscpy_s(zip, MAX_PATH, root->name);
    wchar_t outDir[MAX_PATH] = {0};
    wcscpy_s(outDir, MAX_PATH, zip);
    wchar_t* slash = wcsrchr(outDir, L'\\');
    if (slash) *slash = L'\0'; else wcscpy_s(outDir, MAX_PATH, L"C:\\");

    wchar_t rel[MAX_PATH] = {0};
    avRelPath(node, rel, MAX_PATH);
    if (!rel[0]) return;

    wchar_t exe7z[MAX_PATH] = {0};
    if (!avFind7z(exe7z)) {
        MessageBoxW(hwndMain, lc_str.err_7z_missing, lc_str.archive_title, MB_OK | MB_ICONERROR);
        return;
    }

    // 同步提取单个小文件，提到包所在目录再打开
    wchar_t args[MAX_PATH * 3] = {0};
    swprintf_s(args, MAX_PATH * 3, L"x -y -o\"%ls\" -i!\"%ls\"", outDir, rel);
    wchar_t listFile[MAX_PATH] = {0};
    avMakeTempFile(listFile, L"log");
    int rc = avRunCapture(exe7z, zip, args, listFile, true);
    DeleteFileW(listFile);
    if (rc != 0) {
        MessageBoxW(hwndMain, lc_str.archive_read_failed, lc_str.archive_title, MB_OK | MB_ICONWARNING);
        return;
    }

    wchar_t out[MAX_PATH * 2] = {0};
    swprintf_s(out, MAX_PATH * 2, L"%ls\\%ls", outDir, rel);
    ShellExecuteW(hwndMain, L"open", out, NULL, outDir, SW_SHOW);
}
