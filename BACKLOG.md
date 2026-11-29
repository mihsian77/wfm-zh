# BACKLOG

Winlator 桌面下的中文文件管理器。基于 The412Banner/banner-file-manager，自己往前推。

## 当前状态

- 版本 1.4.0，尚未打 tag / 发 Release，等确认
- 仓库 mihsian77/wfm-zh，分支 main
- 构建：本机 mingw-w64 交叉编译（x86_64-w64-mingw32-gcc + windres），不靠 CI 出产物
- 只出 x86_64 PE

## 已完成

- [x] 应用更名「WFM 中文版」，仓库/资产/配置根同步改 wfm-zh，旧配置根自动迁移 — `b4043f1`
- [x] 五处 `CreateThread` 补 `CloseHandle`
- [x] 自定义命令不再在界面线程无限等
- [x] 右键菜单命令缓冲按实际长度分配
- [x] 导航换链后同步活动面板指针（原来悬空）
- [x] 差异视图接主题
- [x] 标签页记住双栏状态
- [x] 清掉表头自绘、自绘进程管理器、图标提取等死代码，补 `QueryFullProcessImageNameW` 声明
- [x] 以上修复与清理合并为 `080d7c3`

## 待办

### 阶段 B（1.4.x）

- [ ] 删除走自建回收站：移动到 prefix 内 `.trash/<日期>/` + 索引原路径，加「清空 / 还原」菜单
      - 不用 `SHFileOperation(FOF_ALLOWUNDO)`：Proton 10 下有崩溃前科
      - 同盘移动是 rename，跨盘直接拒绝并提示
      - 别的程序看不到这个回收站，README 里要写清
- [ ] 文件列表复制写 `CF_HDROP`，与系统剪贴板互通
- [ ] 粘贴完成后选中新落地的文件

### 更远

- [ ] 自定义命令改成后台启动，不占界面（现在已不等，但命令窗口仍会弹）
- [ ] 图标缓存与缩略图的失败分支再核一遍

## 疑点（未验证，别当结论用）

- Wayland：Bannerlator 那套是实验性、默认关、要 Adreno + arm64ec Proton 11。当前没有 Wayland 容器，
  剪贴板、OLE 拖放、DPI、文件对话框四项都没实测。本版本不承诺。
- 多架构：x86_64 PE 已能覆盖各容器形态（arm64ec 进程经 FEX 可加载 x64 二进制）。
  真要出 ARM64 版，卡在 `libcdio.dll` 没有 Windows ARM64 预编译，得自己交叉编译。
- Linux 原生版：DroidDeck 那套是 APK 里跑 Linux runtime + Valve ARM64 Steam + ARM64 Proton，
  桌面用的是 KDE Plasma，Dolphin 已经在那儿。Win32 代码复用率为零，不做。

## 约束

- 提交身份 moon279 / 209595350+mihsian77@users.noreply.github.com
- 一单元一 commit，代码与文档分开
- 推送先报仓/分支/sha；tag 与 Release 要单独确认
- 不降 SDK、不关警告、不注释报错
