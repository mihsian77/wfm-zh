#include "main.h"

#define ID_EVENT_PRELOADER 100
#define PRELOADER_PERIOD 120
#define CEILING(x, y) ((x+(y-1))/y)

enum Msg {
    MSG_CLOSE = WM_APP,
    MSG_NAVIGATE_REFRESH,
    MSG_PROGRESS,
    MSG_CONFIRM_OVERWRITE,
    MSG_SHOW_RESULT
};

enum FileAction {
    ACTION_NONE,
    ACTION_DELETE,
    ACTION_COPY,
    ACTION_MOVE,
    ACTION_ISO_EXTRACT
};

// 覆盖确认模式
enum OverwriteMode {
    OVERWRITE_ASK = 0,     // 首次询问
    OVERWRITE_ALL = 1,     // 全部覆盖
    SKIP_ALL = 2,          // 全部跳过
    OVERWRITE_EACH = 3     // 逐个决定
};

// 覆盖确认返回值
#define OVERWRITE_RESULT_ALL    1
#define OVERWRITE_RESULT_SKIP   2
#define OVERWRITE_RESULT_EACH   7
#define OVERWRITE_RESULT_CANCEL 4
#define OVERWRITE_RESULT_ONE_YES 5
#define OVERWRITE_RESULT_ONE_NO  6

struct ActionData {
    enum FileAction action;
    wchar_t** srcPaths;
    int numSrcPaths;
    wchar_t* dstPath;
    bool cancel;
    uint64_t totalBytes;
    uint64_t doneBytes;
    wchar_t currentFile[MAX_PATH];   // 当前正在操作的文件名
    wchar_t** failedFiles;           // 失败的文件列表
    int numFailed;                   // 失败数量
    wchar_t** dstPaths;              // 成功落地的目标路径，粘贴完用来选中
    int numDst;
    int successCount;                // 成功数量
    enum OverwriteMode overwriteMode; // 覆盖模式
};

static HWND hwndDlg;
static HICON preloaderIcons[8] = {0};
static int preloaderIconIndex = 0;
static wchar_t** clipboard = NULL;
static int clipboardSize = 0;
static bool clipboardIsCut = false;
static struct ActionData* actionData = NULL;

// 活动文件操作的进度跟踪。

static struct ActionData* g_activeAction = NULL;
static LONGLONG g_fileLastTransferred = 0;
static int g_lastPct = -1;

static void postProgress() {
    if (!g_activeAction || g_activeAction->totalBytes == 0) return;
    int pct = (int)((g_activeAction->doneBytes * 100) / g_activeAction->totalBytes);
    if (pct > 100) pct = 100;
    if (pct != g_lastPct) {
        g_lastPct = pct;
        PostMessage(hwndDlg, MSG_PROGRESS, (WPARAM)pct, (LPARAM)g_activeAction->currentFile);
    }
}

extern HINSTANCE globalHInstance;
extern HWND hwndMain;

static void animatePreloader() {
    SendDlgItemMessage(hwndDlg, IDC_PRELOADER, STM_SETICON, (WPARAM)preloaderIcons[preloaderIconIndex], 0);
    preloaderIconIndex = (preloaderIconIndex + 1) % 8;
}

void clearClipboard() {
    if (clipboard) {
        for (int i = 0; i < clipboardSize; i++) free(clipboard[i]);
        MEMFREE(clipboard);
    }
    clipboardSize = 0;
}

static void freeActionData() {
    g_activeAction = NULL;
    if (clipboardIsCut) clearClipboard();
    
    if (actionData) {
        if (actionData->action == ACTION_DELETE || actionData->action == ACTION_ISO_EXTRACT) {
            for (int i = 0; i < actionData->numSrcPaths; i++) {
                MEMFREE(actionData->srcPaths[i]);
            }
            
            actionData->numSrcPaths = 0;
            MEMFREE(actionData->srcPaths);
        }
        // 释放失败文件列表
        if (actionData->failedFiles) {
            for (int i = 0; i < actionData->numFailed; i++) {
                MEMFREE(actionData->failedFiles[i]);
            }
            MEMFREE(actionData->failedFiles);
        }
        if (actionData->dstPaths) {
            for (int i = 0; i < actionData->numDst; i++) {
                MEMFREE(actionData->dstPaths[i]);
            }
            MEMFREE(actionData->dstPaths);
        }
        
        MEMFREE(actionData->dstPath);
        MEMFREE(actionData);
    }
}

// 覆盖确认对话框过程（全局选择：全部覆盖/全部跳过/逐个决定/取消）
static INT_PTR CALLBACK OverwriteDialogProc(HWND hwndDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_INITDIALOG: {
            // 动态设置中文文字，避免 resource.rc 编码导致乱码
            SetWindowTextW(hwndDlg, L"确认覆盖");
            SetWindowTextW(GetDlgItem(hwndDlg, IDOW_OVERWRITE_ALL), L"全部覆盖");
            SetWindowTextW(GetDlgItem(hwndDlg, IDOW_SKIP_ALL), L"全部跳过");
            SetWindowTextW(GetDlgItem(hwndDlg, IDOW_EACH), L"逐个决定");
            SetWindowTextW(GetDlgItem(hwndDlg, IDCANCEL), L"取消");
            const wchar_t* filePath = (const wchar_t*)lParam;
            if (filePath) {
                wchar_t msg[512] = {0};
                swprintf_s(msg, 512, L"目标位置已存在同名文件：\n%ls\n\n是否覆盖？", filePath);
                SetWindowTextW(GetDlgItem(hwndDlg, IDC_OVERWRITE_MSG), msg);
            }
            return (INT_PTR)TRUE;
        }
        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case IDOW_OVERWRITE_ALL: EndDialog(hwndDlg, OVERWRITE_RESULT_ALL); return (INT_PTR)TRUE;
                case IDOW_SKIP_ALL:      EndDialog(hwndDlg, OVERWRITE_RESULT_SKIP); return (INT_PTR)TRUE;
                case IDOW_EACH:          EndDialog(hwndDlg, OVERWRITE_RESULT_EACH); return (INT_PTR)TRUE;
                case IDCANCEL:           EndDialog(hwndDlg, OVERWRITE_RESULT_CANCEL); return (INT_PTR)TRUE;
            }
            break;
        }
    }
    return (INT_PTR)FALSE;
}

