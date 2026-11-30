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

- [x] 删除走自建回收站：移动到 `<USERPROFILE>\.trash\<日期>\` + 索引原路径，右键「还原 / 清空」 — `726b1bb`
- [x] 文件列表复制写 `CF_HDROP`，与系统剪贴板互通；程序内粘贴为空时反过来读系统剪贴板 — `726b1bb`
- [x] 粘贴完成后选中新落地的文件 — `726b1bb`

### 阶段 B 遗留

- [x] 还原后从 `index.tsv` 里删掉对应行，索引不再积脏
- [x] 清空回收站：索引最后清，删不干净就留着当还原依据，并提示用户
- [x] 移动失败不留空日期目录；同名撞上千个用时间戳兜底
- [x] 操作完成框失败列表不再因 `swprintf_s` 返回 -1 而错位
- [x] 疑点核实：拖放双向都有实现，拖出走 `WM_DROPFILES` 发外部窗口，拖入走 OLE `IDropTarget`
      且带复制确认框，不是缺功能
- [x] 回收站数量上限（日期目录留三十个，超了清最旧）+ 索引自愈（假行自动清掉）
- [ ] 回收站不做时间过期，只有数量上限
- [ ] 只验证了编译与字符串，GUI 行为（真实移动、还原、跨程序粘贴）没在 Wine 下跑过，
      标「未验证-需真机」

### 版本

- [x] 1.4.0 打 tag、发 Release（`v1.4.0` → release 462832020，资产 `wfm-zh-x64.zip`，workflow 全绿）

### 更远

- [ ] 自定义命令改成后台启动，不占界面（现在已不等，但命令窗口仍会弹）。
      权衡：藏掉窗口可能挡住用户想看的输出，暂不动
- [x] 图标缓存失败分支已核：缓存满后每次重抽 HICON 无人释放，已改轮转覆盖并销毁旧图标
- [ ] 深色主题下二十多处 MessageBox 仍是系统白底，要彻底解决得自绘对话框，成本偏高

## 生态与上游（2026-11-29 用 API 实测，别凭印象）

- `brunodev85/wfm`：12 提交、10 个 `.c`。最近一次 2026-11-24 合并社区 PR（pastefix，+4/-1）。
  今年还在接 PR，只是自己不写代码，别说成"死了"
- `The412Banner/banner-file-manager`：33 提交，最后提交 2026-08-29，三个月左右没动
- `The412Banner/Bannerlator`：同作者但**不是**文件管理器，是 Winlator 容器本体，日更、星数高。
  把它当活跃当成 BFM 活跃会判断错
- `Waim908/wfm`：18 星，2026-11-02 最后提交。把 libcdio 做成静态库并在运行时加载，
  是免 dll 依赖的做法，值得看一眼
- `brunodev85/wfm` 的直接 fork 只有 11 个，真正还在动的就 Waim908 与 `GameNative/wfm`；
  后者相对上游只领先 jjr90 那两个 PR，没有自己的改动
- `The412Banner/banner-file-manager` 的 fork 只有本项目一个
- `CF_HDROP` 与回收站：上游和 Waim908 都没有。这两件事是补空白，不是追赶

## 疑点与未核实（别当结论用）

- Wayland：Bannerlator 那套是实验性、默认关、要 Adreno + arm64ec Proton 11。当前没有 Wayland 容器，
  剪贴板、OLE 拖放、DPI、文件对话框四项都没实测。本版本不承诺
- 多架构：x86_64 PE 已能覆盖各容器形态（arm64ec 进程经 FEX 可加载 x64 二进制）。
  真要出 ARM64，卡在 `libcdio.dll` 没有 Windows ARM64 预编译，得自己交叉编译。这条只查了上游产物，没试编
- Linux 原生版：DroidDeck（在 Droid-Deck 组织下，不在 GameNative）是 APK 里跑 SteamOS 式桌面
  + ARM64 Proton + FEX，星数比 Winlator 系高一个量级、日更。那个场景里桌面文件管理器已有 Dolphin
  占位（这点是推断，没实测它装了什么）。Win32 代码复用率为零，不做
- 脱离 fork 网络：入口在仓库 Settings 底部 Danger Zone，位置没实测、不可逆，
  点之前要先确认
- ~~1.4.0 只有本地 exe，tag 与 Release 都还没发~~（已发，`v1.4.0`）

## 约束

- 提交身份 moon279 / 209595350+mihsian77@users.noreply.github.com
- 一单元一 commit，代码与文档分开
- 推送先报仓/分支/sha；tag 与 Release 要单独确认
- 不降 SDK、不关警告、不注释报错
