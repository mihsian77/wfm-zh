#ifndef ARCHIVE_VIEW_H
#define ARCHIVE_VIEW_H

#include <windows.h>

// 进包浏览：压缩包当目录逛。右键/双击压缩包进入，子项是 7z 列表现造的
// 虚拟节点（FileNode.isArch），提取是唯一落盘动作，包体只读不改。

struct FileNode;

bool avIsVirtual(const struct FileNode* node);
bool avIsArchiveExt(const wchar_t* path);

// 进入包内浏览（buildChildNodes 对 isArch 节点会转到这里）
bool avBuildChildren(struct FileNode* parent);
void avBrowseArchive(const wchar_t* zipPath);

// 提取：count>0 提取选中（目录自动展开子树），count==0 整包提取。
// 落到压缩包所在目录，工作线程执行，完成后弹结果并刷新
void avExtractNodes(struct FileNode** nodes, int count);
// 单文件同步提取到压缩包所在目录并交给系统打开
void avExtractAndOpen(struct FileNode* node);

#endif
