// 菜单自绘：图标列 + 右侧快捷键 + 勾选态
//
// 菜单里只要有自绘项，尺寸和内容全靠 WM_MEASUREITEM / WM_DRAWITEM 自己算，
// 系统不再代画。分隔线和子菜单标题仍是系统画的，颜色用系统菜单色，
// 保证深浅两种主题下整张菜单是一致的一块，不会半黑半白。
//
// 图标三个来源：res 里的 ico、SHGetStockIconInfo 的系统图标、
// SHGetFileInfo 按扩展名认的文件类型图标。都取不到就空着。

// SHGetStockIconInfo / SIID_* 要 Vista 以上才在头文件里露出来，
// 项目只定了 WINVER，这里补上 _WIN32_WINNT，只影响本文件
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <shellapi.h>
#include "menu_draw.h"
#include "resource.h"

extern HINSTANCE globalHInstance;

static HICON s_icons[MK_COUNT];
static bool  s_got[MK_COUNT];
static HFONT s_font = NULL;
static bool  s_fontOwned = false;

static void menuDrawShutdown(void) {
    for (int i = 0; i < MK_COUNT; i++) {
        if (s_icons[i]) { DestroyIcon(s_icons[i]); s_icons[i] = NULL; }
        s_got[i] = false;
    }
    if (s_font && s_fontOwned) { DeleteObject(s_font); }
    s_font = NULL;
    s_fontOwned = false;
}

static void menuDrawEnsureCleanup(void) {
    static bool reg = false;
    if (!reg) { atexit(menuDrawShutdown); reg = true; }
}

static HFONT menuFont(void) {
    if (s_font) return s_font;
    menuDrawEnsureCleanup();
    NONCLIENTMETRICSW ncm;
    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        s_font = CreateFontIndirectW(&ncm.lfMenuFont);
        if (s_font) s_fontOwned = true;
    }
    if (!s_font) s_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    return s_font;
}

// 菜单图标的目标尺寸。GetSystemMetrics 在高 DPI 下自己会放大，
// 图标按这个尺寸取和画，高分屏上才不会一小块发糊
static int iconSize(void) {
    int s = GetSystemMetrics(SM_CXSMICON);
    return s > 0 ? s : 16;
}

static HICON loadResIcon(int resId) {
    int sz = iconSize();
    return (HICON)LoadImageW(globalHInstance, MAKEINTRESOURCEW(resId),
                             IMAGE_ICON, sz, sz, 0);
}

static HICON loadStockIcon(SHSTOCKICONID siid) {
    SHSTOCKICONINFO sii;
    memset(&sii, 0, sizeof(sii));
    sii.cbSize = sizeof(sii);
    UINT flag = iconSize() > 16 ? SHGSI_LARGEICON : SHGSI_SMALLICON;
    if (FAILED(SHGetStockIconInfo(siid, SHGSI_ICON | flag, &sii))) return NULL;
    return sii.hIcon;
}

// 按扩展名认类型图标。传假文件名就行，系统只看后缀
static HICON loadExtIcon(const wchar_t* fakeName) {
    SHFILEINFOW sfi;
    memset(&sfi, 0, sizeof(sfi));
    UINT flag = iconSize() > 16 ? SHGFI_LARGEICON : SHGFI_SMALLICON;
    if (!SHGetFileInfoW(fakeName, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                        SHGFI_ICON | flag | SHGFI_USEFILEATTRIBUTES)) return NULL;
    return sfi.hIcon;
}

// cmd 窗口图标只有真实文件才认得出，认不出退回通用应用图标
static HICON loadCmdIcon(void) {
    SHFILEINFOW sfi;
    memset(&sfi, 0, sizeof(sfi));
    UINT flag = iconSize() > 16 ? SHGFI_LARGEICON : SHGFI_SMALLICON;
    if (SHGetFileInfoW(L"C:\\windows\\system32\\cmd.exe", 0, &sfi, sizeof(sfi),
                       SHGFI_ICON | flag)) return sfi.hIcon;
    return loadStockIcon(SIID_APPLICATION);
}

