#ifndef ARCHIVE_VIEW_H
#define ARCHIVE_VIEW_H

#include <windows.h>

// 压缩包内容查看（只读）：列出包内条目，勾选后提取到指定目录。
// 不改包体，不做虚拟目录导航。
void showArchiveContents(HWND parent, const wchar_t* archivePath, const wchar_t* outDir);

#endif
