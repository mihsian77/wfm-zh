#ifndef MENU_DRAW_H
#define MENU_DRAW_H

#include <windows.h>
#include <stdbool.h>

// 菜单图标编号。取不到图标的留空，不硬塞
enum MenuIcon {
    MK_NONE = 0,
    MK_OPEN, MK_ADMIN, MK_GEAR, MK_GLOBE, MK_EDIT, MK_CD, MK_EJECT,
    MK_CUT, MK_COPY, MK_PASTE, MK_LINK, MK_RENAME, MK_ZIP, MK_DELETE,
    MK_TRASH, MK_TRASHFULL, MK_INFO, MK_KEY, MK_TEXT, MK_FOLDER,
    MK_REFRESH, MK_NEWD, MK_NEWF, MK_NEWTXT, MK_NEWBAT, MK_NEWREG,
    MK_CMD, MK_EXTRACTICON, MK_DRIVEFIXED, MK_STACK, MK_AUTOLIST, MK_APP,
    // 二批补的独立图标：没现成 ico 的条目走手绘图形，不再共用泛图标
    MK_ZIP7, MK_UNZIP_HERE, MK_UNZIP_TO, MK_TEST,
    MK_HASH_MD5, MK_HASH_SHA1, MK_HASH_SHA256,
    MK_COPYTO, MK_MOVETO, MK_COPYPATH,
    MK_SORT_NAME, MK_SORT_TYPE, MK_SORT_SIZE, MK_SORT_DATE,
    MK_VLARGE, MK_VSMALL, MK_VLIST, MK_VDETAIL,
    MK_FONT_S, MK_FONT_M, MK_FONT_L, MK_FONT_XL,
    MK_THEME_LIGHT, MK_THEME_DARK, MK_THEME_CUSTOM,
    MK_SPACING_1, MK_SPACING_2, MK_SPACING_3,
    MK_NAVBACK, MK_NAVFWD, MK_TABCLOSE, MK_SELECTALL, MK_SPLIT, MK_EXIT,
    MK_STAR, MK_DIFF,
    MK_SEARCH, MK_EXTRACT,
    MK_WIN, MK_FULLSCR, MK_NOBORDER,
    MK_G_D3D11, MK_G_D3D9, MK_G_VK, MK_G_NODEBUG, MK_G_SINGLE,
    MK_G_NOSPLASH, MK_G_SAFE, MK_G_ADPTW, MK_G_ADPTF,
    MK_COUNT
};

// 菜单项画图标 / 快捷键用的补充信息。
// 文字拷进固定缓冲，不留指针——有的调用方文本是栈上的临时缓冲，
// 菜单弹出到绘制之间指针会悬空
struct MenuEntry {
    wchar_t textBuf[160];
    const wchar_t* accel;   // 右侧快捷键提示，静态字符串或 NULL
    unsigned char icon;     // enum MenuIcon
};

// 窗口过程把 WM_MEASUREITEM / WM_DRAWITEM 转进来，返回 true 表示已处理。
// 只认 ODT_MENU，其它控件的自绘消息原样放过
bool menuDrawMeasure(MEASUREITEMSTRUCT* mis);
bool menuDrawDraw(const DRAWITEMSTRUCT* dis);

// 按需取图标，进程内缓存
HICON menuIconGet(unsigned char icon);

// 往菜单里插一条自绘项。storage 由调用方提供一块静态数组，
// 要活到菜单销毁为止；菜单展示是模态的，同屏不会有两套菜单打架
void menuAddItem(HMENU h, UINT id, const wchar_t* text, unsigned char icon,
                 const wchar_t* accel, bool checked, struct MenuEntry* storage);

#endif