INT_PTR CALLBACK FileActionDialogProc(HWND hwndDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    UNREFERENCED_PARAMETER(lParam);

    switch (msg) {
        case WM_INITDIALOG: {
            RECT rect, rect1;
            GetWindowRect(GetParent(hwndDlg), &rect);
            GetClientRect(hwndDlg, &rect1);
            SetWindowPos(hwndDlg, NULL, (rect.right + rect.left) / 2 - (rect1.right - rect1.left) / 2, (rect.bottom + rect.top) / 2 - (rect1.bottom - rect1.top) / 2, 0, 0, SWP_NOZORDER | SWP_NOSIZE);
            
            for (int i = 0; i < 8; i++) {
                preloaderIcons[i] = (HICON)LoadImage(globalHInstance, MAKEINTRESOURCE(IDI_PRELOADER_1 + i), IMAGE_ICON, 64, 64, 0);
            }
            
            SendDlgItemMessage(hwndDlg, IDC_PROGRESS, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
            SendDlgItemMessage(hwndDlg, IDC_PROGRESS, PBM_SETPOS, 0, 0);
            SetWindowText(GetDlgItem(hwndDlg, IDC_CURRENT_FILE), L"");

            HWND hwndLabel = GetDlgItem(hwndDlg, IDC_LABEL);
            switch (actionData->action) {
                case ACTION_DELETE: {
                    SetWindowText(hwndDlg, lc_str.deleting_files);
                    SetWindowText(hwndLabel, lc_str.msg_deleting_files);
                    break;
                }
                case ACTION_COPY: {
                    SetWindowText(hwndDlg, lc_str.copying_files);
                    SetWindowText(hwndLabel, lc_str.msg_copying_files);
                    break;
                }
                case ACTION_MOVE: {
                    SetWindowText(hwndDlg, lc_str.moving_files);
                    SetWindowText(hwndLabel, lc_str.msg_moving_files);
                    break;
                }
                case ACTION_ISO_EXTRACT: {
                    SetWindowText(hwndDlg, lc_str.extracting_files);
                    SetWindowText(hwndLabel, lc_str.msg_extracting_files);
                    break;
                }
                case ACTION_NONE:
                    return (INT_PTR)FALSE;
            }
            SetWindowText(GetDlgItem(hwndDlg, IDCANCEL), lc_str.cancel);
            return (INT_PTR)TRUE;
        }
        case WM_TIMER: {
            if (wParam == ID_EVENT_PRELOADER) animatePreloader();
            break;
        }
        case WM_COMMAND: {
            if (LOWORD(wParam) == IDCANCEL) {
                if (showConfirmDialog(hwndDlg, lc_str.cancel, lc_str.msg_cancel_file_operation)) {
                    actionData->cancel = true;
                }
            }
            break;
        }
        case MSG_CLOSE: {
            // 先把要选中的落点交给视图层，再释放 actionData（那块内存马上就没了）
            if (actionData && (actionData->action == ACTION_COPY || actionData->action == ACTION_MOVE)
                && actionData->numDst > 0) {
                cvSetPendingSelection(actionData->dstPaths, actionData->numDst);
            }
            freeActionData();
            DestroyWindow(hwndDlg);
            hwndDlg = NULL;
            navigateRefresh();
            break;
        }
        case MSG_NAVIGATE_REFRESH: {
            navigateRefresh();
            break;
        }
        case MSG_PROGRESS: {
            if (wParam >= 0) {
                SendDlgItemMessage(hwndDlg, IDC_PROGRESS, PBM_SETPOS, wParam, 0);
            }
            // 更新当前文件名（lParam 传的是文件名指针）
            if (lParam) {
                SetWindowText(GetDlgItem(hwndDlg, IDC_CURRENT_FILE), (const wchar_t*)lParam);
            }
            break;
        }
        case MSG_CONFIRM_OVERWRITE: {
            // 后台线程请求覆盖确认，wParam 是目标文件路径指针
            const wchar_t* dstPath = (const wchar_t*)wParam;
            if (!actionData) return 0;

            if (actionData->overwriteMode == OVERWRITE_ALL) {
                return (INT_PTR)OVERWRITE_RESULT_ALL;
            }
            if (actionData->overwriteMode == SKIP_ALL) {
                return (INT_PTR)OVERWRITE_RESULT_SKIP;
            }
            if (actionData->overwriteMode == OVERWRITE_EACH) {
                // 逐个决定：用 Yes/No 对话框，Yes=覆盖, No=跳过
                // 父窗口用 hwndMain 避免被进度窗遮挡
                wchar_t msg[512] = {0};
                swprintf_s(msg, 512, L"文件已存在：\n%ls\n\n是否覆盖？", dstPath);
                if (showConfirmDialog(hwndMain, L"确认覆盖", msg)) {
                    return (INT_PTR)OVERWRITE_RESULT_ONE_YES;
                }
                return (INT_PTR)OVERWRITE_RESULT_ONE_NO;
            }
            // OVERWRITE_ASK：弹全局选择对话框
            INT_PTR result = DialogBoxParam(globalHInstance, MAKEINTRESOURCE(IDD_OVERWRITE),
                                            hwndDlg, &OverwriteDialogProc, (LPARAM)dstPath);
            if (result == OVERWRITE_RESULT_ALL) {
                actionData->overwriteMode = OVERWRITE_ALL;
            } else if (result == OVERWRITE_RESULT_SKIP) {
                actionData->overwriteMode = SKIP_ALL;
            } else if (result == OVERWRITE_RESULT_EACH) {
                actionData->overwriteMode = OVERWRITE_EACH;
                // 逐个决定模式下，当前这个文件也要问一次
                wchar_t msg[512] = {0};
                swprintf_s(msg, 512, L"文件已存在：\n%ls\n\n是否覆盖？", dstPath);
                if (showConfirmDialog(hwndDlg, L"确认覆盖", msg)) {
                    return (INT_PTR)OVERWRITE_RESULT_ONE_YES;
                }
                return (INT_PTR)OVERWRITE_RESULT_ONE_NO;
            }
            return result; // CANCEL 或其他
        }
        case MSG_SHOW_RESULT: {
            // 操作完成，弹汇总提示
            if (actionData) {
                wchar_t msg[1024] = {0};
                if (actionData->numFailed > 0) {
                    int len = swprintf_s(msg, 1024, L"操作完成。成功 %d 个，失败 %d 个。\n\n失败文件：",
                                         actionData->successCount, actionData->numFailed);
                    if (len < 0) len = 0;
                    for (int i = 0; i < actionData->numFailed && len < 900; i++) {
                        const wchar_t* name = wcsrchr(actionData->failedFiles[i], L'\\');
                        name = name ? name + 1 : actionData->failedFiles[i];
                        int w = swprintf_s(msg + len, 1024 - len, L"\n%ls", name);
                        if (w < 0) break;  // 放不下就到这，别让 len 倒退把后面写乱
                        len += w;
                    }
                    MessageBoxW(hwndDlg, msg, L"操作完成", MB_OK | MB_ICONWARNING);
                } else {
                    swprintf_s(msg, 1024, L"操作完成。成功 %d 个文件。", actionData->successCount);
                    MessageBoxW(hwndDlg, msg, L"操作完成", MB_OK | MB_ICONINFORMATION);
                }
            }
            break;
        }
    }

    return (INT_PTR)FALSE;
}

static void extractSingleISOFile(void* handle, bool isCDImage, iso9660_stat_t* isoStat, wchar_t* dstPath) {
    char filename[MAX_PATH] = {0};
    WideCharToMultiByte(CP_ACP, 0, dstPath, -1, filename, MAX_PATH, NULL, NULL);
    
    FILE* outFile = fopen(filename, "wb");
    if (!outFile) return;
    
    const uint32_t isoBlocks = CEILING(isoStat->total_size, ISO_BLOCKSIZE);
    for (int i = 0; i < isoBlocks; i++) {
        char buffer[ISO_BLOCKSIZE] = {0};
        const lsn_t lsn = isoStat->lsn + i;

        if (isCDImage) {
            if (cdio_read_data_sectors((CdIo_t*)handle, buffer, lsn, ISO_BLOCKSIZE, 1) != 0) goto end;
        }
        else if (iso9660_iso_seek_read((iso9660_t*)handle, buffer, lsn, 1) != ISO_BLOCKSIZE) goto end;

        fwrite(buffer, ISO_BLOCKSIZE, 1, outFile);
        if (ferror(outFile)) goto end;
    }
    
    fflush(outFile);
    ftruncate(fileno(outFile), isoStat->total_size);
    
end:    
    if (outFile) fclose(outFile);
}

static void extractAllISOFiles(void* handle, bool isCDImage, char* srcPath, wchar_t* dstPath) {
    CdioISO9660FileList_t* isoFileList = isCDImage ? iso9660_fs_readdir((CdIo_t*)handle, srcPath) : 
                                                     iso9660_ifs_readdir((iso9660_t*)handle, srcPath);
    if (!isoFileList) return;
    
    CdioListNode_t* isoNode;
    char srcName[MAX_PATH] = {0};
    wchar_t dstName[MAX_PATH] = {0};
    char fullSrcPath[MAX_PATH] = {0};
    wchar_t fullDstPath[MAX_PATH] = {0};
    
    int jolietLevel = isCDImage ? cdio_get_joliet_level((CdIo_t*)handle) : iso9660_ifs_get_joliet_level((iso9660_t*)handle);
    
    _CDIO_LIST_FOREACH(isoNode, isoFileList) {
        iso9660_stat_t* isoStat = (iso9660_stat_t*)_cdio_list_node_data(isoNode);
        if (strcmp(isoStat->filename, ".") == 0 || strcmp(isoStat->filename, "..") == 0) continue;
        
        memset(srcName, 0, MAX_PATH);
        iso9660_name_translate_ext(isoStat->filename, srcName, jolietLevel);
        
        joinUnixPaths(srcPath, srcName, fullSrcPath);
        
        MultiByteToWideChar(CP_ACP, 0, srcName, -1, dstName, MAX_PATH);
        joinPaths(dstPath, dstName, fullDstPath);
        
        if (isoStat->type == _STAT_DIR) {
            CreateDirectory(fullDstPath, NULL);
            extractAllISOFiles(handle, isCDImage, fullSrcPath, fullDstPath);
        }
        else if (isoStat->type == _STAT_FILE) {
            extractSingleISOFile(handle, isCDImage, isoStat, fullDstPath);
        }
    }

    iso9660_filelist_free(isoFileList);
}

// ---- Banner File Manager: native copy/move/delete (replaces shell32 SHFileOperation) ----
// Wine 的 shell32 SHFileOperation 复制/移动/删除在 Proton 10.0-4 下会崩溃。WFM 已经

// 跟踪自己的源路径剪贴板 + 目标目录，因此我们不需要 shell

// 语义——直接在 Win32 文件 API 上实现操作以绕过 shell32。


static bool bfmDeletePath(const wchar_t* path);
static void bfmTrashEnforceLimit(void);
static void bfmTrashCompactIndex(void);
static bool bfmCopyPath(const wchar_t* src, const wchar_t* dst);

// CopyFileEx 进度回调：累积当前复制的字节数并将百分比发送到

// 对话框。同时支持取消。（移动/删除在任务循环中报告基于计数的进度。）

static DWORD CALLBACK copyProgress(LARGE_INTEGER TotalFileSize, LARGE_INTEGER TotalBytesTransferred,
        LARGE_INTEGER StreamSize, LARGE_INTEGER StreamBytesTransferred, DWORD dwStreamNumber,
        DWORD dwCallbackReason, HANDLE hSourceFile, HANDLE hDestinationFile, LPVOID lpData) {
    (void)TotalFileSize; (void)StreamSize; (void)StreamBytesTransferred; (void)dwStreamNumber;
    (void)dwCallbackReason; (void)hSourceFile; (void)hDestinationFile; (void)lpData;

    if (g_activeAction && g_activeAction->action == ACTION_COPY) {
        g_activeAction->doneBytes += (TotalBytesTransferred.QuadPart - g_fileLastTransferred);
        g_fileLastTransferred = TotalBytesTransferred.QuadPart;
        postProgress();
    }
    if (g_activeAction && g_activeAction->cancel) return PROGRESS_CANCEL;
    return PROGRESS_CONTINUE;
}

static uint64_t computeFileOrDirSize(const wchar_t* path) {
    DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES) return 0;

    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        WIN32_FILE_ATTRIBUTE_DATA info = {0};
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &info)) {
            LARGE_INTEGER sz;
            sz.LowPart = info.nFileSizeLow;
            sz.HighPart = info.nFileSizeHigh;
            return (uint64_t)sz.QuadPart;
        }
        return 0;
    }

    uint64_t total = 0;
    wchar_t pattern[MAX_PATH] = {0};
    swprintf_s(pattern, MAX_PATH, L"%ls\\*", path);
    WIN32_FIND_DATAW wfd = {0};
    HANDLE h = FindFirstFileW(pattern, &wfd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(wfd.cFileName, L".") == 0 || wcscmp(wfd.cFileName, L"..") == 0) continue;
            wchar_t child[MAX_PATH] = {0};
            swprintf_s(child, MAX_PATH, L"%ls\\%ls", path, wfd.cFileName);
            total += computeFileOrDirSize(child);
        }
        while (FindNextFileW(h, &wfd));
        FindClose(h);
    }
    return total;
}

