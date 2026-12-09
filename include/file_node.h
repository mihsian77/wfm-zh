#ifndef FILE_NODE_H
#define FILE_NODE_H

#include "file_utils.h"

struct FileNode {
    wchar_t* name;
    enum FileType type;
    struct FileNode* parent;
    struct FileNode* sibling;
    struct FileNode* children;
    bool hasChildDirs;
    bool isArch;                // 包内虚拟节点：路径是包内相对路径，不落真实磁盘
    uint64_t size;              // captured from WIN32_FIND_DATA at enumeration (files only)
    FILETIME modifiedTime;      // captured from WIN32_FIND_DATA at enumeration (files only)
};

extern bool showHiddenFiles;

void initFileNodes();
wchar_t* getDesktopPath();
void setCurrPathFileNode(struct FileNode* node);
struct FileNode* copyPathChain(struct FileNode* node);
void setCurrPathFromString(wchar_t* path);
int getChildNodeCount(struct FileNode* parent);
int getFileNodePath(struct FileNode* node, wchar_t* path);
void buildChildNodes(struct FileNode* parent, bool onlyDirs);
void checkIfNodesHasChildDirs(struct FileNode* node, bool deep);
void freeChildNodes(struct FileNode* parent);
// 造一个包内虚拟节点挂到 parent 下（parent 为 NULL 就是包根），
// name 的所有权交给节点。size/mtime 可为 0
struct FileNode* makeVirtualNode(const wchar_t* name, enum FileType type, struct FileNode* parent,
                                 uint64_t size, const FILETIME* mtime);

#endif