HICON menuIconGet(unsigned char icon) {
    if (icon <= MK_NONE || icon >= MK_COUNT) return NULL;
    menuDrawEnsureCleanup();
    if (s_got[icon]) return s_icons[icon];
    s_got[icon] = true;

    HICON hi = NULL;
    switch (icon) {
        case MK_CUT:        hi = loadResIcon(IDI_CUT); break;
        case MK_COPY:       hi = loadResIcon(IDI_COPY); break;
        case MK_PASTE:      hi = loadResIcon(IDI_PASTE); break;
        case MK_DELETE:     hi = loadResIcon(IDI_DELETE); break;
        case MK_NEWF:       hi = loadResIcon(IDI_NEW_FOLDER); break;
        case MK_NEWD:       hi = loadResIcon(IDI_NEW_FILE); break;
        case MK_REFRESH:    hi = loadResIcon(IDI_REFRESH); break;

        case MK_OPEN:       hi = loadStockIcon(SIID_FOLDEROPEN); break;
        case MK_ADMIN:      hi = loadStockIcon(SIID_SHIELD); break;
        case MK_GEAR:       hi = loadStockIcon(SIID_SETTINGS); break;
        case MK_GLOBE:      hi = loadStockIcon(SIID_WORLD); break;
        case MK_CD:         hi = loadStockIcon(SIID_DRIVECD); break;
        case MK_EJECT:      hi = loadStockIcon(SIID_DRIVEREMOVE); break;
        case MK_LINK:       hi = loadStockIcon(SIID_LINK); break;
        case MK_RENAME:     hi = loadStockIcon(SIID_RENAME); break;
        case MK_ZIP:        hi = loadStockIcon(SIID_ZIPFILE); break;
        case MK_TRASH:      hi = loadStockIcon(SIID_RECYCLER); break;
        case MK_TRASHFULL:  hi = loadStockIcon(SIID_RECYCLERFULL); break;
        case MK_INFO:       hi = loadStockIcon(SIID_INFO); break;
        case MK_KEY:        hi = loadStockIcon(SIID_KEY); break;
        case MK_FOLDER:     hi = loadStockIcon(SIID_FOLDER); break;
        case MK_DRIVEFIXED: hi = loadStockIcon(SIID_DRIVEFIXED); break;
        case MK_STACK:      hi = loadStockIcon(SIID_STACK); break;
        case MK_AUTOLIST:   hi = loadStockIcon(SIID_AUTOLIST); break;
        case MK_APP:        hi = loadStockIcon(SIID_APPLICATION); break;

        case MK_EDIT:
        case MK_TEXT:
        case MK_NEWTXT:     hi = loadExtIcon(L"x.txt"); break;
        case MK_NEWBAT:     hi = loadExtIcon(L"x.bat"); break;
        case MK_NEWREG:     hi = loadExtIcon(L"x.reg"); break;
        case MK_EXTRACTICON: hi = loadExtIcon(L"x.ico"); break;
        case MK_CMD:        hi = loadCmdIcon(); break;
        default: break;
    }

    s_icons[icon] = hi;
    return hi;
}