static uint64_t computeTotalBytes(wchar_t** paths, int count) {
    uint64_t total = 0;
    for (int i = 0; i < count; i++) total += computeFileOrDirSize(paths[i]);
    return total;
}

static bool bfmDeleteDirectory(const wchar_t* dir) {
    wchar_t pattern[MAX_PATH] = {0};
    swprintf_s(pattern, MAX_PATH, L"%ls\\*", dir);

    WIN32_FIND_DATAW wfd = {0};
    HANDLE h = FindFirstFileW(pattern, &wfd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(wfd.cFileName, L".") == 0 || wcscmp(wfd.cFileName, L"..") == 0) continue;
            wchar_t child[MAX_PATH] = {0};
            swprintf_s(child, MAX_PATH, L"%ls\\%ls", dir, wfd.cFileName);
            bfmDeletePath(child);
        }
        while (FindNextFileW(h, &wfd));
        FindClose(h);
    }

    SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
    return RemoveDirectoryW(dir);
}

static bool bfmDeletePath(const wchar_t* path) {
    DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) return bfmDeleteDirectory(path);

    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    return DeleteFileW(path);
}

// ---- 回收站 -----------------------------------------------------------------
// 删除不再直接抹掉：同系统盘的文件先搬到 <windows>\.trash\<日期>\，再往
// index.tsv 记一行原路径，还原时照索引搬回。跨盘不搬（MoveFileW 跨卷会退化成
// 复制加删除，慢还容易中途失败），那部分仍按原来的直接删除，确认框里会提示。

#define TRASH_DIR_NAME L".trash"
#define TRASH_INDEX_NAME L"index.tsv"
// 回收站最多留这么多个日期目录，再多就把最旧的清掉
#define TRASH_MAX_DATE_DIRS 30

