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