// 勾选：画个小勾，压掉图标的位置。字体无关，线条自己画
static void drawCheck(HDC hdc, int x, int y, COLORREF c, int sz) {
    // 坐标按 16 基准等比放大，线宽跟着走
    HPEN pen = CreatePen(PS_SOLID, sz / 8 > 0 ? sz / 8 : 1, c);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    MoveToEx(hdc, x + 3 * sz / 16, y + 8 * sz / 16, NULL);
    LineTo(hdc, x + 7 * sz / 16, y + 12 * sz / 16);
    LineTo(hdc, x + 13 * sz / 16, y + 4 * sz / 16);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

bool menuDrawMeasure(MEASUREITEMSTRUCT* mis) {
    if (!mis || mis->CtlType != ODT_MENU) return false;
    const struct MenuEntry* me = (const struct MenuEntry*)mis->itemData;
    if (!me) return false;

    HDC hdc = GetDC(NULL);
    HFONT old = (HFONT)SelectObject(hdc, menuFont());
    SIZE sz = {0}, az = {0};
    GetTextExtentPoint32W(hdc, me->textBuf, (int)wcslen(me->textBuf), &sz);
    if (me->accel) GetTextExtentPoint32W(hdc, me->accel, (int)wcslen(me->accel), &az);
    SelectObject(hdc, old);
    ReleaseDC(NULL, hdc);

    // 图标列 + 文字 + 快捷键列 + 两边留白。行高跟图标走，高分屏菜单才装得下
    int isz = iconSize();
    int colW = isz + 12;
    int width = colW + sz.cx + (me->accel ? az.cx + 36 : 8) + 16;
    mis->itemWidth = (UINT)width;
    mis->itemHeight = 24 > isz + 8 ? 24 : isz + 8;
    return true;
}

bool menuDrawDraw(const DRAWITEMSTRUCT* dis) {
    if (!dis || dis->CtlType != ODT_MENU) return false;
    const struct MenuEntry* me = (const struct MenuEntry*)dis->itemData;
    if (!me) return false;

    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    bool sel = (dis->itemState & ODS_SELECTED) != 0;
    bool grayed = (dis->itemState & ODS_DISABLED) != 0;
    bool checked = (dis->itemState & ODS_CHECKED) != 0;

    COLORREF bg = sel ? GetSysColor(COLOR_HIGHLIGHT) : GetSysColor(COLOR_MENU);
    COLORREF fg = sel ? GetSysColor(COLOR_HIGHLIGHTTEXT) : GetSysColor(COLOR_MENUTEXT);
    if (grayed) fg = GetSysColor(COLOR_GRAYTEXT);

    HBRUSH br = CreateSolidBrush(bg);
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    int isz = iconSize();
    int iconX = rc.left + 5 * isz / 16;
    int iconY = rc.top + (rc.bottom - rc.top - isz) / 2;
    if (checked) {
        drawCheck(hdc, iconX, iconY, fg, isz);
    } else {
        HICON hi = menuIconGet(me->icon);
        if (hi) {
            if (grayed) {
                DrawStateW(hdc, NULL, NULL, (LPARAM)hi, 0,
                           iconX, iconY, isz, isz, DST_ICON | DSS_DISABLED);
            } else {
                DrawIconEx(hdc, iconX, iconY, hi, isz, isz, 0, NULL, DI_NORMAL);
            }
        }
    }

    HFONT old = (HFONT)SelectObject(hdc, menuFont());
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);

    RECT tr = rc;
    tr.left += isz + 12;
    tr.right = me->accel ? rc.right - 92 : rc.right - 8;
    DrawTextW(hdc, me->textBuf, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    if (me->accel) {
        RECT ar = rc;
        ar.left = rc.right - 90;
        ar.right -= 12;
        DrawTextW(hdc, me->accel, -1, &ar, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, old);
    return true;
}

void menuAddItem(HMENU h, UINT id, const wchar_t* text, unsigned char icon,
                 const wchar_t* accel, bool checked, struct MenuEntry* storage) {
    if (!h || !storage) return;
    memset(storage, 0, sizeof(*storage));
    if (text) wcsncpy_s(storage->textBuf, 160, text, _TRUNCATE);
    storage->accel = accel;
    storage->icon = icon;

    MENUITEMINFOW item = {0};
    item.cbSize = sizeof(item);
    item.fMask = MIIM_TYPE | MIIM_DATA | MIIM_ID;
    item.fType = MFT_OWNERDRAW;
    item.wID = id;
    item.dwItemData = (ULONG_PTR)storage;
    InsertMenuItemW(h, -1, TRUE, &item);
    if (checked) CheckMenuItem(h, id, MF_BYCOMMAND | MF_CHECKED);
}