static bool bfmTrashRoot(wchar_t* out) {
    // 放用户目录下更合适；Wine 里 USERPROFILE 一般指向 C:\users\<name>，取不到再退回 windows 目录
    wchar_t base[MAX_PATH] = {0};
    if (!GetEnvironmentVariableW(L"USERPROFILE", base, MAX_PATH) || !base[0]) {
        if (!GetWindowsDirectoryW(base, MAX_PATH)) return false;
    }
    if (wcslen(base) + 1 + wcslen(TRASH_DIR_NAME) >= MAX_PATH) return false;
    swprintf_s(out, MAX_PATH, L"%ls\\%ls", base, TRASH_DIR_NAME);
    return true;
}

static wchar_t bfmUpperDrive(wchar_t c) {
    return (c >= L'a' && c <= L'z') ? (wchar_t)(c - 32) : c;
}

static bool bfmSameDrive(const wchar_t* a, const wchar_t* b) {
    if (!a || !b) return false;
    if (a[0] == L'\0' || a[1] != L':' || b[0] == L'\0' || b[1] != L':') return false;
    return bfmUpperDrive(a[0]) == bfmUpperDrive(b[0]);
}

bool bfmIsOnTrashVolume(const wchar_t* path) {
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return false;
    return bfmSameDrive(path, root);
}

bool bfmIsTrashPath(const wchar_t* path) {
    if (!path) return false;
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return false;
    int n = (int)wcslen(root);
    if (n <= 0 || _wcsnicmp(path, root, n) != 0) return false;
    return path[n] == L'\0' || path[n] == L'\\';
}

