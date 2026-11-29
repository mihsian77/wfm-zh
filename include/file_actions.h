#ifndef FILE_ACTIONS_H
#define FILE_ACTIONS_H

void deleteFiles(struct FileNode** nodes, int count);
void clearClipboard();
void copyFiles(struct FileNode** nodes, int count);
void cutFiles(struct FileNode** nodes, int count);
void pasteFiles(wchar_t* dstDir);
void pasteShortcuts(wchar_t* dstDir);
void createDesktopShortcuts(struct FileNode** nodes, int count);
void extractFilesFromISOImage(wchar_t* isoPath, wchar_t* dstPath);

// 回收站：删除走这里搬文件，还原按 index.tsv 找原路径
bool bfmIsOnTrashVolume(const wchar_t* path);
bool bfmIsTrashPath(const wchar_t* path);
bool bfmRestoreFromTrash(const wchar_t* trashedPath);
bool bfmEmptyTrash(void);

#endif