static void bfmTrashAppendIndex(const wchar_t* origPath, const wchar_t* trashedPath) {
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return;
    wchar_t idx[MAX_PATH] = {0};
    if (wcslen(root) + 1 + wcslen(TRASH_INDEX_NAME) >= MAX_PATH) return;
    swprintf_s(idx, MAX_PATH, L"%ls\\%ls", root, TRASH_INDEX_NAME);

    bool fresh = (GetFileAttributesW(idx) == INVALID_FILE_ATTRIBUTES);
    HANDLE h = CreateFileW(idx, FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;

    DWORD written = 0;
    if (fresh) {
        char bom[2] = { (char)0xFF, (char)0xFE };
        WriteFile(h, bom, 2, &written, NULL);
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[MAX_PATH * 2 + 40] = {0};
    swprintf_s(line, MAX_PATH * 2 + 40,
               L"%04d-%02d-%02d %02d:%02d:%02d\t%ls\t%ls\r\n",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               origPath, trashedPath);
    WriteFile(h, line, (DWORD)(wcslen(line) * sizeof(wchar_t)), &written, NULL);
    CloseHandle(h);
}

static bool bfmMoveToTrash(const wchar_t* path) {
    if (!path || !path[0]) return false;
    // 别把回收站自己搬进回收站，会套娃
    if (bfmIsTrashPath(path)) return false;

    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return false;
    if (!bfmSameDrive(path, root)) return false;

    CreateDirectoryW(root, NULL);
    SYSTEMTIME st;
    GetLocalTime(&st);
    if (wcslen(root) + 12 >= MAX_PATH) return false;
    wchar_t sub[MAX_PATH] = {0};
    swprintf_s(sub, MAX_PATH, L"%ls\\%04d%02d%02d", root, st.wYear, st.wMonth, st.wDay);
    BOOL madeSub = CreateDirectoryW(sub, NULL);

    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    if (!name[0]) { if (madeSub) RemoveDirectoryW(sub); return false; }

    wchar_t dst[MAX_PATH] = {0};
    int n = 0;
    do {
        if (n == 0) {
            if (wcslen(sub) + 1 + wcslen(name) >= MAX_PATH) { if (madeSub) RemoveDirectoryW(sub); return false; }
            swprintf_s(dst, MAX_PATH, L"%ls\\%ls", sub, name);
        } else {
            if (wcslen(sub) + 1 + wcslen(name) + 8 >= MAX_PATH) { if (madeSub) RemoveDirectoryW(sub); return false; }
            swprintf_s(dst, MAX_PATH, L"%ls\\%ls (%d)", sub, name, n);
        }
        n++;
    } while (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES && n < 1000);

    if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES) {
        // 同名撞到 1000 个还没位置，用时间戳兜底，别直接报失败
        if (wcslen(sub) + 1 + wcslen(name) + 16 >= MAX_PATH) { if (madeSub) RemoveDirectoryW(sub); return false; }
        swprintf_s(dst, MAX_PATH, L"%ls\\%ls (%02d%02d%02d%03d)", sub, name,
                   st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    }
    if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES) { if (madeSub) RemoveDirectoryW(sub); return false; }
    if (!MoveFileW(path, dst)) {
        if (madeSub) RemoveDirectoryW(sub);  // 只在目录是空的时候删得掉，不碰别的
        return false;
    }
    bfmTrashAppendIndex(path, dst);
    bfmTrashEnforceLimit();
    return true;
}

// 读整份索引。返回的缓冲调用方自己 free，前面可能带 BOM。
static wchar_t* bfmReadTrashIndex(void) {
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return NULL;
    wchar_t idx[MAX_PATH] = {0};
    if (wcslen(root) + 1 + wcslen(TRASH_INDEX_NAME) >= MAX_PATH) return NULL;
    swprintf_s(idx, MAX_PATH, L"%ls\\%ls", root, TRASH_INDEX_NAME);

    HANDLE h = CreateFileW(idx, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == INVALID_FILE_SIZE || sz < 4) { CloseHandle(h); return NULL; }

    wchar_t* buf = (wchar_t*)calloc((size_t)sz + 8, 1);
    if (!buf) { CloseHandle(h); return NULL; }
    DWORD rd = 0;
    ReadFile(h, buf, sz, &rd, NULL);
    CloseHandle(h);
    return buf;
}

// 索引是 "时间\t原路径\t回收站内路径" 的行文本，横竖都得自己切，不用 wcstok。
static bool bfmTrashLookupOriginal(const wchar_t* trashedPath, wchar_t* origOut) {
    wchar_t* buf = bfmReadTrashIndex();
    if (!buf) return false;
    wchar_t* p = buf;
    if (p[0] == (wchar_t)0xFEFF) p++;

    bool found = false;
    wchar_t* cur = p;
    while (cur && *cur) {
        wchar_t* eol = cur;
        while (*eol && *eol != L'\r' && *eol != L'\n') eol++;
        bool more = (*eol != L'\0');
        wchar_t save = *eol;
        *eol = L'\0';

        wchar_t* t1 = wcschr(cur, L'\t');
        if (t1) {
            *t1 = L'\0';
            wchar_t* t2 = wcschr(t1 + 1, L'\t');
            if (t2) {
                wchar_t* orig = t1 + 1;
                *t2 = L'\0';
                if (_wcsicmp(t2 + 1, trashedPath) == 0 && wcslen(orig) < MAX_PATH) {
                    wcscpy_s(origOut, MAX_PATH, orig);
                    found = true;
                }
            }
        }
        if (found) break;

        *eol = save;
        if (!more) break;
        cur = eol + 1;
        while (*cur == L'\r' || *cur == L'\n') cur++;
    }
    free(buf);
    return found;
}

// 还原成功后把对应那行从索引里去掉，免得索引越积越多脏行
static void bfmTrashRemoveIndexEntry(const wchar_t* trashedPath) {
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return;
    wchar_t idx[MAX_PATH] = {0};
    if (wcslen(root) + 1 + wcslen(TRASH_INDEX_NAME) >= MAX_PATH) return;
    swprintf_s(idx, MAX_PATH, L"%ls\\%ls", root, TRASH_INDEX_NAME);

    wchar_t* buf = bfmReadTrashIndex();
    if (!buf) return;

    size_t total = wcslen(buf) + 2;
    wchar_t* out = calloc(total, sizeof(wchar_t));
    if (!out) { free(buf); return; }
    size_t o = 0;
    out[o++] = (wchar_t)0xFEFF;

    wchar_t* p = buf;
    if (p[0] == (wchar_t)0xFEFF) p++;
    wchar_t* cur = p;
    while (cur && *cur) {
        wchar_t* eol = cur;
        while (*eol && *eol != L'\r' && *eol != L'\n') eol++;
        bool more = (*eol != L'\0');
        wchar_t save = *eol;
        *eol = L'\0';

        // 只丢掉「回收站内路径」那一列对得上的行，其余原样保留
        bool drop = false;
        wchar_t* t1 = wcschr(cur, L'\t');
        if (t1) {
            wchar_t* t2 = wcschr(t1 + 1, L'\t');
            if (t2 && _wcsicmp(t2 + 1, trashedPath) == 0) drop = true;
        }
        if (!drop && o + (size_t)(eol - cur) + 2 < total) {
            wmemcpy(out + o, cur, (size_t)(eol - cur));
            o += (size_t)(eol - cur);
            out[o++] = L'\r';
            out[o++] = L'\n';
        }

        if (!more) break;
        *eol = save;
        cur = eol + 1;
        while (*cur == L'\r' || *cur == L'\n') cur++;
    }
    free(buf);

    HANDLE h = CreateFileW(idx, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(out); return; }
    DWORD written = 0;
    WriteFile(h, out, (DWORD)(o * sizeof(wchar_t)), &written, NULL);
    CloseHandle(h);
    free(out);
}

// 索引里指向的文件已经不在回收站了（外面手动删了、或者被下面的容量清理搬走），
// 这种行留着没用，还原时还会查到一条假路径。顺手清一遍。
static void bfmTrashCompactIndex(void) {
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return;
    wchar_t idx[MAX_PATH] = {0};
    if (wcslen(root) + 1 + wcslen(TRASH_INDEX_NAME) >= MAX_PATH) return;
    swprintf_s(idx, MAX_PATH, L"%ls\\%ls", root, TRASH_INDEX_NAME);

    wchar_t* buf = bfmReadTrashIndex();
    if (!buf) return;

    size_t total = wcslen(buf) + 2;
    wchar_t* out = calloc(total, sizeof(wchar_t));
    if (!out) { free(buf); return; }
    size_t o = 0;
    out[o++] = (wchar_t)0xFEFF;

    int dropped = 0;
    wchar_t* p = buf;
    if (p[0] == (wchar_t)0xFEFF) p++;
    wchar_t* cur = p;
    while (cur && *cur) {
        wchar_t* eol = cur;
        while (*eol && *eol != L'\r' && *eol != L'\n') eol++;
        bool more = (*eol != L'\0');
        wchar_t save = *eol;
        *eol = L'\0';

        bool keep = true;
        wchar_t* t1 = wcschr(cur, L'\t');
        if (t1) {
            wchar_t* t2 = wcschr(t1 + 1, L'\t');
            if (t2 && GetFileAttributesW(t2 + 1) == INVALID_FILE_ATTRIBUTES) {
                keep = false;
                dropped++;
            }
        }
        if (keep && o + (size_t)(eol - cur) + 2 < total) {
            wmemcpy(out + o, cur, (size_t)(eol - cur));
            o += (size_t)(eol - cur);
            out[o++] = L'\r';
            out[o++] = L'\n';
        }
        if (!more) break;
        *eol = save;
        cur = eol + 1;
        while (*cur == L'\r' || *cur == L'\n') cur++;
    }
    free(buf);
    if (dropped == 0) { free(out); return; }

    HANDLE h = CreateFileW(idx, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(out); return; }
    DWORD written = 0;
    WriteFile(h, out, (DWORD)(o * sizeof(wchar_t)), &written, NULL);
    CloseHandle(h);
    free(out);
}

// 日期目录只认 YYYYMMDD 这八个数字，别的目录（用户自己建的）不碰
static bool bfmIsDateDirName(const wchar_t* name) {
    if (!name) return false;
    for (int i = 0; i < 8; i++) {
        if (name[i] < L'0' || name[i] > L'9') return false;
    }
    return name[8] == L'\0';
}

static int bfmCmpFixed9(const void* a, const void* b) {
    return wcscmp((const wchar_t*)a, (const wchar_t*)b);
}

// 日期目录堆太多就把最旧的清掉。名字是 YYYYMMDD，字典序就是时间序
static void bfmTrashEnforceLimit(void) {
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return;
    if (GetFileAttributesW(root) == INVALID_FILE_ATTRIBUTES) return;

    wchar_t pat[MAX_PATH] = {0};
    if (wcslen(root) + 3 >= MAX_PATH) return;
    swprintf_s(pat, MAX_PATH, L"%ls\\*", root);

    wchar_t* names = NULL;
    int n = 0, cap = 0;
    WIN32_FIND_DATAW fd = {0};
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (!bfmIsDateDirName(fd.cFileName)) continue;
        if (n == cap) {
            int newCap = cap ? cap * 2 : 32;
            wchar_t* nn = realloc(names, (size_t)newCap * 9 * sizeof(wchar_t));
            if (!nn) break;
            names = nn;
            cap = newCap;
        }
        wcscpy_s(names + (size_t)n * 9, 9, fd.cFileName);
        n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    if (n <= TRASH_MAX_DATE_DIRS) { free(names); return; }
    qsort(names, (size_t)n, 9 * sizeof(wchar_t), bfmCmpFixed9);

    int excess = n - TRASH_MAX_DATE_DIRS;
    for (int i = 0; i < excess; i++) {
        if (wcslen(root) + 1 + 8 >= MAX_PATH) continue;
        wchar_t p[MAX_PATH] = {0};
        swprintf_s(p, MAX_PATH, L"%ls\\%ls", root, names + (size_t)i * 9);
        bfmDeletePath(p);
    }
    free(names);
    bfmTrashCompactIndex();
}

bool bfmRestoreFromTrash(const wchar_t* trashedPath) {
    wchar_t orig[MAX_PATH] = {0};
    if (!bfmTrashLookupOriginal(trashedPath, orig)) return false;
    if (!orig[0]) return false;
    if (GetFileAttributesW(orig) != INVALID_FILE_ATTRIBUTES) return false;  // 原位已经被占了
    if (!MoveFileW(trashedPath, orig)) return false;
    bfmTrashRemoveIndexEntry(trashedPath);
    return true;
}

bool bfmEmptyTrash(void) {
    wchar_t root[MAX_PATH] = {0};
    if (!bfmTrashRoot(root)) return false;
    if (GetFileAttributesW(root) == INVALID_FILE_ATTRIBUTES) return true;

    // 索引文件最后再删：万一有东西没删掉（被占用之类），
    // 索引还得留着当还原依据，不然剩下的文件就查不到原路径了
    wchar_t idx[MAX_PATH] = {0};
    bool haveIdx = false;
    if (wcslen(root) + 1 + wcslen(TRASH_INDEX_NAME) < MAX_PATH) {
        swprintf_s(idx, MAX_PATH, L"%ls\\%ls", root, TRASH_INDEX_NAME);
        haveIdx = true;
    }

    wchar_t pat[MAX_PATH] = {0};
    if (wcslen(root) + 3 >= MAX_PATH) return false;
    swprintf_s(pat, MAX_PATH, L"%ls\\*", root);

    bool allOk = true;
    WIN32_FIND_DATAW fd = {0};
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if (haveIdx && _wcsicmp(fd.cFileName, TRASH_INDEX_NAME) == 0) continue;
            if (wcslen(root) + 1 + wcslen(fd.cFileName) >= MAX_PATH) { allOk = false; continue; }
            wchar_t p[MAX_PATH] = {0};
            swprintf_s(p, MAX_PATH, L"%ls\\%ls", root, fd.cFileName);
            if (!bfmDeletePath(p)) allOk = false;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (allOk && haveIdx) DeleteFileW(idx);
    if (!allOk) bfmTrashCompactIndex();
    return allOk;
}

// 把选中的路径写成 CF_HDROP 放进系统剪贴板。程序内的 clipboard[] 照旧保留，
// 这两份不冲突：内部粘贴走数组，拖到别的程序才读到系统剪贴板。
static void setClipboardFileList(struct FileNode** nodes, int count, bool isMove) {
    if (!nodes || count <= 0) return;

    int total = 1;
    wchar_t tmp[MAX_PATH] = {0};
    for (int i = 0; i < count; i++) {
        getFileNodePath(nodes[i], tmp);
        total += (int)wcslen(tmp) + 1;
    }

    size_t hdr = sizeof(DROPFILES);
    HGLOBAL hMem = GlobalAlloc(GHND | GMEM_DDESHARE, hdr + (size_t)total * sizeof(wchar_t));
    if (!hMem) return;
    DROPFILES* df = (DROPFILES*)GlobalLock(hMem);
    if (!df) { GlobalFree(hMem); return; }
    df->pFiles = (DWORD)hdr;
    df->fWide = TRUE;

    wchar_t* p = (wchar_t*)((BYTE*)df + hdr);
    for (int i = 0; i < count; i++) {
        getFileNodePath(nodes[i], tmp);
        size_t n = wcslen(tmp);
        memcpy(p, tmp, n * sizeof(wchar_t));
        p += n;
        *p++ = L'\0';
    }
    *p = L'\0';
    GlobalUnlock(hMem);

    if (!OpenClipboard(hwndMain)) { GlobalFree(hMem); return; }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, hMem)) {
        GlobalFree(hMem);
        CloseClipboard();
        return;
    }
    // 上层靠这个区分粘贴是复制还是剪切，缺了会一律当复制
    HGLOBAL hEff = GlobalAlloc(GHND, sizeof(DWORD));
    if (hEff) {
        DWORD* pe = (DWORD*)GlobalLock(hEff);
        if (pe) {
            *pe = isMove ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
            GlobalUnlock(hEff);
        }
        if (!SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"), hEff)) {
            GlobalFree(hEff);
        }
    }
    CloseClipboard();
}

static bool bfmCopyDirectory(const wchar_t* src, const wchar_t* dst) {
    if (!CreateDirectoryW(dst, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;

    wchar_t pattern[MAX_PATH] = {0};
    swprintf_s(pattern, MAX_PATH, L"%ls\\*", src);

    WIN32_FIND_DATAW wfd = {0};
    HANDLE h = FindFirstFileW(pattern, &wfd);
    bool ok = true;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(wfd.cFileName, L".") == 0 || wcscmp(wfd.cFileName, L"..") == 0) continue;
            wchar_t s[MAX_PATH] = {0}, d[MAX_PATH] = {0};
            swprintf_s(s, MAX_PATH, L"%ls\\%ls", src, wfd.cFileName);
            swprintf_s(d, MAX_PATH, L"%ls\\%ls", dst, wfd.cFileName);

            // 递归复制时也检查覆盖确认（修复"逐个决定"模式bug）
            if (g_activeAction && GetFileAttributesW(d) != INVALID_FILE_ATTRIBUTES) {
                if (g_activeAction->overwriteMode == SKIP_ALL) continue;
                if (g_activeAction->overwriteMode == OVERWRITE_EACH) {
                    INT_PTR r = SendMessage(hwndDlg, MSG_CONFIRM_OVERWRITE, (WPARAM)d, 0);
                    if (r == OVERWRITE_RESULT_CANCEL) { FindClose(h); return false; }
                    if (r == OVERWRITE_RESULT_SKIP || r == OVERWRITE_RESULT_ONE_NO) continue;
                }
                // OVERWRITE_ALL 或 ONE_YES → 继续覆盖
            }

            if (!bfmCopyPath(s, d)) ok = false;
        }
        while (FindNextFileW(h, &wfd));
        FindClose(h);
    }
    return ok;
}

static bool bfmCopyPath(const wchar_t* src, const wchar_t* dst) {
    DWORD attr = GetFileAttributesW(src);
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) return bfmCopyDirectory(src, dst);

    // 带字节级进度 + 取消的文件复制（FALSE 标志 = 覆盖已有文件）。

    g_fileLastTransferred = 0;
    return CopyFileExW(src, dst, copyProgress, NULL, NULL, 0);
}

static bool bfmMovePath(const wchar_t* src, const wchar_t* dst) {
    // 快速路径：同卷重命名同时处理文件和整个目录树。

    if (MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING)) return true;
    // 回退（跨卷目录，或目标目录已存在）：复制目录树然后删除源。

    if (!bfmCopyPath(src, dst)) return false;
    return bfmDeletePath(src);
}

// 复制/移动项目的目标位置 = dstDir\basename(src)，与 shell32 的

// SHFileOperation(pTo=dir) 提供的“复制到目标目录”行为。

static void bfmJoinDest(const wchar_t* dstDir, const wchar_t* src, wchar_t* out) {
    const wchar_t* base = wcsrchr(src, L'\\');
    base = base ? base + 1 : src;
    swprintf_s(out, MAX_PATH, L"%ls\\%ls", dstDir, base);
}

static void addDstPath(struct ActionData* ad, const wchar_t* dst) {
    wchar_t** np = (wchar_t**)realloc(ad->dstPaths, (ad->numDst + 1) * sizeof(wchar_t*));
    if (!np) return;
    ad->dstPaths = np;
    int n = (int)wcslen(dst);
    ad->dstPaths[ad->numDst] = (wchar_t*)calloc((size_t)n + 1, sizeof(wchar_t));
    if (!ad->dstPaths[ad->numDst]) return;
    wcscpy_s(ad->dstPaths[ad->numDst], n + 1, dst);
    ad->numDst++;
}

static DWORD WINAPI fileActionTask(void* param) {
    struct ActionData* actionData = (struct ActionData*)param;

    g_activeAction = actionData;
    g_lastPct = -1;
    actionData->successCount = 0;
    actionData->numFailed = 0;
    actionData->failedFiles = NULL;
    actionData->dstPaths = NULL;
    actionData->numDst = 0;
    actionData->overwriteMode = OVERWRITE_ASK;

    if (actionData->action == ACTION_ISO_EXTRACT) {
        wchar_t* srcPath = actionData->srcPaths[0];
        bool isCDImage = !hasFileExtension(srcPath, L"iso");
        
        char filename[MAX_PATH] = {0};
        WideCharToMultiByte(CP_ACP, 0, srcPath, -1, filename, MAX_PATH, NULL, NULL);

        if (isCDImage) {
            CdIo_t* cdio = cdio_open(filename, DRIVER_UNKNOWN);
            cdio_set_arg(cdio, "joliet-level", "1");
            extractAllISOFiles(cdio, true, "/", actionData->dstPath);
            cdio_destroy(cdio);
        }
        else {
            iso9660_t* iso = iso9660_open_ext(filename, ISO_EXTENSION_JOLIET);
            extractAllISOFiles(iso, false, "/", actionData->dstPath);
            iso9660_close(iso);
        }
        actionData->successCount = 1;
    }
    else {
        DWORD lastTime = GetTickCount();

        // 复制通过 CopyFileEx 回调报告精确到字节的进度；预先计算总大小。

        if (actionData->action == ACTION_COPY) {
            actionData->totalBytes = computeTotalBytes(actionData->srcPaths, actionData->numSrcPaths);
            actionData->doneBytes = 0;
        }

        for (int i = 0; i < actionData->numSrcPaths && !actionData->cancel; i++) {
            wchar_t* src = actionData->srcPaths[i];

            // 更新当前文件名显示
            const wchar_t* name = wcsrchr(src, L'\\');
            name = name ? name + 1 : src;
            wcscpy_s(actionData->currentFile, MAX_PATH, name);
            PostMessage(hwndDlg, MSG_PROGRESS, (WPARAM)-1, (LPARAM)actionData->currentFile);

            if (actionData->action == ACTION_DELETE) {
                // 系统盘上的先进回收站；跨盘的确认框里已经说过了，仍按直接删除走
                bool ok = bfmIsOnTrashVolume(src) ? bfmMoveToTrash(src) : bfmDeletePath(src);
                if (ok) {
                    actionData->successCount++;
                } else {
                    // 记录失败文件
                    actionData->failedFiles = realloc(actionData->failedFiles, (actionData->numFailed + 1) * sizeof(wchar_t*));
                    int slen = (int)wcslen(src);
                    actionData->failedFiles[actionData->numFailed] = calloc(slen + 1, sizeof(wchar_t));
                    wcscpy_s(actionData->failedFiles[actionData->numFailed], slen + 1, src);
                    actionData->numFailed++;
                }
            }
            else if (actionData->action == ACTION_COPY || actionData->action == ACTION_MOVE) {
                wchar_t dst[MAX_PATH] = {0};
                bfmJoinDest(actionData->dstPath, src, dst);

                // 粘贴到同一目录：直接跳过（用户选了A方案）
                if (_wcsicmp(src, dst) == 0) continue;

                // 检测目标是否存在，存在则请求覆盖确认
                if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES) {
                    INT_PTR result = SendMessage(hwndDlg, MSG_CONFIRM_OVERWRITE, (WPARAM)dst, 0);
                    if (result == OVERWRITE_RESULT_CANCEL) {
                        actionData->cancel = true;
                        break;
                    }
                    if (result == OVERWRITE_RESULT_SKIP || result == OVERWRITE_RESULT_ONE_NO) {
                        continue; // 跳过此文件
                    }
                    // OVERWRITE_RESULT_ALL / OVERWRITE_RESULT_ONE_YES → 继续执行（覆盖）
                }

                bool ok = (actionData->action == ACTION_COPY) ? bfmCopyPath(src, dst)
                                                              : bfmMovePath(src, dst);
                if (ok) {
                    actionData->successCount++;
                    addDstPath(actionData, dst);
                } else {
                    // 记录失败文件，不中断
                    actionData->failedFiles = realloc(actionData->failedFiles, (actionData->numFailed + 1) * sizeof(wchar_t*));
                    int slen = (int)wcslen(src);
                    actionData->failedFiles[actionData->numFailed] = calloc(slen + 1, sizeof(wchar_t));
                    wcscpy_s(actionData->failedFiles[actionData->numFailed], slen + 1, src);
                    actionData->numFailed++;
                }
            }

            // 移动/删除：基于计数的进度（复制通过回调基于字节）。
            if (actionData->action != ACTION_COPY) {
                int pct = (i + 1) * 100 / actionData->numSrcPaths;
                PostMessage(hwndDlg, MSG_PROGRESS, (WPARAM)pct, (LPARAM)actionData->currentFile);
            }

            DWORD currTime = GetTickCount();
            if ((currTime - lastTime) >= 3000) {
                SendMessage(hwndDlg, MSG_NAVIGATE_REFRESH, 0, 0);
                lastTime = currTime;
            }
        }
    }

    // 操作完成：弹汇总提示（在主线程）
    SendMessage(hwndDlg, MSG_SHOW_RESULT, 0, 0);
    SendMessage(hwndDlg, MSG_CLOSE, 0, 0);
    return 0;
}

static wchar_t** createPathsFromFileNodes(struct FileNode** nodes, int count) {
    wchar_t** paths = calloc(count, sizeof(wchar_t*));
    
    wchar_t tmp[MAX_PATH] = {0};
    for (int i = 0; i < count; i++) {
        getFileNodePath(nodes[i], tmp);
        int len = wcslen(tmp);
        wchar_t* path = calloc(len + 2, sizeof(wchar_t));
        wcscpy_s(path, len + 1, tmp);
        path[len+0] = L'\0';
        path[len+1] = L'\0';         
        paths[i] = path;
    }
    
    return paths;
}

void deleteFiles(struct FileNode** nodes, int count) {
    wchar_t msg[512] = {0};
    if (count == 1) {
        swprintf_s(msg, 512, lc_str.msg_confirm_delete_item, nodes[0]->name);
    }
    else swprintf_s(msg, 512, lc_str.msg_confirm_delete_multiple_items, count);

    // 有跨盘的就提前说清楚：那部分进去的是永久删除，不经过回收站
    wchar_t tmp[MAX_PATH] = {0};
    bool crossVol = false;
    for (int i = 0; i < count; i++) {
        getFileNodePath(nodes[i], tmp);
        if (!bfmIsOnTrashVolume(tmp)) { crossVol = true; break; }
    }
    if (crossVol && lc_str.msg_delete_crossvol) {
        wcsncat_s(msg, 512, L"\n", _TRUNCATE);
        wcsncat_s(msg, 512, lc_str.msg_delete_crossvol, _TRUNCATE);
    }

    if (showConfirmDialog(hwndMain, lc_str.confirm_delete, msg)) {
        actionData = calloc(1, sizeof(struct ActionData));
        
        actionData->srcPaths = createPathsFromFileNodes(nodes, count);
        actionData->numSrcPaths = count;
        actionData->action = ACTION_DELETE;
        
        hwndDlg = CreateDialogParam(globalHInstance, MAKEINTRESOURCE(IDD_FILE_ACTION), hwndMain, &FileActionDialogProc, 0);     
        SetTimer(hwndDlg, ID_EVENT_PRELOADER, PRELOADER_PERIOD, NULL);
        HANDLE hAct = CreateThread(NULL, 0, fileActionTask, actionData, 0, NULL);
        if (hAct) CloseHandle(hAct);
        ShowWindow(hwndDlg, SW_SHOW);
    }
}

void copyFiles(struct FileNode** nodes, int count) {
    clearClipboard();
    clipboard = createPathsFromFileNodes(nodes, count);
    clipboardSize = count;
    clipboardIsCut = false;
    setClipboardFileList(nodes, count, false);
}

void cutFiles(struct FileNode** nodes, int count) {
    clearClipboard();
    clipboard = createPathsFromFileNodes(nodes, count);
    clipboardSize = count;
    clipboardIsCut = true;
    setClipboardFileList(nodes, count, true);
}

// 程序内剪贴板为空时，看看系统剪贴板里有没有文件（比如刚从资源管理器复制过来）。
// 有就接过来当复制处理，不然用户会觉得"外面复制的这里粘不动"。
static bool loadClipboardFromSystem(void) {
    if (!IsClipboardFormatAvailable(CF_HDROP)) return false;
    if (!OpenClipboard(hwndMain)) return false;
    HANDLE h = GetClipboardData(CF_HDROP);
    if (!h) { CloseClipboard(); return false; }

    HDROP hd = (HDROP)h;
    UINT n = DragQueryFileW(hd, 0xFFFFFFFF, NULL, 0);
    if (n == 0 || n > 64) { CloseClipboard(); return false; }

    wchar_t** paths = (wchar_t**)calloc(n, sizeof(wchar_t*));
    if (!paths) { CloseClipboard(); return false; }
    int got = 0;
    for (UINT i = 0; i < n; i++) {
        wchar_t buf[MAX_PATH] = {0};
        if (DragQueryFileW(hd, i, buf, MAX_PATH) == 0) continue;
        int len = (int)wcslen(buf);
        if (len <= 0) continue;
        paths[got] = (wchar_t*)calloc((size_t)len + 2, sizeof(wchar_t));
        if (!paths[got]) continue;
        wcscpy_s(paths[got], len + 1, buf);
        got++;
    }
    CloseClipboard();

    if (got == 0) { free(paths); return false; }

    clearClipboard();
    clipboard = paths;
    clipboardSize = got;
    clipboardIsCut = false;
    return true;
}

void pasteFiles(wchar_t* dstDir) {
    if (clipboardSize == 0 && !loadClipboardFromSystem()) return;
    
    actionData = calloc(1, sizeof(struct ActionData));
    
    int len = wcslen(dstDir);
    actionData->dstPath = calloc(len + 2, sizeof(wchar_t));
    wcscpy_s(actionData->dstPath, len + 1, dstDir);
    actionData->dstPath[len+0] = L'\0';
    actionData->dstPath[len+1] = L'\0';
    
    actionData->action = clipboardIsCut ? ACTION_MOVE : ACTION_COPY;
    actionData->srcPaths = clipboard;
    actionData->numSrcPaths = clipboardSize;
    
    hwndDlg = CreateDialogParam(globalHInstance, MAKEINTRESOURCE(IDD_FILE_ACTION), hwndMain, &FileActionDialogProc, 0);     
    SetTimer(hwndDlg, ID_EVENT_PRELOADER, PRELOADER_PERIOD, NULL);
    HANDLE hAct = CreateThread(NULL, 0, fileActionTask, actionData, 0, NULL);
    if (hAct) CloseHandle(hAct);
    ShowWindow(hwndDlg, SW_SHOW);   
}

static void createShortcut(wchar_t* srcPath, wchar_t* dstPath) {
    HRESULT hres;

    IShellLinkW* isl;
    hres = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (LPVOID*)&isl);
    if (SUCCEEDED(hres)) {
        wchar_t workingDir[MAX_PATH] = {0};
        getParentDirFromPath(srcPath, workingDir);
        
        IShellLinkW_SetPath(isl, srcPath);
        IShellLinkW_SetWorkingDirectory(isl, workingDir);
        IShellLinkW_SetDescription(isl, L"");
    
        IPersistFile* ipf;
        hres = IShellLinkW_QueryInterface(isl, &IID_IPersistFile, (void **)&ipf);

        if (SUCCEEDED(hres)) {
            IPersistFile_Save(ipf, dstPath, TRUE);
            IPersistFile_Release(ipf);
        }
        
        IShellLinkW_Release(isl);
    }
}

void pasteShortcuts(wchar_t* dstDir) {
    if (clipboardSize == 0) return;
    
    wchar_t dstPath[MAX_PATH] = {0};
    wchar_t basename[80] = {0};
    
    for (int i = 0; i < clipboardSize; i++) {
        wchar_t* srcPath = clipboard[i];
        if (wcscmp(srcPath, L".lnk") != 0) {
            getBasenameFromPath(srcPath, basename, true);
            swprintf_s(dstPath, MAX_PATH, L"%ls\\%ls.lnk", dstDir, basename);
            createShortcut(srcPath, dstPath);           
        }
    }
    
    if (clipboardIsCut) clearClipboard();
    navigateRefresh();
}

void createDesktopShortcuts(struct FileNode** nodes, int count) {
    wchar_t** srcPaths = createPathsFromFileNodes(nodes, count);
    wchar_t* desktopPath = getDesktopPath();
    wchar_t dstPath[MAX_PATH] = {0};
    wchar_t basename[80] = {0};
    
    for (int i = 0; i < count; i++) {
        wchar_t* srcPath = srcPaths[i];
        if (wcscmp(srcPath, L".lnk") != 0) {
            getBasenameFromPath(srcPath, basename, true);
            swprintf_s(dstPath, MAX_PATH, L"%ls\\%ls.lnk", desktopPath, basename);
            createShortcut(srcPath, dstPath);           
        }
        free(srcPaths[i]);
    }
    
    free(srcPaths); 
}

void extractFilesFromISOImage(wchar_t* isoPath, wchar_t* dstPath) {
    actionData = calloc(1, sizeof(struct ActionData));
    
    actionData->srcPaths = calloc(1, sizeof(wchar_t*));
    actionData->srcPaths[0] = wcsdup(isoPath);

    actionData->dstPath = wcsdup(dstPath);
    actionData->action = ACTION_ISO_EXTRACT;
    
    hwndDlg = CreateDialogParam(globalHInstance, MAKEINTRESOURCE(IDD_FILE_ACTION), hwndMain, &FileActionDialogProc, 0);     
    SetTimer(hwndDlg, ID_EVENT_PRELOADER, PRELOADER_PERIOD, NULL);
    HANDLE hAct = CreateThread(NULL, 0, fileActionTask, actionData, 0, NULL);
    if (hAct) CloseHandle(hAct);
    ShowWindow(hwndDlg, SW_SHOW);
}
