# 发行记录

## 0.4.762（UXP 0.3.268，目录版）

- 精简内置中文字体 `NotoSansCJK.otf` 为常用简体中文（GB2312）、界面与中文标点子集（8,222 个码位，体积由约 16.4 MB 降至约 1.57 MB，保留原度量参数），并在 `HostFonts.h` 中接入只读映射的系统微软雅黑（`msyh.ttc`）作为生僻字回退（不额外占用私有内存，扩展汉字继续沿用 `simsunb.ttf`／`SimsunExtG.ttf` 回退）。
- 为 4 个原生组件（`MenuHost.exe`、`HotkeyHost.exe`、`InputContext.dll`、`GlyphOutlineHost.exe`）开启编译段级裁剪与符号剥离，排除 PyInstaller 中未使用的 `win32ui`／`pywin`／`unittest`／`pydoc`／`doctest` 模块，后端打包改用 9 级压缩；后端发行包体积由约 36 MB 降至约 19 MB。

### 实测范围

在 Windows 的 Photoshop 24.0.1（UXP 0.3.268、4K 200% 缩放）上，完成本机目录更新、桌面重启后台与 Photoshop（四进程均为 Medium IL `0x2000`），并通过隔离测试文档完成正常与双核低于正常优先级对照验收：
- 久置颜色面板 → 切其他应用自动收起 → 切回 Photoshop 重开 `Tab` → 拖拽修改纯色与切换渐变及单次撤销恢复，正常与双核低于正常优先级均通过。
- 实机截屏核对精简内置中文字体界面渲染清晰，字形图集构建约 15 ms（`512x512`）。
- 原生 `MenuHost.exe --self-test`（正常与双核低优先级）、`HotkeyHost.exe --self-test` 与 22 项打包／重启／界面契约单元测试通过。

生僻字在特殊系统字体环境下的实屏回退、1080p 物理屏对照、实体键鼠长测以及其他 Photoshop 版本（如 24.1+／25／26）仍待验证。

### 安装

本次更新包含 `InputContext.dll` 等原生组件重新构建，请先保存原稿并正常退出 Photoshop，更新主程序后再重新打开 Photoshop 以加载新版组件。已加载 UXP `0.3.268` 时无需另装插件。[手动下载后端 ZIP](https://github.com/mianxiu/151500px-menu/releases/download/v0.4.762/151500px-menu-Backend-0.4.762.zip)后，按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)完整解压并保留同级 `_internal` 文件夹。

## 0.4.761（UXP 0.3.268，目录版）

- 修复颜色面板自动画布取色器在透明背景区域存在的不可见死区：穿透透明菜单窗口正确命中底层 Photoshop 画布并同步指针/取色状态；同时修正鼠标经过「单层智能对象」及控件内部缝隙时误触发取色、悬停画布时误将颜色面板整体置灰的问题。
- 改进「单层智能对象」与 `F5` 转智能对象：当选中的智能对象仍带有像素蒙版或矢量蒙版时，不再跳过，而是连同蒙版整体再包裹为新的智能对象（单次 `Ctrl+Z` 可完整撤销）；无蒙版的普通单智能对象仍保持原样跳过。
- 修复颜色面板长时间打开后切去其他应用再返回时，Tab 调色或切换渐变偶发静默失效的问题：UXP 0.3.268 按图层键维护稳定修订号，为 PS 24.1+／25／26 提交与异常回滚补充受保护的 `redrawDocument` 重绘，模态锁被拒时明确返回未执行与中文提示；后台切回 Photoshop 时即时唤醒图层监听，隐藏菜单时即时清理挂起读层，实时预览失败时在菜单底部提示原因并自动降级为本地草稿确认提交。
- 新增「彻底重启后台」（管理窗口「概览」卡片新增独立按钮，托盘右键「重启后台」同步升级）：在保护活动操作与未知写入的前提下，停止并清理本目录残留原生宿主与空闲 COM 子进程，清理过期瞬态 IPC／暂存文件（保留用户配置、调色历史、日志与备份），释放日志句柄后经桌面 Explorer 以 Medium IL 启动新进程并通过 `--wait-pid` 等待旧进程完全退出后再接管。
- 包含后台自动更新镜像回退与空闲资源清理、字体采样与图形渲染优化。

### 实测范围

在 Windows 的 Photoshop 24.0.1（UXP 0.3.268、4K 200% 缩放）上，通过隔离测试文档完成正常与双核低于正常优先级对照验收：
- 颜色面板自动取色 11 点扫描、返回面板立即解除捕获及画布悬停无置灰渲染验证通过。
- 无蒙版智能对象保持不变、带像素蒙版与带矢量蒙版智能对象包裹及单次 `Ctrl+Z` 恢复验证通过。
- 「彻底重启后台」实机验证旧进程全部退出、过期瞬态文件清理、用户数据保留、新进程 4 端均为 Medium IL（`0x2000`）并自动重连 UXP 0.3.268。
- 久置颜色面板 → 切其他应用自动收起 → 切回 Photoshop 重开 `Tab` → 改纯色与切渐变及单次撤销，正常与双核低于正常优先级均通过。
- 原生 `MenuHost.exe --self-test`（正常与双核低优先级）、5 组受影响 Node 专项测试与 370 项受影响 Python 单元测试均通过。

实体鼠标长时间手测、1080p 物理屏实机对照以及其他 Photoshop 版本（如 PS 24.1+／25／26 的 `redrawDocument` 实机路径）仍待验证。

### 安装

本次更新包含 UXP 执行插件升级（`0.3.268`）及后台／`MenuHost.exe` 更新。更新后台后可在「后台管理 → 概览」点击「强制安装 / 修复全部插件」（或在关闭 Photoshop 后由后台自动补齐 UXP 0.3.268）。[手动下载后端 ZIP](https://github.com/mianxiu/151500px-menu/releases/download/v0.4.761/151500px-menu-Backend-0.4.761.zip)后，按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)完整解压并保留同级 `_internal` 文件夹。

## 0.4.760（UXP 0.3.266，目录版）

- 调整形状矢量蒙版「羽化」滑条比例与 Photoshop 原生属性面板一致：采用本机 PS 24.0.1 实测的 5 段分段线性映射（`0%→0 px`、`27%→5 px`、`40%→10 px`、`55%→50 px`、`82%→200 px`、`100%→1000 px`，中点 `50%` 约 `36.7 px`，拖动步进 `0.1 px`），替换此前 ImGui 对数曲线（中点仅 `3.16 px`、`0–1 px` 占前 40%）；双击或 `Ctrl+点击` 数值输入仍保持 `0.01 px` 精确输入与 `Esc` 取消恢复。
- 精简后台管理「概览」页并提升自动化程度：移除首页冗余的 6 项体检评分卡、故障恢复策略三档切换与分项组件按钮行（完整体检仍在「日志 → 体检与诊断」，恢复策略与分项操作保留在「设置」与「高级」折叠区）。
- 后台默认启用全自动维护：持续异常时自动重连快捷键与输入法并在空闲时按保护条件重启后台；自动核对并安全归档已退出会话的孤立 UXP 锁定（保留未知证据、不重发操作）；检测到唯一运行中的 Photoshop 时自动对齐当前用户的默认 COM 版本并保留恢复备份。
- 保留并强化「一键强制恢复」（统一执行孤立锁定归档解锁、COM 默认版本对齐、快捷键与输入法重连，通道异常时通过桌面重启后台）与「强制安装 / 修复全部插件」（强制覆盖核验 UXP 执行插件、诊断滤镜与画布背景组件，合并为最多一次 UAC 授权；若检测到 Photoshop 正在运行，直接提示并支持一键正常请求关闭 Photoshop、自动装完后重新启动 Photoshop，由 Photoshop 原生保护未保存文档）。

### 实测范围

在 Windows 的 Photoshop 24.0.1（UXP 0.3.266、4K 200% 缩放）上，通过隔离测试文档完成正常与双核低于正常优先级对照验收：
- 矢量蒙版羽化滑条 25%／50%／75% 实机点击提交读回分别为 `4.6 px`、`36.7 px`、`159.9 px`，单次 `Ctrl+Z` 与 `Esc` 取消均恢复 `0 px`。
- 后台管理「概览」精简界面实机渲染与交互、一键强制恢复、PS 运行中点击强制安装弹出关闭提示及全套原生自测（`MenuHost --self-test` 正常与双核低优先级）与 154 项受影响 Python 单元测试均通过。

实体鼠标长拖手感、1080p 物理屏实机对照、多选批量羽化实机、真机一键关闭 PS 重装与重启全流程以及其他 Photoshop 版本（如 25／26）仍待验证。

### 安装

本次更新仅涉及后台与 `MenuHost.exe`，已加载 UXP 0.3.266 时无需重启 Photoshop 即可更新后台。[手动下载后端 ZIP](https://github.com/mianxiu/151500px-menu/releases/download/v0.4.760/151500px-menu-Backend-0.4.760.zip)后，按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)完整解压并保留同级 `_internal` 文件夹。

## 0.4.759（UXP 0.3.266，目录版）

- 加固默认 `Tab` 快捷键与 Photoshop 输入保护的双通道协作：通过独立无锁共享内存同步工作区状态与图层编辑委托，消除状态刷新空窗期和跨线程竞态；主钩子偶发漏键时由 Photoshop 主／副 UI 线程内的输入组件拦下裸 `Tab` 并恢复菜单，避免误触发原生隐藏工具栏与选项栏。
- 修复外部慢钩子引起的按键时间戳偏移与松键卡顿：放宽 `Tab` 认领匹配和松键自愈容差，排除 `Tab` 自身打断未完成的图层编辑交接，并修正主钩子明确放行的 `Tab` 在非委托场景下被误吞的问题。
- 新增输入组件重连与自动恢复入口：管理页可直接重连快捷键通道并核对实际回执，支持按需手动、异常后自动重连或空闲自动重启后台，不关闭 Photoshop 且不重发未确认操作。

### 实测范围

在 Windows 的 Photoshop 24.0.1（UXP 0.3.266）上，通过隔离测试文档和受前台校验的自动输入，分别在正常配置与双核低于正常优先级下完成验收：
- 常规画布裸 `Tab` 唤出各 3 轮均通过，端到端首帧耗时正常档为 0／16／15 ms、双核低优先级档为 16／15／16 ms，工具栏（Tools）与选项栏（Options）保持可见。
- 在按完 `V` 后 15 ms 刷新空窗期内模拟低级钩子漏键（直接投递未认领 `Tab`），两档各 2 轮均被输入组件拦下且工具栏与选项栏未隐藏，菜单经恢复路径打开。
- 图层不透明度数值框直接按 `Tab` 在两档下均经共享内存同步委托直接提交焦点并打开菜单。
- 原生自测（`HotkeyHost` 4 项及 `InputContext` 正常／低优先级）与 126 项受影响 Python 单元测试通过。

实体键盘长测、真实系统睡眠唤醒、副 UI 线程浮动面板实体复现以及其他 Photoshop 版本（如 25／26）仍待验证。

### 安装

本次更新包含 `InputContext.dll` 变更，请先保存原稿并正常退出 Photoshop，更新主程序后再重新打开 Photoshop 以加载新版输入组件。已加载 UXP 0.3.266 时无需另装插件。[手动下载后端 ZIP](https://github.com/mianxiu/151500px-menu/releases/download/v0.4.759/151500px-menu-Backend-0.4.759.zip)后，按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)完整解压并保留同级 `_internal` 文件夹。

## 0.4.758（UXP 0.3.266，目录版）

- 切回 Photoshop 后，处理首个字母、数字或空格前会核对当前焦点和输入法状态，减少工具快捷键变成拼音的情况。保留所选输入法、键盘布局和编辑框的输入能力。
- 修复在图层面板按 Esc 取消编辑后紧接着按 Tab，菜单偶尔刚出现就关闭的问题。菜单先显示，等 Photoshop 处理前一个按键再接收键盘焦点。
- 改进锁屏、切换桌面和唤醒时的按键收尾，取消中断的长按、临时聚焦和未完成的图层菜单交接。合并重复的漏键报告，避免连续重装钩子。
- 后台复核 Photoshop 内的快捷键连接和输入保护状态。确认失效后重新连接，结果未知的请求保留原记录，不自动重发。

### 实测范围

在 Windows 的 Photoshop 24.0.1 上，使用隔离文档和受前台校验的自动按键，按正常、双核低优先级两种配置复测。切回后首个 V 切换到移动工具，小狼毫在图层重命名中能组字和选词，退出编辑后 V 再次生效。模拟唤醒通知后，长按提示取消，Tab 可以再次打开菜单。真实睡眠唤醒、实体键盘、其他输入法和其他 Photoshop 版本仍待验证。

本机两组配置下，各连续复测 6 次 Esc 后紧接 Tab。菜单均保持打开，取消的数值未写入。快速输入填充值后直接按 Tab 的两次样本中，窗口在 13–14 毫秒内显示，等 Photoshop 处理完输入后，约 0.50–0.56 秒可操作。

### 安装

请保存原稿并正常退出 Photoshop，更新主程序后重新打开 Photoshop。已加载 UXP 0.3.266 时无需另装插件。[手动下载后端 ZIP](https://github.com/mianxiu/151500px-menu/releases/download/v0.4.758/151500px-menu-Backend-0.4.758.zip)后，按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)完整解压并保留同级 `_internal` 文件夹。

## 0.4.757（UXP 0.3.266，目录版）

- 用默认 Tab 快捷键时，在图层面板改完不透明度、填充或图层名，可以直接按 Tab 结束编辑并打开菜单，省去先按 Enter 的步骤。
- 快速输入数值后，圆环先在按键位置显示。Photoshop 确认编辑结束后才允许操作并读取当前图层。重命名会等输入结束，保留输入法选词。等待时按 Esc 可取消打开菜单。
- 改进 Tab 漏键保护，减少误隐藏工具栏和面板。文字编辑、带修饰键的 Tab 和自定义唤出键保留原有行为。
- 调整羽化、密度和智能对象按钮在菜单换侧时的位置，改进字体预览和按行拆分时的空行识别。
- 更新器优先尝试两条镜像线路，再尝试 GitHub。安装前仍核对官方发布的文件大小、SHA-256 和版本。

### 实测范围

在 Windows 的 Photoshop 24.0.1 上，通过受前台和目标校验保护的自动按键，在正常和双核低优先级下复测。普通 Tab 的窗口可见时间为 8–12 毫秒，连续输入两位数字并立即按 Tab 为 9–14 毫秒，图层重命名为 54–61 毫秒。连续输入时，Photoshop 仍需逐个处理数字，实测从按键到窗口启用为 219–498 毫秒。以上为本机样本，未覆盖其他宿主版本、实体键盘和所有输入法。

### 安装

已加载 UXP 0.3.266 时只需更新后台。旧版下载失败时，可[手动下载后端 ZIP](https://github.com/mianxiu/151500px-menu/releases/download/v0.4.757/151500px-menu-Backend-0.4.757.zip)，按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)完整解压并保留同级 `_internal` 文件夹。

## 0.4.750（UXP 0.3.266，目录版）

- 下载更新时，如果 GitHub 直连过慢，备用镜像又全部失败，后台会回到原始 GitHub 地址再尝试一次。最后一次下载允许低速继续传输，仍受连接和总时长限制。
- 镜像跳转到不受信任的地址时，后台拒绝跳转。已经下载且未改动的部分可以续传。安装前仍要核对大小、完整 SHA-256 和版本。
- 改完图层不透明度或填充后，鼠标仍停在数值框上时，Shift+CapsLock 可以切换大小写，Shift+CapsLock+W／S 可以扩展选层。正在输入时保留原生按键行为。
- 包含 0.4.749 的渐变叠加快速 Z、减少 COM 调用和更新检查修复。

### 安装

本次下载使用当前安装的更新器。从旧版升级时若仍下载失败，可以[手动下载后端 ZIP](https://github.com/mianxiu/151500px-menu/releases/download/v0.4.750/151500px-menu-Backend-0.4.750.zip)，按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)完整解压并保留同级 `_internal` 文件夹。已加载 UXP 0.3.266 时只需更新后台。

## 0.4.749（UXP 0.3.266，目录版）

- 在渐变叠加里快速按 Z 并点击画布，切回 Photoshop 时尚未完成的视图读取不再挡住第一下。实时预览时，连续点击按回执顺序缩放，拖动仍会合并中间位置。
- 重新打开草稿或尚未修改渐变时，松开临时导航键可通过 UXP 核对视图并恢复工具，减少对 Photoshop COM 的调用。旧宿主仍保留兼容路径。
- 开启自动检查时，后台升级后重新核对正式版本。检查失败或本机版本高于公开版时，约 15 分钟后再查。安装包下载和安装仍需确认。
- 发行清单下载中断时尝试备用来源。旧校验附件下架时重新查询正式版。暂存文件丢失或安装前校验失败后，可以重新下载并校验。

### 安装

从 0.4.748 升级只需更新后台。手动安装请完整解压后端 ZIP，保留同级 `_internal` 文件夹。使用旧版插件时请按[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)更新到 UXP 0.3.266。

### 验证范围

在 Windows 和 Photoshop 24.0.1 上验证了正常配置和双核低优先级配置。其他 Photoshop 版本和网络环境未实测。

## 0.4.748（UXP 0.3.266，目录版）

- 在图层面板改完图层名、不透明度或填充，按 Enter 后立即按 Tab，可打开默认菜单。仍在输入时保留 Photoshop 原有的 Tab 行为。
- 使用 Shift+CapsLock 切换大小写。Shift+CapsLock+W／S 扩展选层时不会切换大小写。可在后台「快捷键」搜索「切换大小写」查看组合键。
- 下载中断时尝试其他可用连接。官方附件已下架时重新检查一次最新版，使用新版本的校验文件重新下载。安装重启时直接核对 Windows 进程身份，减少对 WMI 的依赖。
- Photoshop 24.0.1 上，符合条件的单层 RGB 纯色和矢量蒙版预览可直接使用 UXP 和已加载的滤镜。文字智能对象写入仍走独立 COM 进程。
- 取消渐变叠加预览后同时核对效果、当前历史状态以及撤销和重做记录顺序。无法确认时保留待核对状态，避免重复撤销或重发修改。

### 安装

请同时更新后台和内置 UXP 插件，保存文档并重启 Photoshop 后，在后台确认已加载 0.3.266。手动安装时请完整解压后端 ZIP，保留同级 `_internal` 文件夹。详见[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)。

### 验证范围

在 Windows 和 Photoshop 24.0.1 上测试了正常配置与双核低优先级配置。其他 Photoshop 版本及其他网络环境未实测。

## 0.4.747（UXP 0.3.265，目录版）

- 将旧版 Photoshop 预览、文字智能对象写入和兼容视图读取的 COM 调用移至独立进程。后台可以继续报告状态。打开或关闭菜单时不会把正在执行的修改重复提交。
- Photoshop 24.0.1 上，普通形状及填充图层的渐变预览在当前视口、图层和已加载滤镜符合条件时直接使用 UXP。无法确认请求结果时保留原记录，暂停新的修改。
- 后台区分等待 Photoshop 返回、COM 通道断开、收据身份不符、退出回执保存失败和等待 UXP 核对结果。输入状态检查不再额外启动 COM 脚本。

### 验证范围

Windows 上的 Photoshop 24.0.1、UXP 0.3.265，正常配置与双核低优先级共 208 轮隔离文档测试，覆盖切层、渐变和蒙版预览、取消恢复及提交后一次撤销。另在实际菜单中验证独立进程、并发查询和 Esc 恢复。其他 Photoshop 版本未实测。工作进程失联或脚本未返回时，不能凭超时判定写入成功或回滚完成。

### 安装

从 0.4.746 升级只需更新后台，UXP 版本保持 0.3.265。手动安装请完整解压后端 ZIP 并保留同级 `_internal` 文件夹。详见[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)。

## 0.4.746（UXP 0.3.265，目录版）

- 修复 Photoshop 24.0.1 在形状或渐变预览期间遇到并发查询，确认或取消后仍提示占用的问题。后台会避开同时执行的脚本。若原调用正常返回空字符串，将核对本次脚本的独立标识和原始收据，不会重发修改。
- 画布菜单右键打开形状钢笔等工具后，快速划过调色面板不会提前应用。点选颜色后移出即可绘制。读取设置时显示小型旋转图标。
- 颜色面板在任一侧展开时，羽化、密度与单层智能对象跟随面板显示在下方。填充、描边、吸管、交换按钮与右下快捷操作使用同一组样式。
- 有文档但没有选中图层时，画布菜单仍可新建空白层、纯色填充和支持的调整层。依赖选层的操作仍须先选中目标。

### 验证范围

在 Windows 的 Photoshop 24.0.1 和 UXP 0.3.265 上，分别以正常配置和双核低优先级验证并发读取、取消恢复、提交读回及一次撤销。未验证其他宿主版本上的同类故障。Photoshop 本身未返回、收据不匹配或回滚无法确认时，仍会保留原任务并暂停修改。已存在的未知记录不会被改写。

### 安装

完整解压后端 ZIP，保留同级 `_internal` 文件夹。从 0.4.742 升级时，请保存文档、正常退出 Photoshop，更新内置插件后重新启动 Photoshop，确认加载 UXP 0.3.265。详见[安装说明](https://github.com/mianxiu/151500px-menu/wiki/Installation)。

## 0.4.742（UXP 0.3.264，目录版）

- 在画布菜单右键点形状工具时，Photoshop 会提前切到所选工具，并读取当前填充和描边。移出普通调色面板即可按下拖画，无需等菜单消失。
- 在应用前按 Esc 可放弃本次设置，返回打开面板前的工具。切换文档、选择其他图层或手动更改工具后，旧面板不会覆盖新的目标。
- 保留底部渐变条的操作方式，在画布上按下才会应用。选中已有形状并修改样式时，新设置用于接下来绘制的形状。
- 提前选择工具需要 Photoshop 加载 UXP 0.3.264。请保存文档、正常退出 Photoshop，更新内置插件后再打开 Photoshop。

## 0.4.741（UXP 0.3.263，目录版）

- 修复 Tab 或 CapsLock 松开后偶尔仍被当作按住的问题。收到同一键盘的松键记录后，快速再按可开始新操作，迟到的旧记录不会取消新按键。
- 默认用 Tab 唤出时，如果热键钩子漏掉按下事件，Photoshop 端确认当前为非输入区并拦下该键后，会按鼠标所在区域打开并固定圆环。切换焦点、进入输入框或已有菜单打开时，会丢弃过期请求。
- 分别检查 Tab 和 CapsLock 的按键回调。持续没有响应时尝试重新挂接键盘钩子，鼠标钩子异常不再阻碍键盘恢复。恢复时不会重新执行图层命令。
- 在 Photoshop 编辑文字时，正常切换 CapsLock 大小写不再误报为漏键。快捷键设置保持不变。

## 0.4.740（UXP 0.3.263，目录版）

- 默认按 Tab 打开菜单，按住 CapsLock 使用图层组合键。切回 Photoshop 时按当前前台进程处理，避免上一次停留的输入面板挡住首键。切窗或切换配置后，已按下的键保持原来的处理方式直到松开。
- 在 Photoshop 编辑文字时，单按 CapsLock 可切换大小写，Tab 交给输入区处理。保留 Ctrl+Alt+CapsLock、修饰键加 Tab、对话框和自定义组合键的原有规则。
- 鼠标还在其他显示器时，键盘唤出的通用菜单会放在 Photoshop 可见区域内。鼠标位于图层面板或画布时，仍从相应区域打开菜单。
- 修正先前拦截的 Tab 掩盖后续漏键的情况。原生组件独立核对 Tab 回调和键盘输入，发现钩子持续无响应时触发恢复。不会重放图层命令。
- 修正「形状钢笔」右键调色在重复使用、当前工具已经是钢笔或没有选中图层时失败的问题。更新后请确认 Photoshop 实际加载 UXP 0.3.263。

## 0.4.737（UXP 0.3.262，目录版）

单选本工具生成的矢量文字对象，打开「文字源」，在排版窗口右下角点「转为普通文字层」。确认前可查看将丢失的图层效果和蒙版。取消会保留原对象。转换后可用 Photoshop 的文字工具继续编辑，一次撤销恢复原对象。

- 保留可核对的正文、混合字符样式、段落设置和图层位置。需要 RGB 8 位、水平单栏、可读取文字源的嵌入对象。
- 转换前重新检查原对象内容、选中图层、草稿和历史记录。已有像素选区或不支持的变换会阻止转换。
- 改进窄长文字智能对象的缩略图识别，兼容重开 PSD 后较短的选中角线。实体鼠标双击仍待复验。
- 后台 0.4.737 配套 UXP 0.3.262。更新内置插件前请保存文档并退出 Photoshop。

自定义制表位、嵌套样式、跨框串排和段落保持仍在源码原型中。正式版排版窗口暂未开放这些设置。

[实机记录与串排原型](docs/TEXT-737.md)

## 0.4.736（UXP 0.3.261，目录版）

- 固定菜单横跨两块相邻屏幕时，鼠标瞬移到另一屏的按钮可能在第一次点击时跳回接缝。现在菜单会在空闲、没有按住鼠标键且落点仍在本菜单内时同步位置。不会重放点击，也不会修改系统的指针限制。
- 指针临时停在受限的屏幕接缝时，松开菜单键不会选中接缝处的命令。剪贴板悬停、渐变占位展开和形状设置移出提交会等指针离开受限边缘。
- 普通文字层点「按行分组」后，编辑画布直接显示编号分组框。框内正文沿用原段落排版宽度，避免边距挤出额外换行。缩放时复用排版结果，混合样式分组沿用原字符位置。

## 0.4.735（UXP 0.3.261，目录版）

- 段落框内靠近行首或行尾拖动时，优先选择文字，避免误改框宽导致拆分禁用。拖动边线或方形手柄仍能调整尺寸。
- 普通文字层使用「按行分组」时，单个自动折行段落前后有空行也能拆分。保留文字样式对应关系，修复末尾空行导致逐行排列预览无效的问题。已有多段正文仍按手动换行分组。
- 画布右键设置形状时，渐变条移至底部，移入时间轴可展开色盘。填充、描边和绘制类型可直接切换。宽度为 0 的描边按无描边显示，只改填充时保留原描边设置。快速拖动绘制时，在松开前补齐最后的鼠标位置，减少矩形尺寸偏小的情况。
- 修复自由变换未确认时画布上的 Tab 菜单可能失效的问题。文字和数值输入仍由 Photoshop 处理。
- 改进渐变叠加在历史记录已满、使用中文默认阴影轮廓时的写入核对。后台会核对迟到的插件回执，未确认的写入不会自动重发。

## 0.4.734（UXP 0.3.258，目录版）

- 修复图层样式中使用「感知」或「线性」插值后提示“渐变叠加颜色、位置或参数读回不符”的问题。多层叠加分别保留每层的插值方式。
- 形状调色面板靠近工作区下沿时整体上移，保持色盘大小。切换填充和描边时，顶部按钮位置保持一致。
- 优化画布形状菜单移出后立即拖动的处理。提前记录画布上的首次按下，缩短工具设置等待，保留快速拖动的起点和终点。

## 0.4.733（UXP 0.3.257，目录版）

- 画布菜单的直线工具右侧新增「形状钢笔」。左键直接进入形状模式，右键可以先设置填充和描边。
- 右键打开形状面板时，读取 Photoshop 当前的填充、描边、线宽和线型，包括在 Photoshop 中手动修改的设置。移出前按 Esc 可取消。
- 修复三角形设置移出时可能弹出的程序错误。选中形状或填充图层并更改样式时，会先取消图层选择，避免改到旧图层。
- 调整选色后立即拖动的处理。工具设置尚未完成时，暂存同一画布上的首次按下，待 Photoshop 确认工具与样式后再交给画布。

## 0.4.731（UXP 0.3.256，目录版）

- 在画布菜单中，左键点形状图标直接切换工具。右键点图标可以先设置填充和描边，支持无、纯色、渐变和图案，还可调线宽，切换实线或虚线。
- 光标移出面板后，所选样式会成为 Photoshop 对应 U 工具的绘制默认值。拖动画布即可绘制。按 Esc 取消设置，当前图层保持不变。
- 渐变叠加编辑器的「新增」移到左侧样式列表底部，点「＋」复制当前样式。单层渐变填充原来的加号保留。

## 0.4.730（UXP 0.3.255，目录版）

- 在 Photoshop 非输入区唤出操作菜单后立即按 Esc，即使窗口还没显示，也能取消这次打开。过期的关闭请求不会取消后来打开的菜单或预览。
- 在渐变编辑面板快速移动鼠标后直接单击，按下和松开都使用当次消息的坐标。无需先在目标按钮上晃动鼠标。

## 0.4.729（UXP 0.3.255，目录版）

- 在 Photoshop 非输入区，Tab 主钩子漏接时由 Photoshop 消息队列独立检查这次按键，并请求恢复主钩子。保留 Shift+Tab、其他组合键和输入框的原生行为。
- 在画布快速交替按 A、V、T 时，按实际松键顺序处理重叠的按键，避免上一工具的状态覆盖本次切换。保留中文输入法和系统键盘布局。
- 渐变视图优先通过已连接的 UXP 读取。兼容旧版 Photoshop 的 COM 调用单独执行。预览结束等待超时时保留原记录，收到匹配的最终结果后自动核对。未确认的修改不会重发。
- 右键托盘图标可选「重启后台」。原后台正常退出后重新启动后台、菜单和热键组件，保留设置和草稿。仍有 Photoshop 操作执行时会提示等待。
- 像素、文字、组、智能对象和调整图层在「图层样式」下点击「渐变」才打开编辑器。更新包下载支持在本次下载中续传，并核对完整文件校验值。

## 0.4.724（UXP 0.3.255，目录版）

- 新建纯色填充层时，由 Photoshop 在创建时直接使用当前前景色，避免插件预先读取或转换颜色失败导致无法新建。纯色填充层支持快速调色和还原原色。修复从填充切到描边后，零宽描边调色不可见的问题。
- 在图层面板唤出菜单。单层渐变填充的时间轴左上角增加「＋」。点击后可编辑两条渐变，应用时把原填充改为首个色标的纯色，把两条渐变写入图层样式。透明区域会露出新底色，可一次撤销。
- 填充渐变和渐变叠加并存时，移入上区编辑填充，下区编辑图层样式。像素、文字、组、智能对象和调整图层可从「图层样式」进入。修复隐藏最后一条渐变后无法重新编辑的问题。

## 0.4.723（UXP 0.3.253，目录版）

- 修复渐变编辑中旋转画布、按 Z 缩小后，再按 F 偶尔无法聚焦的问题。
- 优化 Photoshop 24.0.1 上旋转后的 Z 缩放与视图读取。松开 Z 后，等控制柄重新出现即可继续编辑。控制柄恢复时间仍会波动。

## 0.4.721（UXP 0.3.252，目录版）

- 在单选的 RGB 8 位或 16 位形状、像素和文字图层上，可从「编辑叠加渐变…」创建第一条渐变叠加。删除最后一条需确认，其他效果保留。
- 左侧列表支持双击改名、勾选显隐、上下拖放排序。应用后保存分层 PSD，名称和顺序随文件保留。Photoshop 自带面板仍显示效果类型。
- 修正「减去」「划分」保存为普通混合的问题。优化旋转后 Z 的工具恢复和视图读取，扩展 Photoshop 24.0.1 大画布的实时预览范围。松键后控制柄仍可能稍后出现。

## 0.4.715（UXP 0.3.246，目录版）

- 在「编辑叠加渐变」的时间轴上，可从已有渐变新增独立副本，删除到只剩一条，调整顺序、显隐、混合模式和整条不透明度。点击「应用」一起写入，按 Esc 取消。
- 优化 Photoshop 24.0.1 旋转后的 F 聚焦和 Z 缩放。按 R 暂停预览后，保留草稿，下一次实际修改时恢复预览。松开 Z 后，控制柄仍可能需要短暂等待。
- 兼容原有的多条叠加草稿，改进数值输入回车后焦点交还 Photoshop 时的预览处理。

## 0.4.710（UXP 0.3.241，目录版）

- 修复 Caps+C 复制渐变叠加和投影后，Caps+V 粘贴到已有样式的组时没有变化或提示失败的问题。现在调用 Photoshop 的图层样式粘贴命令，支持从 Photoshop 直接复制样式，未选中的子层保持原样。
- 菜单绑定为 Tab 时，Photoshop 主窗口可在非输入区域接管主热键钩子漏掉的单独 Tab，打开菜单并防止工具条和选项栏意外隐藏。Shift+Tab 保留原生行为。
- 同一图层的多条渐变叠加都已启用且可编辑时，可用「上移」「下移」调整顺序。修改和排序一起应用，也可按 Esc 取消。

## 0.4.706（UXP 0.3.239，目录版）

- 修复 Caps+C 复制图层样式后，Caps+V 无法粘贴到图层组的问题。选中组时只给组本身添加效果，保留未选中子层的样式。可以从组复制，也可以同时选中组和普通图层，整批粘贴可一次撤销。
- 同一图层已有多条可编辑的渐变叠加时，点击「叠加」切换条目，各自保留修改。应用一次即可写入全部修改，按 Esc 可取消。
- 修复部分画布旋转后大幅缩小、再次按 F 聚焦后无法继续预览渐变的问题。修正菜单首次显示耗时记录，避免漏记和沿用上一次按键的时间。

## 0.4.701（UXP 0.3.235，目录版）

- 在 Photoshop 24.0.1 的渐变编辑中，按住 R 旋转时暂停预览并保留草稿。松开后可继续用 Z 缩放、F 聚焦，修改参数或拖动控制柄时再恢复预览。也可直接应用草稿或按 Esc 取消。
- 缩短旋转后 F 聚焦和 Z 松键后的等待。修复大幅缩小再聚焦时，因画布宽高分别取整导致渐变预览无法继续的问题。普通图层聚焦和 Shift+F 独显沿用原操作。
- 修复浮动面板靠近控制柄时渐变编辑器被画布遮挡的问题。形状纯色面板按可用高度和历史色数量调整布局，减少空白。

## 0.4.684（UXP 0.3.229，目录版）

- 修复新建纯色填充图层时偶发的「前景色读取失败」。创建前先读取当前颜色，常规读取异常时改用 Photoshop 原生颜色数据。两次都无法确认颜色，或读取期间切换了目标图层时，取消创建，不留下空层。
- 优化 Photoshop 24.0.1 上的渐变预览。首次进入未修改的渐变时提前核对目标和视口，连续调整时合并部分读写。修复输入角度后继续用 R 拖动时丢失焦点、预览回退的问题。

## 0.4.676（UXP 0.3.226，目录版）

- 修复切换工具或新建图层后立刻重开画布菜单，上一项操作的完成提示把新菜单一起关闭的问题。操作成功、按键和鼠标松开后重新核对当前选层，再启用「新建纯色填充图层」等按钮。
- 画布菜单在没有可用选区快照时主动请求当前图层。保留菜单、宿主会话和写入目标校验，画布不展开图层面板专用的形状编辑器。
- Windows Photoshop 24.0.1 英文界面、200% 缩放，使用本机配置的 Tab 唤出菜单。旧版切换矩形工具后立即重开可复现自行关闭。新版正常与双核低优先级均验证图层面板新建纯色、切换矩形后重开画布新建纯色、连续新建空白层和纯色层。两次 Ctrl+Z 分别回到空白层和起始图层。未实测其他 Photoshop 版本。

## 0.4.675（UXP 0.3.226，目录版）

- 修复 Photoshop 24.0.1 同步渐变预览中按住 R 拖动时画布不转、旋转后继续输入角度可能取消预览的问题。Esc 恢复原渐变，保留已旋转的视图。
- 连续输入渐变数值时，合并中间画面的绘制。拖动旋转时跳过已过时的位置，保留松手位置。

**使用条件**　显示 Photoshop 的工具选项栏，关闭旋转视图工具的「旋转所有窗口」，按住 R，等旋转工具就绪后在画布上拖动。仅在能确认当前窗口和角度框时启用。若工具栏隐藏或无法识别，请先结束渐变编辑再旋转。

**已知限制**　本机仅实测 Windows Photoshop 24.0.1 英文界面。旋转后可能需要稍等才能继续编辑，实测松手到视图回执约 0.6–0.9 秒。首次预览和连续修改仍慢于 Photoshop 原生对话框。

内置 UXP 0.3.226。升级前请保存文档并退出 Photoshop，完整解压 Backend 压缩包，保留同级 `_internal` 文件夹。启动后台，完成插件更新后再打开 Photoshop。

## 0.4.672（UXP 0.3.225，目录版）

- 在 Photoshop 24.0.1 支持的同步预览中，按住 R 再拖动时保留当前渐变预览，减少意外取消和重开。松开后可继续编辑，按 Esc 取消可恢复原始渐变。
- 提前查找已加载的 .8li 组件，减少重复的进度文件读写。保留文档、图层和样式校验。

**已知限制**　实时预览中按住 R 拖动仍可能无法旋转画布。请先结束渐变编辑再旋转。首次预览和连续修改的画面响应仍慢于 Photoshop 原生对话框，尚未测得整体提速。

内置 UXP 0.3.225。升级前请保存文档并退出 Photoshop，完整解压 Backend 压缩包，保留同级 `_internal` 文件夹。启动后台，完成插件更新后再打开 Photoshop。

## 0.4.671（UXP 0.3.224，目录版）

- 在 Photoshop 24.0.1 的受支持视口中，渐变预览使用同步 .8li 回执。连续输入角度时减少中间写入和控制柄重绘，修复窗口处理变慢时预览意外退出的问题。
- 同一图层已有多条渐变叠加样式时，可在修改前选择要编辑的一条。角度可输入到 0.01°。放大时间轴后可以按住右键拖动平移，也可以一起收藏渐变类型和过渡。
- 文字排版窗口左下角常驻色板。sRGB 8 位文档中，默认自动范围下选字改选区，未选字改整层。修复部分文字样式写回和读回校验问题。

**已知限制**　Photoshop 24.0.1 实时预览时请先避免按住 R 拖动画布。该操作可能中断预览，取消后历史记录可能与操作前不一致。建议先结束渐变编辑再旋转视图。连续改色的屏幕响应仍有优化空间。

内置 UXP 0.3.224。升级前请保存文档并退出 Photoshop，完整解压 Backend 压缩包，保留同级 `_internal` 文件夹。启动后台，完成插件更新后再打开 Photoshop。

## 0.4.658（UXP 0.3.218，目录版）

修复图层面板靠左时「文字排版」被「选择相邻图层」遮住的问题。文字排版、文字源和编辑表格跟随填充面板的方向，显示在圆环靠近画布的一侧。画布菜单的「新建文字」和「表格」也随之对齐。

内置 UXP 保持 0.3.218。完整解压 Backend 压缩包后运行 `151500px-menu.exe`，保留同级 `_internal` 文件夹。

## 0.4.657（UXP 0.3.218，目录版）

- 画布叠加渐变复用色带采样，减少拖动色标、透明度和中点时的重复计算。时间轴与画布控制柄可以更快地跟随调整。
- Photoshop 24.0.x 独立预览会合并连续拖动时的中间位置。松手后优先绘制最终位置，拖动时画布可能跳过部分中间效果。
- 首次切换渐变类型时，旧版预览最多等待 240 毫秒，让紧接着的视图操作有机会先执行。已经开始的 Photoshop 重绘仍需等它完成。
- Caps+X 移动图层后不再弹出成功提示。修复按过 F 聚焦后，Esc 可能无法取消图层移动的问题。

内置 UXP 保持 0.3.218。完整解压 Backend 压缩包后运行 `151500px-menu.exe`，保留同级 `_internal` 文件夹。

## 0.4.653（UXP 0.3.218，目录版）

- 渐变时间轴可以停在任意两个色标之间。拖动、调节两端手柄、滚轮缩放和松手后都保留视图位置。删除时仍保留最后一个色标。
- 缩放条上沿的小菱形标出透明度中点，下沿标出颜色中点。它们随中点调整和渐变反向更新，拖动标记处仍可平移视图。

内置 UXP 保持 0.3.218。完整解压 Backend 压缩包后运行 `151500px-menu.exe`，保留同级 `_internal` 文件夹。

## 0.4.652（UXP 0.3.218，目录版）

- 渐变时间轴的百分比标尺改用更小的字号。悬停在下方总览条时，滚轮缩放时间轴，Shift 加滚轮平移。缩放分段移到「对比原图」右边，移除「加色标」「加透明度」「删除」三个按钮。点击轨道空白可添加，拖出轨道或按 Delete 可删除。
- 颜色与透明度轨道显示菱形过渡中点，左右拖动调整，双击恢复 50%。节点过近时可放大时间轴或在参数页调整。
- 叠加编辑中，画布导航按键按下时提前让出鼠标，松键与松鼠标后尽早核对视图。Photoshop 正在执行的重绘或预览恢复仍可能需要等待。
- 在 Photoshop 内用 Caps+X 移动图层时，如果插件收到按下却漏掉松开，核对同一键盘的按下与松开记录后会及时清理按键状态。保留当前快捷键配置，不重放操作。其他程序先拦截的按键仍可能无法触发。
- 连续拖动渐变色标、颜色或蒙版滑条时，新的预览值共用当前帧剩余的等待时间。应用和取消仍优先处理。旧版 Photoshop 的叠加渐变会复用相同预览消息的解析结果，并在调整后短暂加快读取。
- 空闲时减少热键状态的重复扫描。新的按键到达后，过期的状态检查不会清除新按下的键。

内置 UXP 保持 0.3.218。完整解压 Backend 压缩包后运行 `151500px-menu.exe`，保留同级 `_internal` 文件夹。

## 0.4.648（UXP 0.3.218，目录版）

- 渐变编辑中按 Z、空格或 R 时，立即通知后台让出画布。F 聚焦结束后，若没有其他导航操作，立即重新核对画布位置，缩短可继续拖动色标前的等待。
- Photoshop 24.0 的渐变预览写入途中若已收到更新的值，跳过一次过时画面的重复刷新。保留逐次读回校验、取消恢复和一次撤销。已开始的 Photoshop 重绘仍需等待完成。

内置 UXP 保持 0.3.218。完整解压 Backend 压缩包后运行 `151500px-menu.exe`，保留同级 `_internal` 文件夹。

## 0.4.647（UXP 0.3.218，目录版）

- 修复反复右键渐变预设或时间轴时编辑窗口意外退出的问题。右键可打开对应菜单，关闭菜单后仍可继续编辑。
- 加高渐变条和两条节点轨道，左右稍微收窄，刻度、色标和总览条保持对齐。预设提示固定在整组旁边，移动到其他预设时只更新内容。
- 缓存最近渐变和收藏的缩略图采样。重复悬停时复用结果，改动历史记录后更新。旧版 Photoshop 实时预览仍需要等待宿主重绘。
- 切换渐变类型后，若仍按住画布导航键，编辑器会在预览就绪后再次核对焦点并让出画布。Photoshop 24.0 的渐变编辑器正常应用或取消时，利用脚本退出后的画布刷新，减少重复等待。

内置 UXP 保持 0.3.218。完整解压 Backend 压缩包后运行 `151500px-menu.exe`，保留同级 `_internal` 文件夹。

## 0.4.646（UXP 0.3.218，目录版）

- 渐变时间轴放大、平移或调整总览范围后，视野里至少保留一个颜色标记。空白区会就近显示色标，按住 Shift 滚轮平移可以跨过大段空白。色标位置、选区和渐变内容不变。
- 渐变角度控件移到工具栏右端，最近渐变放在总览条下方，还原和对比放在底栏左侧，快捷键提示靠右。
- 修复旧版 Photoshop 拖动色标后实时预览占用画布、Z、F、R 和空格无法响应的问题。导航时先结束临时预览，保留编辑草稿，继续调整后再预览。
- 改善图层移动、复制和粘贴等操作完成后的黄色提示。收到已核验的结果后，先画好底色和文字，再一次显示。提示保持静止时不再反复测量、置顶和重画。
- 保留提示位置、两秒显示时长和鼠标穿透。切换应用或重新打开菜单后隐藏提示，等待 Photoshop 完成的进度提示仍显示动画。

内置 UXP 保持 0.3.218。完整解压 Backend 压缩包后运行 `151500px-menu.exe`，保留同级 `_internal` 文件夹。

## 0.4.645（UXP 0.3.218，目录版）

- 文字排版打开背景时，把文字位置和目标信息放在同一次 Photoshop 读取中。取图后仍会核对文档、图层和历史。宽幅透明画布减少逐行处理。
- 字体样本按实际绘制任务转换字体名，减少下拉列表滚动时的重复工作。图层移动复用同一字体下的按钮测量结果，多选图层减少重复复制。
- 相同的渐变和蒙版预览值不再重复唤醒写入线程。确认、取消和恢复仍独立处理。后台状态与更新检查减少重复文件读取。

内置 UXP 保持 0.3.218。更新前请保存工作并退出 Photoshop，解压完整 Backend 目录后运行 `151500px-menu.exe`，等待画布背景组件安装完成后再启动 Photoshop。

实测条件与覆盖范围见[性能记录](PERFORMANCE.md)。

## 0.4.644（UXP 0.3.218，目录版）

- 加快菜单、图层、剪贴板、排版和渐变共用的 UXP 连接核对。连续操作优先检查当前进程和插件位置，进程变化或存在多个插件位置时重新查找。每次操作继续核对实时会话。
- 加快长文本预览、编号、查找替换和拆分。正文未变时直接沿用文字位置，减少重复字符编码。列表段落按边界查找原缩进。
- 图层搜索和排版背景可在文件就绪后立即读取。减少后台空闲时的进程扫描，以及状态查询中对插件文件的重复检查。

实测条件与覆盖范围见[性能记录](PERFORMANCE.md)。

## 0.4.643（UXP 0.3.218，目录版）

- 修复文字排版中撤销列表编辑时可能停在重新编号前的问题。换行、缩进和多行粘贴触发的自动编号随该次编辑一起撤销或重做。恢复已有列表时，同步还原编号格式、起始值和选区。
- 按住 Caps 时，画布右下角改用跟随主题的圆角分段提示条。松键隐藏，鼠标可以穿透。固定菜单不再显示底部的 c／v／f／w／s 小按钮，原快捷键设置保留。

## 0.4.642（UXP 0.3.218，目录版）

- Caps+X 的提示合到画布底部。选中一个图层时显示来源名称，选中多个时显示标记数量。选好目标后，悬停可用按钮只显示蓝线，禁用按钮仍提示原因。
- 已标记的图层旁显示黄色细条。多选时保留未选行之间的空隙。标记不拦截点击，不更改图层标签或文档历史。无法可靠定位时，保留底部提示。
- 窗口模式下，浮动面板挡住图层列表右边缘时，可从可见性图标旁识别高亮行。移动 Photoshop 主窗口后，按钮与标记跟随面板重新定位。

## 0.4.641（UXP 0.3.218，目录版）

- 按 Caps+X 后可滚动图层列表、选择或改选目标，再点击「移到上方」或「移到下方」。切换工具、编辑文档、切换文档、离开 Photoshop 或打开普通菜单都会取消这次标记。单按修饰键不会取消。取消后原图层保留在原处，需要移动时重新按 Caps+X。
- 两个按钮分别贴近目标行的上、下边界。多选时按可确认的最上、最下两行定位。无法确认边界或空间不足时，按钮回到鼠标上下。
- 打开菜单时收起 Photoshop 已显示的图层名称提示，避免长图层名挡住按钮。

## 0.4.640（UXP 0.3.217，目录版）

- 选中文字层，从 Caps 菜单打开「文字排版」（原「画布排版」）。字体和字重列表与入口同宽，固定样字列的位置。重用已生成的样字，减少打开、筛选和切换字重时的闪烁及等待。
- 按 Caps+X 标记后，画布底部会显示移动模式和标记数量。选中目标后，「移到上方」和「移到下方」分别出现在鼠标上下，中间留给原图层。两项使用与菜单一致的圆角和描边。
- 在 Photoshop 工作区右键或按 Esc 取消移动，移除了单独的 ×。在图层上右键取消时不会同时弹出右键菜单。
- 选层通知会直接触发目标核对。悬停移动按钮时才识别图层行并绘制插入线，提交前仍核对文档和选区。

## 0.4.639（UXP 0.3.217，目录版）

- Caps+X 标记后，黄色提示出现在触发点右下方，靠近屏幕边缘时向内收。两秒后提示消失，标记继续有效。
- 选中目标后，悬停「移到上方」或「移到下方」显示移动数量、目标和方向，灰色选项显示禁用原因。提示优先放在按钮组上方，空间不足时避让到侧面或下方。
- 提示使用现有菜单的字号、圆角、留白和悬停延时。文字区域可点击穿透，取消按钮独立显示在移动选项旁。仍可按 Esc 或在按钮上点右键取消。

## 0.4.638（UXP 0.3.217，目录版）

- Photoshop 前台非输入区漏掉 Caps 时，后台核对按键前后的大小写状态、实体键盘按下和松开记录，以及 Photoshop 内的漏键通知。证据匹配且状态已改变时，松键后尝试恢复一次，指示灯可能闪一下。
- Ctrl+Alt+CapsLock 仍用于切换原生精确光标。切窗、输入文字、修饰键按下、超时或记录不匹配时跳过恢复。不改系统映射，不重放图层命令。
- 修正慢钩子测试工具的有效性判断。正常和双核低优先级各完成 14 组对照，本机未复现钩子被移除。

补发判定已通过原生专项。尚未捕获实体键盘在 Photoshop 内漏掉 Caps 的完整过程，不能确认所有漏键都能恢复，漏掉的菜单动作仍待补救。

## 0.4.637（UXP 0.3.217，目录版）

- 用 Caps+X 标记图层或组后，选择目标图层。目标名称、已标记数量和关闭按钮随移动选项显示。多选目标时显示目标层数。
- 「移到上方」「移到下方」沿用图层菜单的箭头图标。悬停高亮，能定位到单个图层行时显示插入线。点击才执行。禁用项悬停显示原因，分隔线和外框不会触发移动。
- 在浮窗上点右键、点击 × 或按 Esc 可取消。

本机 Photoshop 24.0.1、200% 缩放，正常与双核低优先级各用 Windows 合成按键和鼠标验证单层、多选、父子同选跨组移动，核对顺序、组结构、选区和一次撤销。分隔线、右键取消、禁用项与关闭按钮也已验证。实体键鼠、其他宿主和混合 DPI 尚待复验。

## 0.4.636（UXP 0.3.217，目录版）

- 排版窗口固定顶部字符栏、右栏提示和提交按钮的位置，更新高级字符与 OpenType 图标。列表、拆分模式下不可用的文字形态按钮保留位置并提示原因。
- 开启列表后，换行、删行和粘贴多行会重新编号。列表参数与正文一起撤销和重做。拆分编辑可在输入时重排，回车后光标跟随新画框，选区和输入法组字期间延后重排。
- 字体样本按需加载，已有字体目录可从本地缓存先行显示。后台忙碌时延后刷新，并核对 Photoshop 会话。缓存文件读写移到后台线程。
- 符合条件的点文字和段落框使用 DirectWrite 生成矢量 PDF。缺字、字形越过段落框或不支持的排版回到 Photoshop。拆分写回或更新已有文字对象后关闭独立窗口。
- 修复收起形状编辑面板后 Caps+X 仍被拦截的问题。精简圆环下方的常规信息，保留错误与恢复提示。后台退出时释放附加线程的输入钩子。
- 更新下载按最近约 5 秒的速度判断慢速切换。只有镜像清单或无法确认缓存来源时，必须从 GitHub 获取校验文件，无法确认则停止下载。

本机在 Photoshop 24.0.1、UXP 0.3.217 上分别用双核低优先级和正常配置，验证了 Tab 唤出、Caps+X 标记及取消、排版窗口显示及取消、接口拆分成两层和一次撤销。200% 缩放下检查了 3792×2016 和 1920×1080 窗口。列表撤销、回车后焦点和窄窗布局另有原生自测。尚未覆盖独立 1080p 屏、其他宿主及长期运行，也没有同条件的旧版速度基线。

## 0.4.635（UXP 0.3.217，目录版）

合入 PR #4（应用更新下载提速、Windows PAC 代理、国内镜像自动回退与实时速度显示），并修复代码审查发现的 64 位 WinHTTP 指针与 PAC 目标 URL 问题：
- **Windows PAC 自动代理与 64 位安全修复**：[application_updates.py](backend/application_updates.py) 在未配置静态系统代理时通过 WinHTTP 解析 Windows PAC 自动代理脚本，同时修正 64 位 Windows 下 `WinHttpOpen` 句柄未设 `restype=c_void_p` 截断、`LPWSTR` 指针被 `GlobalFree` 误传 `str` 导致泄漏/失败及直连下载未按目标 URL 解析 PAC 的问题。
- **GitHub 国内镜像自动回退与慢速切换**：保持优先 GitHub 直连/系统代理；直连失败、超时或大文件持续低于 `150 KB/s`（超过 5 秒）时自动按序回退 `gh-proxy.com → gh-proxy.org → ghfast.top`（系统代理失效时自动绕过直连镜像），全程保留 HTTPS 重定向白名单、版本元数据与官方 SHA-256 严格校验，镜像异常或篡改立即拒绝并切换下一源。
- **单遍解压校验与实时下载速度**：`unpack_package` 在流式解压时同步计算 `151500px-menu.exe` 与 `_internal` 的 SHA-256（避免二次全盘重读）；[ManagerPanel.h](native/ManagerPanel.h) 更新页在检查/下载阶段将状态刷新缩短至 400 ms 并实时展示下载百分比与速度（`KB/s` / `MB/s`）。

## 0.4.634（UXP 0.3.217，目录版）

修复调整形状填充、描边、颜色、蒙版或叠加渐变后按 `Tab` 键未应用修改的问题：
- **修复填充/描边/蒙版面板按 `Tab` 不应用**：[desktop.py](backend/desktop.py) 将 `menu_tools`（文字排版/表格/图层搜索/拆分面板）与 `color_editor`（形状填充/描边/蒙版调色面板）独立上报；[HotkeyHost.cpp](native/HotkeyHost.cpp) 仅在 `menu_tools` 打开（保留 `Tab / Shift+Tab` 列表缩进与输入框切换）或菜单未打开且处于 PS 文本/重命名输入态时放行 `Tab`，而在形状填充/描边面板打开时按 `Tab` 正常触发 `Toggle` → `WM_APP+22` → `commitShapeDraft()` 立即应用修改并收起；同时修复菜单以无焦点状态显示（前景仍停留在 PS 窗口）时 `localConfig.colorEditor` 为假而误发 `Hide` 丢弃改动的问题。
- **修复叠加渐变编辑器按 `Tab` 不应用**：[GradientNavigation.h](native/GradientNavigation.h) 与 [HotkeyHost.cpp](native/HotkeyHost.cpp) 在默认唤出键为 `Tab` 时，将 `Tab` 纳入叠加渐变应用热键（画布区或渐变停靠窗非文本输入态按 `Tab` 立即应用渐变并关闭，文本输入框内仍保留原 `Tab` 行为）。

## 0.4.633（UXP 0.3.217，目录版）

改进扩展插件提权安装体验并新增 6 项 100 分制后台自动化健康体检与可视化评分面板：
- **自带应用图标的自提权安装与一键合并授权**：
  - 新增 [elevated_install.py](backend/elevated_install.py) 并在 [main.py](main.py) 接入 `--elevated-install <job.json>` 受限提权模式；在打包版运行环境下，[filter_install.py](backend/filter_install.py) 与 [canvas_install.py](backend/canvas_install.py) 优先通过 `151500px-menu.exe` 自提权（`ShellExecuteExW("runas", ...)`）替代旧版无图标的 Windows 通用文件复制提权弹窗，使 Windows UAC 明确展示内嵌的 **PS MENU 应用图标**与产品名称（非打包开发模式自动回退 `IFileOperation`）。
  - 提权进程强制复验版本号、Photoshop 未运行、独立重算受信任 Photoshop `Plug-ins` / `Plug-ins\Generator` 目标目录（拒绝符号链接与目录穿越）、逐文件校验内置 SHA-256 及 `connection.json` 结构，并在写入失败时自动回滚恢复。
  - 在 [main.py](backend/main.py)、[manager_protocol.py](backend/manager_protocol.py) 与 [ManagerPanel.h](native/ManagerPanel.h) 新增「一键安装 / 修复全部扩展」（`extensions.install_all`），将 UXP、诊断滤镜与画布背景组件整合为单次操作，并把需管理员写入的滤镜与画布文件合并为**最多一次 UAC 确认**（沿用独立安装锁，不占用 Caps 操作锁），概览页附带清晰的 UAC 图标说明。
- **6 项 100 分制自动化健康体检与全绿评分 UI**：
  - 新增 [health_audit.py](backend/health_audit.py) 与 `health.audit` / `health.audit.export` 接口，自动按 6 大模块 100 分制打分：核心服务与权限（20 分）、扩展插件完整性（20 分）、按键 Hook 可靠性（20 分，含实时 `HotkeyHost.exe --self-test` 端到端验证）、菜单渲染与响应（15 分）、Photoshop 联机与版本（15 分）、输入法防干扰保护（10 分）。
  - 严格区分**离线已测全绿**（Photoshop 未启动时联机项如实标为「待联机」，不伪造通过）与**全绿 100/100**（全部 6 项满分），并针对每项异常自动附带一键修复入口（一键安装/修复全部扩展、桌面重启后台、启动 Photoshop）。
  - 在 [HostTheme.h](native/HostTheme.h) 与 [ManagerPanel.h](native/ManagerPanel.h) 中新增主题自适应的绿/黄/红/灰状态色、概览页健康体检摘要卡（含 6 段色条与评分）以及「体检与诊断」页 6 模块展开卡片、逐项 `[✓] / [!] / [✕] / [○]` 明细与体检报告导出；同时将 `hook_gap_in_next_ms`、`hook_gap_other_ms`、`power_throttling_disabled` 透传至 [diagnostics.py](backend/diagnostics.py) 供体检与诊断共享。

## 0.4.632（UXP 0.3.217，目录版）

落地按键 Hook 第三版计划批次 3（H-14、H-15、H-16、E-1 实验工具）与批次 4 基础双通道（D-1、D-6、D-3），并修复 `F2` 重命名图层与中文输入法恢复冲突：
- **H-14 进程电源节流禁用与高精度计时**：[HotkeyHost.cpp](native/HotkeyHost.cpp) 启动时调用 `SetProcessInformation(ProcessPowerThrottling)` 关闭执行速度与定时器精度节能节流（无需管理员权限）；钩子线程间隔改用高精度可等待定时器（`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`）配合 `QueryPerformanceCounter` 测量，并拆分上报 `hook_gap_in_next_ms`（在 `CallNextHookEx` 中等待外部慢钩子）与 `hook_gap_other_ms`（非外部钩子停顿），在 [ManagerPanel.h](native/ManagerPanel.h) 诊断页直接展示。
- **H-15 MenuHost 卡顿监测与超时容错**：[HostFrames.h](native/HostFrames.h) 为 `MenuHost.exe` 界面线程新增 >200 ms 卡顿看门狗，记录 `pump/font/draw/present` 分段耗时并上报 `menu.stall`；[desktop.py](backend/desktop.py) 为窗口监控中的 `_close_completed_menu` 同步消息增加 `ERROR_TIMEOUT`（1460）容错并记录 `menu.unresponsive` 事件，消除 `Window monitor failed` 异常刷屏；同步修正 [MenuHost.cpp](native/MenuHost.cpp) 自测对最浅 PS 主题灰底的断言。
- **H-16 诊断补齐与 `F2` 重命名输入法联动**：
  - [HotkeyHost.cpp](native/HotkeyHost.cpp) 修复默认唤出键改为 `Tab` 后非诊断模式下缺少触发记录的盲区（在 PS 进程范围内始终记录 `trigger.trace`），并修复按下 `F2` 触发 `RenameLayer` 时因 `blocked=true` 跳过 `LanguageProtect` 导致重命名无法自动恢复中文输入法的问题。
  - [desktop.py](backend/desktop.py) 与 [HostFrames.h](native/HostFrames.h) 对 `Photoshop activation click` 改为状态变化或 60 s 聚合输出（避免日志一天轮换 3 次），新增按键到菜单首帧端到端事件 `menu.e2e` 与 `menu.show_blocked`。
- **批次 4 双通道观测基础（D-1 / D-6 / D-3）与 E-1 实验工具**：
  - [FrameKeyProtocol.h](native/FrameKeyProtocol.h)、[HotkeyHost.cpp](native/HotkeyHost.cpp) 与 [InputContextFrame.h](native/InputContextFrame.h) 升级共享内存为 64 槽无锁事件认领环（`ClaimEntry`），扩展 PS 线程内只读漏键观测至 `CapsLock / Tab / Esc / F5 / F2` 全插件快捷键并上报具体 `vk`；[InputContext.cpp](native/InputContext.cpp) 与 [input_context.py](backend/input_context.py) 扩展只读队列钩子附着至 Photoshop 全部可见 UI 线程（主线程外仅做无锁只读观测）。
  - [HostWindow.h](native/HostWindow.h) 为本程序菜单窗口增加 `WM_KEYDOWN VK_ESCAPE` 自处理（非输入态按 `Esc` 直接收起，不依赖低级钩子）。
  - 新增独立 E-1 慢钩子实验工具 [test-slow-ll-hook.cpp](tools/test-slow-ll-hook.cpp)（仅延迟测试键 `VK_F23`，不影响日常键盘）。

## 0.4.631（UXP 0.3.217，目录版）

合入非 72 DPI 文字排版与自动行距预览修复、后台管理窗精简重构、一键暂停/恢复扩展及 `F2` 图层重命名快捷键，并修复代码核查发现的热键接线与预览生效问题：
- **非 72 DPI 段落框与 DirectWrite 自动行距预览修复**：
  - [text-geometry.jsx](generator/text-canvas/text-geometry.jsx)、[TypesetCanvas.h](native/tools/TypesetCanvas.h) 与 [text.js](uxp/offline-probe/src/text.js)（UXP `0.3.217`）统一非 72 DPI 文档下段落文本框的 points ↔ 文档像素换算（覆盖已有段落框预览、新建段落框拖拽、点文字转段落框及左边缘拖动偏移）。
  - [text_tools.py](backend/text_tools.py)、[ToolsPanelHost.h](native/tools/ToolsPanelHost.h)、[TypesetCanvas.h](native/tools/TypesetCanvas.h) 与 [FontSampleRaster.h](native/FontSampleRaster.h) 读取 Photoshop 实际 `autoLeadingPercentage` 并真正接入 `draftFormat()` 生效，同时以首段字号作为基准 em 防止混合字号段落首行下沉；[text.js](uxp/offline-probe/src/text.js) 归一化 `stylesMatch` 中 `size`/`leading` 的单位比较，并为 `imaging.getPixels` 补齐 `executeAsModal` 包装。
- **`F2` 重命名图层快捷键与快捷键导入/导出/过滤**：
  - [HotkeyHost.cpp](native/HotkeyHost.cpp)、[commands.py](backend/commands.py)、[settings.py](backend/settings.py)、[uxp_bridge.py](backend/uxp_bridge.py)、[labels-sort.js](uxp/offline-probe/src/labels-sort.js)、[GlobalSettingsPanel.h](native/GlobalSettingsPanel.h) 与 [HostProtocol.h](native/HostProtocol.h) 完整接入默认 `F2` 的 `renameLayer`（重命名图层）热键与 UXP 执行链路（含版本门禁与交互式模态标记）。
  - [manager_protocol.py](backend/manager_protocol.py) 与 [ManagerPanel.h](native/ManagerPanel.h) 新增快捷键快速搜索过滤及 JSON 导出/导入。
- **一键暂停/恢复扩展、后台管理窗精简重构与 Generator 防护**：
  - [desktop.py](backend/desktop.py)、[main.py](backend/main.py) 与 [ManagerPanel.h](native/ManagerPanel.h) 在概览页与系统托盘新增一键暂停/恢复扩展开关（暂停时保持后台运行、停止轮询自动安装并同步刷新 IME 状态）；管理窗顶栏精简为 5 项一级导航，在概览页内联管理三大扩展组件并将 PS COM 设置整合至设置页；[HostTheme.h](native/HostTheme.h) 在 Photoshop 最浅外观下菜单改用浅灰底色；[main.js](generator/text-canvas/main.js) 加固 Generator 启动与 `fs.watch` 异常防护。

## 0.4.630（UXP 0.3.213，目录版）

紧急修复 `0.4.627` 引入的打开文字排版窗口首帧崩溃回归，对齐文字排版默认画布倍率，优化字体下拉流畅度，将列表与拆分统一为实时开关并修复溢出文本框拆分失败：
- **统一编辑与实时多画框拆分，修复溢出文本框拆分失败**：
  - [TypesetSidebar.h](native/tools/TypesetSidebar.h)、[TypesetCanvas.h](native/tools/TypesetCanvas.h) 与 [ToolsPanelHost.h](native/tools/ToolsPanelHost.h) 移除割裂的「编辑文字 / 拆分模式」切换，将「拆分」改为右侧常驻开关（按行分组 / 分隔符 / 正则分隔，再点已激活项关闭拆分并保留全部编辑内容）；开启按行分组时对无显式换行的自动折行段落框按当前折行实时拆分为多个独立画框，同时支持客户端即时分段与编号描边预览（无需等待预览回执、不闪回单框），且在 `splitTypographySupported` 就绪时移除误导性的「请先写入排版改动」提示。
  - [text.js](uxp/offline-probe/src/text.js)（UXP `0.3.213`）在拆分段落文本框（`box`）时在透明测量副本上自动扩展文本框下界以无裁切测算各组真实位置，并为每个拆分生成的新图层按其内容高度设置文本框下界，修复编辑或换行后文字超出原文本框高度时触发 `溢出文本框的文字暂不能安全拆分` 导致无法应用拆分的问题。
- **修复文字排版首帧 Dear ImGui 边界断言崩溃**：[ToolsPanelHost.h](native/tools/ToolsPanelHost.h) 在 `text.read` 尚未返回（`revision` 为空）时跳过右侧底栏分隔线与操作按钮渲染，并将底栏间距由 `ImGui::SetCursorPosY(...)` 改为 `ImGui::Dummy(...)`，消除首帧无后续控件提交触发 `imgui.cpp:11476` 断言导致 `MenuHost.exe` 退出及管道断开的问题。
- **文字排版默认放大比例对齐 Photoshop 原画布**：[menu_tools.py](backend/menu_tools.py) 在 `text.read` 读取当前目标时通过只读 `gradient_view` 获取 Photoshop 实时 `viewTransform` 与视口范围并随响应返回 `document_view`；[ToolsPanelHost.h](native/tools/ToolsPanelHost.h)、[TypesetCanvas.h](native/tools/TypesetCanvas.h) 与 [TablePanel.h](native/tools/TablePanel.h) 按目标显示器 DPI 换算物理像素倍率并以此作为打开文字排版／表格画布的默认放大比例（超出视口时自动居中到当前文字框，工具栏倍率按钮直接显示文档真实倍率并支持 `5%–3200%` 缩放，点击或 `Ctrl+0` 仍可一键适合窗口；无法读取原画布倍率时回退既有视图配置）。
- **彻底消除字体下拉滚动卡顿跳动并提速预览采样**：
  - [TypesetInspector.h](native/tools/TypesetInspector.h) 与 [ToolsPanelHost.h](native/tools/ToolsPanelHost.h) 在 `loadFonts`／`restoreCachedFonts` 收到字体目录时一次性预注册所有字体家族与字重名称字形，消除滚动经过新中日文字体名时反复触发 63–94 ms 全量 ImGui 字体图集重建导致的滚动跳帧；并在关闭重开文字排版时保留 `fontRaster` 与 `fontSamples` 纹理缓存（上限扩至 1024，`draftFaces` 上限扩至 2048，设备释放由 [HostGraphics.h](native/HostGraphics.h) 统一清理），滚轮滑动期间延后悬停画布预览触发。
  - [FontSampleWork.h](native/FontSampleWork.h)、[FontSampleRaster.h](native/FontSampleRaster.h) 与 [MenuControls.h](native/MenuControls.h) 将字体样例渲染升级为 3 线程预热优先队列池（打开排版即后台预建 DirectWrite 索引；优先渲染当前可视行、立即淘汰已滚出屏幕的旧任务、放宽慢字体完成结果保留帧窗、移除单帧 12 项上传上限），并增加可见区上下各 6–10 行的低优先级预取，使滚动下拉时字体样例平滑连续呈现。
- **列表控件改为实时开关交互**：[TypesetSidebar.h](native/tools/TypesetSidebar.h) 与 [ToolsPanelHost.h](native/tools/ToolsPanelHost.h) 将排版侧栏的「列表」重构为「项目列表 / 编号列表」双开关按钮（再次点击已激活项即关闭并实时移除列表），移除独立的「移除列表」与「应用列表到文字框」按钮；开启列表后自动展开符号/编号样式与层级缩进（含 `Tab`/`Shift+Tab`）并全部实时生效（自定义符号与起始编号输入防抖且不抢焦点，普通文本关闭列表后恢复「写回原文字层」）。
- **修复写回原文字层需重复点击才能关闭**：[menu_tools.py](backend/menu_tools.py) 对普通原文字层写回（`text.apply`/`text.write`）不再返回 `continue_editing=true` 重载排版窗；[ToolsPanelHost.h](native/tools/ToolsPanelHost.h) 与 [TypesetSidebar.h](native/tools/TypesetSidebar.h) 在非续编提交成功后立即保存视图并关闭排版窗，并支持在 120 ms 自动预览防抖或计算期间直接点击提交自动排队落盘，确保单次点击即完成写回并关闭。
- **优化 Caps 快捷键角标提示样式**：[desktop.py](backend/desktop.py)、[MenuTypography.h](native/MenuTypography.h) 与 [ShortcutCornerTip.h](native/ShortcutCornerTip.h) 去掉开头的 `Caps:` 前缀，收小字号与外边距，并将各项之间的 `·` 改为纵向细分隔线分割。

## 0.4.629（UXP 0.3.212，目录版）

落地按键 Hook 可靠性第二版修复计划（H-7 至 H-11），彻底隔离钩子线程、停止每秒盲续装、改为按计数判定失聪，并补齐 Photoshop 线程内漏键观测与外部慢钩子预警：
- **H-7 独立 `TIME_CRITICAL` 钩子线程与无锁队列**：[HotkeyHost.cpp](native/HotkeyHost.cpp) 将低级键鼠钩子（`WH_KEYBOARD_LL` / `WH_MOUSE_LL`）拆分到独立的 `THREAD_PRIORITY_TIME_CRITICAL` 钩子线程，仅负责钩子回调、100 ms 线程间隔监测与钩子独占状态（`KeyMachine` / 配置快照 / 自愈 / 续装）；主线程作为控制线程接管 WinEvent、`WM_INPUT`、WTS 会话/电源消息、配置解析与健康上报，并将渐变 `F/Z/R/Space` 的 `SetForegroundWindow` 迁出回调投递至控制线程；进程内事件队列改为无锁 MPSC 环形缓冲，健康上报区分 `hook_thread_gap_ms`（超过 50 ms 记录异常）与 `control_thread_gap_ms`。
- **H-8 停止每秒盲续装 + H-9 按计数判定失聪**：[HotkeyHost.cpp](native/HotkeyHost.cpp) 取消 1 秒定时盲续装（避免每秒重回钩子链首替后续外部慢钩子承担超时），仅在 H-9 确认失聪、H-10 PS 内漏键、会话/电源/桌面切换或后台显式请求（`{"renew_hooks":true}`）时重装，失聪续装等待按住的键松开或最多延后 300 ms；以每键原子计数 `hookDownCount[vk]` / `rawDownCount[vk]` + `hookAnySeq` 替代原时间窗失聪判定（无“谁先到达”时间假设，300 ms 未匹配且钩子无任何回调才判失聪，一级恢复不清空 `KeyMachine`，仅清除原始输入/异步状态证明已松开的键；10 s 内两次一级重装仍失聪且 Photoshop 在前台才二级退出重启）。
- **H-10 第 1 步（只观察）Photoshop 线程内漏键检测**：[FrameKeyProtocol.h](native/FrameKeyProtocol.h)、[InputContextFrame.h](native/InputContextFrame.h)、[InputContext.cpp](native/InputContext.cpp) 与 [HotkeyHost.cpp](native/HotkeyHost.cpp) 通过零系统调用的共享内存时间戳核对到达 Photoshop UI 线程的 `WM_KEYDOWN VK_CAPITAL` 是否已被低级钩子认领，未认领时（保持非输入区、`Ctrl+Alt+CapsLock` 放行与只观察不改行为）立即上报 `hook.missed_in_ps` 并触发一级钩子重装。
- **H-11 外部慢钩子预警与诊断展示**：[desktop.py](backend/desktop.py)、[main.py](backend/main.py)、[diagnostics.py](backend/diagnostics.py) 与 [ManagerPanel.h](native/ManagerPanel.h) 在 `next_hook_peak_us` 连续 3 次超过 200 ms 时于诊断页与托盘提示“其他软件的键盘钩子响应慢（最高 X ms），可能导致快捷键漏键”及排查方法，记录 `hook.external_slow` 与前台程序，并在诊断页展示钩子/控制线程间隔、PS 第二通道附着状态及最近 PS 内漏键记录。

## 0.4.628（UXP 0.3.212，目录版）

修复架构切换后的按键/输入法 Hook 失聪误判、无法正常退出与更新锁死问题，并全面优化原生后台管理窗口：
- **修复按键 Hook 失聪误判与永久锁死**：[HotkeyHost.cpp](native/HotkeyHost.cpp) 修正 H-2 `DeafnessDetector` 对 Windows `WH_KEYBOARD_LL` 先于 `WM_INPUT` 到达的时序判断（按 80ms 时间窗判定，长按 CapsLock / Tab / Shift / Ctrl / F 不再误判失聪），限定仅在 Photoshop 前台评估失聪并切离重置，`frameEndpoint` 改为隐藏顶级窗口以正常接收 `WM_POWERBROADCAST` 睡眠唤醒；[desktop.py](backend/desktop.py) 在热键进程退出时清零 `frame_host`、就绪时唤醒 IME 重绑，3 次失聪后改为 30s 冷却自愈而非永久退出守护线程，切回 PS 时补查 UIPI 权限；[input_method.py](backend/input_method.py) 为 IME 异常补齐 60s 节流日志与 `winerror=1460` 超时退避。
- **修复无法正常退出、孤儿待核对锁死与目录版自更新**：[uxp_bridge.py](backend/uxp_bridge.py)、[main.py](backend/main.py) 与 [manager_protocol.py](backend/manager_protocol.py) 解耦 `service.quit` 与磁盘孤儿 `uxp-pending.json`（无活跃操作时允许正常退出并保留原记录），新增 `tasks.reconcile.dismiss` 将孤儿/失效待核对记录完整归档至 `uxp-pending-archive/` 后解除锁定；托盘退出失败时弹窗提示；退出收尾显式关闭 `GlyphOutlineHost` 并兜底终止超时管理窗；[application_updates.py](backend/application_updates.py) 与 [update_helper.py](backend/update_helper.py) 启动更新助手与新版进程时补齐 `system_dll_search()` 与 `PYINSTALLER_RESET_ENVIRONMENT=1`，目录替换重试窗口延至 15s。
- **原生 C++ 后台管理窗口体验与视觉升级**：[HostManagerWindow.h](native/HostManagerWindow.h) 补齐 Windows 11 深/浅色标题栏同步（`DWMWA_USE_IMMERSIVE_DARK_MODE`）、`WM_ERASEBKGND`/`WM_PAINT` 拦截与 `frameLatency` 同步；[ManagerPanel.h](native/ManagerPanel.h) 修复 2.5s 轮询导致的按钮闪烁（并发点击自动排队）、主动退出/重启/更新时自动静默关窗、COM 默认版本与日志页首次自动加载及结构化展示、快捷键页新增 Tab/CapsLock 一键切换、修复画布组件 `not_installed` 状态与更新提示滞留，并将「组件安装」重构为现代应用风格的独立扩展卡片。

## 0.4.627（UXP 0.3.212，目录版）

大幅提速文字面板字体加载与预览响应，优化图标比例并修复右侧底部按钮裁切：
- **字体列表与实时预览全面提速**：
  - [menu_tools.py](backend/menu_tools.py) 按 Photoshop 会话缓存字体目录，并在 `text.read` 命中缓存时直接随响应下发；[ToolsPanelHost.h](native/tools/ToolsPanelHost.h) 增加进程内按会话复用缓存并在画布就绪后后台自动预取 `text.fonts`，再次打开面板与点击字体下拉无需等待。
  - [FontSampleRaster.h](native/FontSampleRaster.h) 在首次初始化时一次性建立 DirectWrite `PostScriptName -> FontSet` O(1) 索引并复用系统 `IDWriteFontCollection1`（避免每次滚动线性扫描系统字体集与重复建集合），并将字体缓存上限从 128 提升至 512。
  - [FontSampleWork.h](native/FontSampleWork.h)、[HostWindow.h](native/HostWindow.h) 与 [TypesetInspector.h](native/tools/TypesetInspector.h) 新增采样完成即时窗口唤醒（`WM_APP+42`），队列与就绪上限提升至 32、单帧纹理上传上限从 3 提升至 12、纹理 LRU 缓存从 96 提升至 256，预览样例限制为前 20 个宽字符，消除不移动鼠标时字体样例停滞与滚动卡顿。
- **优化文字面板图标大小与字符栏比例**：[MenuControls.h](native/MenuControls.h)、[TypesetInspector.h](native/tools/TypesetInspector.h)、[TypesetSidebar.h](native/tools/TypesetSidebar.h) 与 [TypesetCanvas.h](native/tools/TypesetCanvas.h) 为属性面板图标组提供紧凑档（`24 px` 行高对齐输入框、`12 px` 图标），并将参数前导图标与 inline 小图标按钮收紧至 `13 px`，顶部字符栏高度同步收紧以留出更多画布空间。
- **修复右侧栏底部提交按钮裁切与标题字数显示**：[ToolsPanelHost.h](native/tools/ToolsPanelHost.h) 精确预留底部操作区高度并禁止外层容器溢出滚动，[TypesetSidebar.h](native/tools/TypesetSidebar.h) 将底部「生成矢量智能对象」与「写回原文字层」改为全宽对齐堆叠，并将字数/行数统计拆分为独立次级信息行避免被长图层名截断。

## 0.4.626（UXP 0.3.212，目录版）

收口按键 Hook 计划 H-3 桌面重启与 WF-5/WF-6 渐变、文本高频工具：
- **H-3 经桌面普通权限重启后台与父进程诊断**：[process_integrity.py](backend/process_integrity.py)、[main.py](backend/main.py)、[manager_protocol.py](backend/manager_protocol.py) 与 [ManagerPanel.h](native/ManagerPanel.h) 新增 `service.restart.desktop`（经桌面 Explorer `ShellExecute` 以普通 Medium 权限重启已核验后台，不提权），在检测到权限级别低于 Photoshop 或 Hook 被系统阻止时于后台「诊断」页提供「通过桌面重新启动后台」按钮，并在完整性报告中补充启动父进程（`backend_parent`）。
- **渐变叠加补齐 WF-5/WF-6 高频工具**：[GradientPanel.h](native/GradientPanel.h) 新增「等距分布」「反转色标」「透明淡出」与「互换填充/描边」（双渐变形状），在「参数」页与时间轴右键菜单均可一键触发，计入本地撤销栈并即时刷新预览。
- **文本面板「整理」补齐 WF-5 高频规则**：[text_plan.py](backend/text_plan.py) 与 [TypesetSidebar.h](native/tools/TypesetSidebar.h) 新增「中英加空格（`cjk-space`）」「标点转半角（`punct-half`）」与「行去重（`dedupe-lines`）」。

## 0.4.625（UXP 0.3.212，目录版）

优化渐变叠加、颜色历史、图标与文本面板体验：
- **渐变叠加新增「重置中点」**：渐变叠加工具栏与参数页均新增「重置中点」按钮（优先重置所选色标/透明度中点，未选中或所选已为 50% 时一键重置全部中点为 50%），画布叠加中点手柄同时支持**双击直接重置为 50%**。
- **最近 20 项历史改为底部直出小缩略图**：[PaintHistoryPanel.h](native/PaintHistoryPanel.h) 将最近记录上限从 12 项提升至 **20 项**；纯色与渐变叠加均取消点击展开弹窗，直接在面板底部以紧凑缩略图网格展示（渐变叠加 `10×2` 宽条、纯色 `10×2` 色块、窄渐变 `5×4`），点击即用，右键可收藏/取消收藏或移除，并在应用草稿时立即写入历史。
- **文本面板 UI 持续优化**：底部查找替换栏收紧为 2 行紧凑布局（释放约 65–75 px 画布高度）并增加分隔留白；顶部字符栏增加列分隔线与「字号与颜色」对齐标题；顶部工具栏新增可点击的画布缩放百分比按钮；左侧格式刷精简为单行并高亮就绪态；右侧顶部显示实时字数/行数统计，底部操作栏上方增加清晰分隔线。
- **重绘「交换填充与描边」图标**：将旧版粗糙双折线替换为标准 90° 弧形双向箭头（[figma-inspired-icons.json](native/figma-inspired-icons.json) 图标 `18`）。

## 0.4.624（UXP 0.3.212，目录版）

大幅提速后台管理窗口打开速度，彻底消除约 3 秒的打开卡顿：
- **默认切换至原生 C++ / DX11 后台管理窗口（`MenuHost.exe --manager-window`）**：实测旧版 C# WinForms `ControlHost.exe` 仅冷启动与建窗就耗时约 `2,914 ms`（.NET CLR 冷启动 + JIT + `WS_EX_COMPOSITED` 下一次建 130 个控件 + UI 线程反序列化 76 KB 状态 JSON）；切换为原生 C++ 后台管理窗后，冷启动直达首帧请求仅约 `177 ms`（提速约 **16.5 倍**），零 .NET 启动开销、零闪烁，并同步在「诊断」页展示 Hook 权限核查、最近失聪与键态自愈记录。设置环境变量 `PX_MENU_NATIVE_MANAGER_TRIAL=0` 仍可切回旧版 `ControlHost.exe`。
- **消除原生管理窗首帧多余字体图集重建**：[HostManagerWindow.h](native/HostManagerWindow.h) 在首次同步 Photoshop 主题色但 DPI 与字号未变时仅刷新配色，不再重建 DX11 字体纹理。
- **同步优化旧版 `ControlHost.exe` 回退路径**：[ControlClient.cs](native/ControlClient.cs) 将 76 KB 状态 JSON 反序列化移至后台线程；[ControlHost.cs](native/ControlHost.cs) 在 `Build()` 期间暂停重绘（`WM_SETREDRAW` + `SuspendLayout`）避免 130 次级联合成重绘。

## 0.4.623（UXP 0.3.212，目录版）

全面加固原生按键 Hook 通道可靠性（落实 `H-1`–`H-6`）：
- **H-1 全量按键状态自愈与会话切换重置**：扩展 `RIDEV_INPUTSINK` 原始输入记录全键按下/松开（区分左右修饰键），空闲 ≥250 ms 时由 `KeyMachine::reconcileTracked` 统一校正 `CapsLock`、`Tab`、`F`、`LWin`/`RWin`、已吞掉修饰键、`gradientBlocked` 与 `winRight` 的卡死状态，取消未完成手势而不误触发；新增 `WM_WTSSESSION_CHANGE`（锁屏/解锁/远程会话）、`WM_POWERBROADCAST`（休眠唤醒）与 `EVENT_SYSTEM_DESKTOPSWITCH`（UAC / 安全桌面）监听，立即清零状态并重装钩子。
- **H-2 钩子失聪检测与三级自动恢复**：对比 `RIDEV_INPUTSINK` 物理按键与 `WH_KEYBOARD_LL` 回调序号，150 ms 无回调即判定失聪；一级立即强制重装钩子并上报 `hook.deaf`，2 秒内连发且处于 PS 范围或重装失败时以退出码 `4` 触发后台自动重启（二级），60 秒内 3 次连发转入三级完整性核查并在状态明确提示。
- **H-3 进程完整性级别核查**：新增 `backend/process_integrity.py`，读取并比对后台、`HotkeyHost`、`MenuHost` 与 `Photoshop` 的 `TokenIntegrityLevel`（UIPI），权限不匹配时在 `input_diagnostics.integrity` 与 `hook-events.jsonl` 给出明确提示。
- **H-4 / H-5 首键缓存补判与钩子线程减负**：`photoshopKeyScope` 在前台快照滞后时增加零阻塞已核验 PID 缓存补判，消除 `Alt+Tab` 或浮动面板切换后的首键放行；非 PS 前台的 `EVENT_OBJECT_FOCUS` 跳过 `OpenProcess`；渐变抢焦点前检查 `!IsHungAppWindow` 避免阻塞低级钩子回调；健康上报新增 `hook_thread_gap_ms`。
- **H-6 持久异常事件日志与日志降噪**：正常 `hook.health` 日志降频为每 30 秒记录一次（异常立即记录），避免冲刷 `service.log`；所有失聪、自愈、重启、权限不匹配、慢回调（>50 ms）与 Caps 泄漏统一写入环形文件 `hook-events.jsonl`（保留最近 500 条）并在 `/api/status` 暴露。

## 0.4.622（UXP 0.3.212，目录版）

修复渐变形状面板闪烁、画布文字退出后 IME 保护永久失效，以及渐变叠加模式 `Z / F / R` 失效问题：
- **消除渐变颜色面板滚动条尺寸振荡**：`ShapeColorEditor.h` 此前仅在纯色模式锁定滚动条标志与色板高度预算，渐变模式仍使用自动滚动条（`ImGuiWindowFlags_None`）并遗漏首行 RGB/HEX 预留高度，导致色板宽度随滚动条显隐每帧 ±14px 往返振荡闪烁；现统一为纯色与渐变共用确定性高度预算与固定滚动条策略。
- **消除 2 秒剪贴板反馈提示尾帧误报**：`PreviewPendingHint.h` 不再在 2 秒 `feedback` 提示的最后 200 ms 闪出「状态连接中断」。
- **修复文字编辑退出后 `canvas_text_editing` 永久卡死**：当 Photoshop 提交文字图层较慢导致 `modalStateChanged: exit` 校正超时，或瞬时命中 `compositionBusy` 时，`backend/input_method.py` 此前仍无条件清空 `canvas_entry_at`，导致 `canvas_text_editing` 永久停在 `True`（IME 保持开启拦截所有单键快捷键，`F` 聚焦与渐变画布焦点恢复同时失效）；现改为仅在原生状态确认清除后才收尾，否则以 250 ms 退避自动重试直至恢复。
- **修复 Photoshop 24.0.1 重启后渐变叠加模式 `Z / F / R` 失效**：补全 `native/InputContextFrame.h` 与 `native/GradientLayerTint.h` 缺失的重启版图层面板控件签名（`Edit 6037`、`Edit 6038`、`ScrollBar 6039`），并放行 `OWL.Document` 画布父容器焦点回交，修复从图层面板打开渐变叠加时无法把键盘焦点交回画布（导致 `Z / R / Space / F` 不响应）的问题。

## 0.4.621（UXP 0.3.212，目录版）

在 `0.4.620` 基础上补齐 `WF-6` 两项剩余核心功能：
- **表格单格/选区批量背景色（`cell_fills`）**：向后兼容扩展 `schema: 3` 稀疏单元格底色字段（省略时与旧版完全一致），支持对单格或行/列/矩形选区批量填充与清除底色，同步支持行/列增删与拖拽重排映射、1 步草稿撤销重做、网格/分侧/标签画布预览与矢量 PDF 自动反色文字对比。
- **文字格式刷**：排版编辑区新增「吸取格式（`Ctrl+Alt+C`）」「应用格式（`Ctrl+Alt+V`）」与「连刷」开关（选中目标文字松开鼠标自动刷入，按 `Esc` 退出连刷），同时覆盖字符与段落样式并支持 1 步 `Ctrl+Z` 撤销。

## 0.4.620（UXP 0.3.212，目录版）

在 `0.4.619` 基础上修复实机复现的三项严重体验问题：
- **修复 `Tab` 与 `Caps` 快捷键失效**：分离「已确认的文本/编辑输入（`editor_input` + Win32 实时光标/编辑框检测）」与「后台焦点尚未完成探测（`unknown`）」，彻底修复在 Photoshop 首页、切换窗口后或 `uxp-config.json` 尚未初始化时 `Tab`、`CapsLock` 提示及 `Caps+D/C/V` 被误拦截的问题。
- **修复后台管理窗（`ControlHost.exe`）周期闪动与加载卡顿**：启用 `WS_EX_COMPOSITED` 双缓冲、改为仅在文本或启用状态实际变化时更新控件、精简概览页组件状态行避免换行抖动，并对 `input_focus` 缺少 `uxp-config.json` 时的读取失败增加 2 秒退避以消除后台空转。
- **修复切换目录版数据目录后 UXP 凭据缺失卡死**：当目标目录缺少 `uxp-config.json` 但 UXP 插件本身有效时，`uxp_auto_update` 改为在 Photoshop 关闭后自动重装并写入新凭据，不再长期停在 `blocked`。

## 0.4.619（UXP 0.3.212，目录版）

本版基于 0.4.599 之后至 0.4.618 的阶段更新（含表格行列/矩形范围选择与清空、Generator BGRA 传输、原生管理窗与文字工具改进），并新增键位解耦、零弹窗剪贴板、跨 DPI 文字预览对齐、自动画布组件安装、启动提速与目录版分发。

- **默认 `Tab` 唤出主菜单与 `CapsLock` 组合键解耦。** 主菜单默认改用 `Tab` 唤出，严格放行 `Alt+Tab`、`Ctrl+Tab`、`Shift+Tab` 及文字/重命名/数值/表格编辑框内的 `Tab`；设置页可随时切回 `CapsLock`。
- **零弹窗直出剪贴板。** `Caps+D` 复制形状填充、`Caps+C` 复制图层样式、`Caps+D+C`（支持 `D→C` 与 `C→D`）一起复制填充与样式，`Caps+V` 按最近复制模式零弹窗持续粘贴；`Caps+X` 保持为图层剪切移动。
- **角落快捷键速查提示。** 按住 `CapsLock` 时在 Photoshop 画布右下角轻量显示当前生效组合键与剪贴板模式（不抢焦点、点击穿透、隐藏态零 CPU），可在设置页开关。
- **跨 DPI 文本预览对齐与画布背景自动安装。** `text-geometry.jsx` 改为直接读取 `textKey` 像素坐标与 `transform` 缩放倍率，`TypesetCanvas` 统一使用文档原始像素与等比缩放。新增独立安装锁的 `canvas_install` 自动跨 Photoshop 版本安装画布组件（并在管理界面的「概览 / 组件安装」展示状态与授权入口）；Photoshop 24.2+ 优先免装使用 `ps.imaging.getPixels`。
- **启动/唤醒提速与目录版（`--onedir`）分发。** 消除 `MenuHost` 启动时 12 次重复读取中文字体文件（约 208 MB/次），部署版实测字体图集构建降至 `63 ms`（`builds=1`），`/api/status` 响应 `25–30 ms`。改用目录版（`151500px-menu/151500px-menu.exe` + `_internal/`）彻底省去 `%TEMP%` 解压并适配目录版在线自更新与回滚。

**验证范围与待验说明**：已完成 C++ 原生构建、`MenuHost` UI 契约、`HotkeyHost` 协议、`tests` 专项单测（含目录版自更新/回滚、真实发行 ZIP 解包校验、画布安装锁与跨 DPI 换算）及 UXP Node 8 项回归，并在本机 Medium 完整性目录验证了目录版 `0.4.619` 启动连接 Photoshop 24.0.1 与启动耗时。UXP `0.3.212` 实际加载、`Tab` / `Caps+D/C/D+C/V` / 角落提示 / 72 与 300 ppi 文字预览、以及 `0.4.618` 表格范围选择的 Photoshop 24.0.1 双档（双核低优先级 + 正常配置）实机验收尚未完成，后续按实测结果另报。

## 0.4.557 候选更新说明（UXP 0.3.172，待实机验收）

本节记录从 0.4.551 到本候选的变化。当前公开下载仍为 0.4.551。

- **离线安装。** 打包时检查安装 EXE 的 Windows 完整性标签，再实际启动成品、校验内置后台与插件文件。低完整性副本会在运行前被识别。
- **混合样式粘贴。** 在独立编辑器中复制或剪切一段含多种字样的文字，按 Ctrl+V 或右键选「保留样式粘贴」，可保留各段的字体、字号和字色。「不带样式粘贴」使用插入处的字样。
- **拆分后继续编辑。** 在独立编辑器内调整分组、预览并应用。普通文字可拆为普通文字图层，支持的嵌入矢量文字对象可拆为多个可编辑的智能对象。应用后可在原窗口继续编辑。仅修改普通文字内容或支持的字样时，可按可用按钮写回原文字层。[文字工具说明](docs/TEXT-TOOLS.md)
- **旧 PSD 的文字对象。** 已在 Photoshop 24.0.1 用 72 和 300 dpi 的旧版混排文字对象验证正文编辑、保留样式和一次撤销。此候选另修正了 Photoshop 读回段落自动行距时因单精度表示引起的误报。复杂字形仍按已验证的兼容路径处理。
- **输入法与图层移动。** 保留当前中文输入法，在 Photoshop 非输入区域核对实际焦点的输入上下文。Caps+X 标记源图层后，选择目标图层可指定放在其上方或下方。此候选修复了读取图层树期间切换选区会清除标记的问题。

此前候选已实测混合样式剪贴及拆分后继续编辑。0.4.557 离线安装器已从 Explorer 自检并完成安装，Photoshop 24.0.1 已加载 UXP 0.3.172。双核低优先级、72 dpi 的旧 PSD 混排样本通过一次撤销检查。外观对照中有 6,023 个像素的透明度与参照图不同，旧版混排迁移仍待修复。图层移动的落位与一次撤销，以及剩余输入法场景，仍待实机验收。

## 0.4.551（UXP 0.3.167）

- 画布上方集中显示字符、高级字符、手动字偶和 OpenType。左侧保留作用范围、样式预设和段落，列表也移到左侧。
- 在拆分组的输入框里继续换行时，当前输入框保持稳定。离开输入框后再更新分组，最多 64 组。
- 选中本工具生成的表格后，Caps 显示「编辑表格」。分侧内边距支持上方为 0，文字可选择顶对齐、垂直居中或底对齐。

已在 Windows Photoshop 24.0.1、3840×2160 与 200% 缩放下验证，覆盖正常配置和双核低于正常优先级。

## 0.4.549（UXP 0.3.167）

- 表格保留左侧「文本样式」，可设置单元格文字的字体、字号、字色和对齐。与普通文字同画布编辑时，也可继续使用原有的排版设置。
- 单元格内边距和外间距可统一设置，也可分别设置上、右、下、左。增加外间距可把网格变成相互分离的单元格，重开表格后仍可调整。
- 这版同时包含菜单静止时停止重绘、表格增量排版和矢量文字写回提速，以及渐变、形状和焦点处理的改进。

## 0.4.531 本机候选 · 从原画布新建和更新文字（UXP 0.3.164）

在画布上按 Caps →「新建文字」，选定文字起点后从空白正文开始。新对象直接按画布分辨率建立初始样式。符合条件的中英文点文字在 Photoshop 外排成一页透明矢量 PDF，确认时一次置入当前文档。混合样式、段落框、自定义字距和需要字体回退的文字沿用 Photoshop 排版。独占嵌入对象直接替换内容，保留图层和变换。写入时显示实际排版、置入或替换和核对阶段。

本机 Photoshop 24.0.1 已验证常规与双核低优先级的创建、原层更新、可编辑源和一次撤销，也从 Caps 窗口实际生成了文字。测试口径与复杂排版耗时见[性能记录](PERFORMANCE.md#文字与表格写入)。公开下载见[版本状态](https://github.com/mianxiu/151500px-menu/wiki/Versions)。

## 0.4.530 本机候选 · 表格外部排版（UXP 0.3.163）

沿用 0.4.529 的画布「表格」入口，改为在 Photoshop 外完成布局，生成一页透明矢量 PDF 后置入。更新时核对嵌入内容和同文档实例，独占内容原层替换，共享内容独立更新所选实例。新增画布「新建文字」入口。后续文字加速见 0.4.531。[表格操作](docs/TEXT-TOOLS.md#独立表格)

## 0.4.529 · 画布拆分与表格工具

- Photoshop 画布 Caps 新增「表格」，独立编辑并生成表格智能对象。查找和替换移到文字画布下沿。

- 在画布上直接编辑每个拆分文字框，沿用当前背景和本地撤销、重做。
- 从顶部工具栏的「表格」打开独立面板，再点「新建表格」或拖到画布上。正文、表格继续共用画布。
- 左侧进阶字符与 OpenType 图标按可用宽度排列，展开选项时预留的滚动条空间保持稳定。配套 UXP 为 0.3.161。
- 本机 Photoshop 24.0.1 在正常及双核低优先级下均通过实测。1920 × 1080、200% 缩放下，从底栏替换 90 处文字，同时生成独立表格智能对象，一次 Photoshop 撤销即可还原两项。

## 0.4.527（UXP 0.3.160）

- 右栏按查找替换、整理、拆分、列表和表格连续排列，各组共用左栏的标题和细分隔线。右栏独立滚动，应用按钮固定在底部。
- 「新建表格」直接在当前排版画布插入可移动的表格控件。点单元格编辑，点回原文字框可继续输入。查找替换、整理和列表可直接改正文，拆分有独立的分组输入框。草稿支持撤销和重做。一次提交可更新普通文字层并新增可编辑的独立表格智能对象。
- 纯色和渐变可从「历史」重用最近使用的值，或用「保存当前」长期收藏。形状吸管、交换填充和描边移到了通道切换旁。
- 线性和对称渐变支持两端缩放，菱形支持四角缩放，角度渐变的旋转手柄位于起始射线上；五种样式共用按实际轨道距离判断的拖删。
- Caps+V 粘贴形状填充时，合并图层树属性查询，仅读取粘贴和撤销校验需要的目标属性。
- 渐变叠加的颜色标和透明度标都支持拖离轨道或选中后按 Delete 删除。每条轨道至少保留一个节点，可用回车或 Caps 应用。
- 文本工具在无法获取去字背景时可单独显示 Photoshop 原画布。拆分长文字支持分组传输，并修正了隐藏文字层和撤销后再次拆分时的透明度写入顺序。

Photoshop 24.0.1、同一份五个相邻图层的测试场景、200% 缩放，每种配置各测三次，逐次验证粘贴结果和一次撤销。0.4.526 → 0.4.527 的形状填充粘贴中位数，正常为 399.7 → 328.7 ms，双核低优先级为 451.1 → 367.9 ms。计入按键分发及结果观察，双核中位数为 492 → 419 ms。此前记录的 362.0 → 434.1 ms 中，Photoshop 命令执行阶段为 243 → 318 ms，两次使用同版 UXP。本次样本不能把历史波动归因到单个提交。

文字背景另做了像素转换与写出对照。取同一份 2048 × 236 的 ARGB 像素，用本机 Photoshop 2023 配套 Generator 的 Pixmap，交换先后顺序，各计 14 次。0.4.526 中位数 214.9 ms，候选 20.6 ms，输出 SHA-256 相同。此项独立测试不计 Photoshop 取图、插件通信和窗口绘制。

独立原生窗口已在正常和双核低优先级配置验证先插入表格、编辑单元格、再点回原文字框输入，撤销正文输入后表格保留。直接整理正文和忽略过期处理结果的检查也已通过。本机 Photoshop 24.0.1 实际加载 UXP 0.3.160 后，两种资源配置均通过 Caps 打开文字工具、读取背景、右栏滚动、更新原文字层及生成独立表格智能对象，一次 Photoshop 撤销同时恢复两项。按 200% 系统缩放核对了 3792 × 2016 和 1920 × 1080 两种窗口尺寸。线性、径向、角度、对称、菱形也均在两种资源配置下实测了从画布拖离中间颜色标、应用及一次撤销。

本机已验证 812 字符拆为三个可编辑文字层，正常配置一次撤销后以双核再次拆分，两次都恢复原图层、可见性和透明度。其他 Photoshop 版本仍待实机复验。

## 0.4.526（UXP 0.3.156）

- 渐变叠加支持回车或 Caps 应用、拖出轨道删除选中的颜色或透明度节点。文本输入、导航、取色与正在拖动时保留各自的键盘操作。
- 中文输入保护轮询省去一次重复的模态事件查询，后备工具读取只在焦点和目标仍然匹配时传给原生输入保护。

本机 Photoshop 24.0.1 已从时间轴及画布分别拖出颜色标、透明度标，应用后按目标图层读回两条轨道的节点数量，一次撤销恢复原节点。正常与双核低优先级下均完成时间轴回车／Caps 验证。

本版同时包含下列 0.4.525 和 0.4.521 候选的菜单、剪贴板与后台管理改动。

## 0.4.525 候选（UXP 0.3.156）

- Caps 主操作组按相同半径定位，Caps+C 每个可选按钮的中心落在同一圆周。上方的描边选项和下方的组合复制分别共用外框，移入具体分段即执行，经过分隔线可以继续选择。
- Caps 菜单限制在 Photoshop 主窗口的可见客户区内。左侧不足时，颜色面板换到右侧。通道和颜色类型同组避开图层排序条，切换填充和描边保留通道按钮的位置。色板按固定可用空间排布，描边宽度位于颜色操作下方。纯色默认吸管可以在画布上连续取样，预览重绘期间会等待原位置重新出现图像。
- 后台复用同一 UXP 会话中已校验的图层文件内容。管理界面未订阅时，操作状态更新省去完整任务列表的构造。

本机已安装 0.4.525。在 Photoshop 24.0.1 的 200% 缩放下核对了剪贴板六种操作的实际命中、直接粘贴与一次撤销。正常和双核低优先级下各切换填充、描边并连续检查四帧，颜色面板和色相条的位置保持稳定。纯色形状和纯色填充图层各连续点击取样三次，返回菜单后释放取样。测试文档已关闭，原稿选区和历史位置已核对。T 键专项中有一次首次切换未响应，随后两种配置的 18 项检查及重走菜单边缘关闭后的 T、V 均通过。另一台电脑的闪烁及长时间内存走势仍待验证。

## 0.4.521 候选（UXP 0.3.156）

- 切换文字工具后，原生输入保护按按键与工具读取的先后顺序处理画布点击。中文输入仍使用原有布局。
- Caps 在边缘展开颜色面板，形状填充与描边通道使用独立小面板。RGB 纯色模式下，移入 Photoshop 图像即可吸色。羽化和密度的滑轨延伸到面板右内边距，数值与单位只在悬停提示中显示。
- Caps+C 按当前图层提供填充、图层样式及其组合。形状还可复制完整描边、纯色描边的颜色或填充与描边。Caps+V 直接粘贴最近一次成功复制的内容，目标不兼容时提示原因。
- 菜单首次显示等待有效画面提交，默认使用 CPU 软件渲染。高级设置可选 GPU。桌面后台管理窗口改用 Windows 原生控件。

本机 Photoshop 24.0.1 已核对填充与图层效果交替复制、描边宽度和颜色分别粘贴、组合粘贴保留投影等高线，以及一次撤销。另机报告的菜单闪烁仍待在该机复验。

## 0.4.517（UXP 0.3.153）

- Caps 普通按钮、面板和底部文档信息统一采用 Photoshop 下一档主题色，最亮档回到最暗色。

## 0.4.516（UXP 0.3.153）

- 单图层形状粘贴合并图层与矢量路径读取，并省去重复选层。保留写入前后的目标核对、图层状态读回和一次撤销。
- 悬停提示和执行结果提示使用无描边的黄色圆角底板。

## 0.4.515（UXP 0.3.152）

- 成功、失败、执行中和等待恢复提示使用与悬停 tip 一致的黄色底、深色文字、内边距和辅助字号。

## 0.4.514（UXP 0.3.152）

- 后台快捷键设置提供「启用输入法钩子」。关闭时恢复 Photoshop 的原输入法上下文，其他菜单快捷键仍按各自的绑定处理。
- 首次缺少 UXP 时，自动安装内置版本。等 Photoshop 正常关闭后安装或升级；手动禁用、卸载和回退的选择继续保留。
- 剪贴板已有已核对目标时，合并执行前的任务记录写入，保留提交前的持久化和 Photoshop 回执。
- 菜单底色使用比 Photoshop 亮一档的配色，Photoshop 最白时使用最暗配色。菜单文字与边框跟随菜单配色。
- 修复浏览 Caps 时按 X 可能唤出输入法候选栏的问题。悬停提示统一使用黄色底，渐变和图案切换按图文宽度收紧。

## 0.4.513（UXP 0.3.152）

- 修正 Ctrl+T 自由变换被识别为文字输入的情况。后台「设置 → 快捷键」的「启用 T 键钩子」默认开启，关闭后停用 T 键的自定义快捷键和文字工具的预判。Photoshop 仍可使用 T 选文字工具。渐变预览期间的输入保护继续生效。
- Caps+C/V 遇到等待中的菜单附加读取时，读取让行后立即检查待处理的剪贴板请求。复制形状外观使用目标形状及其祖先校验锁定状态，旧版描述符缺少祖先信息时沿用完整图层读取。
- 原生菜单和工具面板仍跟随 Photoshop 的四档主题，背景和基本按钮比原先更亮。

## 0.4.512（UXP 0.3.151）

- 双击文字智能对象时，后台提前识别已选中的文字源和停靠图层面板，支持浮动图层面板与 Photoshop 界面倍率不同于 Windows 缩放的情况。读取文字源前验证点击，读取后再次核对 Photoshop 窗口、会话和选层。
- 文字对象生成和更新按运行中的 Photoshop 连接 COM。各支持版本按原稿规格和历史状态决定是否原位导出。排版画布的平移仅由画布视图控制，防止正文获得焦点时视区向左滚走并在右侧留下空白。
- 后台概览和插件管理显示 UXP 与诊断滤镜的安装状态。多套兼容 Photoshop 的滤镜目录分别列出，关闭滤镜自动安装也可以查看。

## 0.4.511（UXP 0.3.151）

- 修复画布排版在放大、平移后旋转时，画面跑位和缩放比例变化的问题。R 拖动绕当前视区中心旋转，拖动时显示指北针，按住 Shift 可按 15° 对齐。
- R、Z、F 和空格分别显示旋转箭头、放大镜、取景框和手掌。平移时手掌变为握手，回到正文后恢复文字光标。

## 0.4.510（UXP 0.3.151）

- 画布排版默认进入浏览。悬停正文显示文字光标，点击开始输入，点击画布空白返回浏览。
- 浏览时可用 F 聚焦文字、Z 配合鼠标缩放、空格拖动平移，支持旋转的文字画布可用 R 拖动旋转。再次进入输入框可继续使用当前中文输入法。

## 0.4.509（UXP 0.3.151）

- 双击文字智能对象的内容缩略图可在项目支持的各个 Windows Photoshop 版本上自动识别。识别依据为实际图层面板、缩略图和对象文字源。
- 可读取段落框的文字层和文字智能对象，其 Caps 正文输入框和画布草稿共用文字源的排版宽度。窄面板可横向滚动，拖动段落框后沿用新宽度。
- 新版后台首次运行时会自动开启并检查诊断滤镜，包括旧版已关闭自动安装的电脑。Photoshop 打开时等它正常退出，缺少目录写入权限时由 Windows 请求确认。当前版本内手动关闭或取消授权，后台重启后仍保留该选择。

## 0.4.508（UXP 0.3.151）

- 修复诊断滤镜安装等待期间，Caps 的新建图层、纯色填充和工具切换可能被误报为「操作进行中」的问题。
- 启用自动安装并关闭 Photoshop 后，后台会先尝试安装。写入 Photoshop 插件目录被拒绝时会请求 Windows 授权。取消后可在后台点击「授权安装滤镜」重试。
- 后台窗口、网页标签、顶栏、插件页及主程序图标统一使用托盘的蓝底浅色手写 PS／MENU 标志。托盘发现新版时显示红点。

## 0.4.507（UXP 0.3.151）

- Caps 恢复 0.4.494 的图层读取顺序。读到图层前遇到剪贴板命令时，仍打开的菜单会在命令结束后读取当前选区。旧的无效命令也不会挡住新的图层读取。
- 后台独立检查诊断滤镜，Photoshop 打开时检查文件不占用菜单操作。关闭 Photoshop 后仍可自动安装或更新滤镜。

## 0.4.506（UXP 0.3.150）

- **羽化与密度**。两条滑轨的目标长度均为 160 逻辑单位。数值和单位放在每行末尾，靠近屏幕边缘时滑轨按可用宽度收短。拖动可预览，双击可输入，确认后可一次撤销。
- **渐变与快捷键**。打开形状菜单时直接显示当前填充，只列出其他可切换类型。已有渐变先显示只读时间轴，鼠标移入后进入画布编辑。带方向的渐变支持旋转和输入角度。修复了画布交接时可能出现的短暂空白，并改进了切回 Photoshop 后的输入法恢复。Ctrl+Alt+CapsLock 可切换 Photoshop 原生光标。
- **后台与托盘**。深蓝托盘图标悬停显示运行版本，有正式新版时显示红点和可更新版本。点击后台顶栏版本号直达更新页，查看当前版本、可用版本及下一步操作。
- **文字、剪贴板和滤镜**。普通文字与列表标记合并写回并核验结果。Caps+C／V 改进已缓存内容的处理。后台可在 Photoshop 关闭后安装或更新项目诊断滤镜；需要写入权限时由用户确认。

本机使用 Photoshop 24.0.1 验证。其他电脑报告的偶发闪烁和第三方输入法仍需在对应环境复验。

## 0.4.494（UXP 0.3.147）

- **羽化与密度**。可编辑矢量蒙版直接显示两条滑轨。面板与「纯色／渐变／图案」组等宽，标题放在滑轨左侧，数值在上方靠右。拖动可预览，双击可输入数值。[颜色与蒙版](docs/MASK-PREVIEW.md)
- **剪贴板圆环**。光标朝某项移动时先高亮，进入实际按钮范围时执行。Caps+C／V 仍可直接处理唯一可用类型。[使用说明](docs/SHAPE-PAINT-CLIPBOARD.md)
- **Caps 快捷键**。展开菜单进入浏览状态后，由热键组件分发快捷键。数值、搜索和文字控件可继续使用当前输入法。[快捷键](docs/SHORTCUTS.md)
- **叠加渐变**。鼠标移入面板前显示已有的只读时间轴，移入后加载当前图层与草稿，并显示画布控制柄。[渐变编辑](docs/GRADIENT-EDITOR.md)

本机 Photoshop 24.0.1 已验证滑轨拖动、一次撤销和 Esc 恢复。实屏验收使用 4K、200% 缩放。1080p 实屏和其他电脑的长时间使用仍待复验。

## 0.4.489（UXP 0.3.147）

- **剪贴板圆环**。Caps+C／V 在仅有一种可用内容时直接执行。两项都可用时，悬停左侧「形状填充」或右侧「图层样式」即执行，光标旁显示结果。[使用说明](docs/SHAPE-PAINT-CLIPBOARD.md)
- **叠加渐变与形状控制**。新设置默认使用叠加模式。应用旁可复制或粘贴渐变，粘贴支持单层和多层。切到其他应用时暂停叠加显示。形状颜色区集中显示相关操作，羽化／密度独立且默认展开。[渐变编辑](docs/GRADIENT-EDITOR.md) · [颜色与蒙版](docs/MASK-PREVIEW.md)
- **画布表格**。支持独立列宽、列对齐、标签样式及交替填色。编辑时可在文档、透明和纯色背景之间切换。[独立表格](docs/TEXT-TOOLS.md#独立表格)
- **后台与诊断**。在 Photoshop 退出且后台空闲时释放菜单进程，宿主重开后预热。源码提供独立的 Windows 桌面卡顿记录工具及虚拟机测试脚本。

本机 Photoshop 24.0.1 已验证剪贴板圆环、单层和双层渐变粘贴，以及隔离表格的背景和写回。其他电脑上的偶发卡顿、实际 1080p 显示和长期切窗回归仍待复验。

## 0.4.474（UXP 0.3.142）

- 画布排版支持拖放表格和直接编辑单元格。可以在选中位置增删行列、设置像素宽高，以及切换左对齐、居中和右对齐。
- 表格以矢量智能对象写入。置入时使用画布放置坐标，更新后仍可从“文字源”继续编辑。[操作说明](docs/TEXT-TOOLS.md#独立表格)

## 0.4.473（UXP 0.3.141）

- 画布排版可直接点入列表、查找替换和整理结果继续编辑。文字框边缘与控制点会显示对应的 Windows 缩放指针。
- 缩放、旋转、聚焦文字和撤销移到顶部工具栏。画布外围使用 Photoshop 四档默认灰色，排版图标使用统一的轻线条。
- 更新矢量文字智能对象时，纯平移走图层移动，已有像素选区随事务恢复。保留矢量源、位置读回校验和一次撤销。

## 0.4.463（UXP 0.3.141）

- 矢量文字先完成原生 PDF 导出，再在后台裁切 PDF 页面。智能对象边框根据可见文字确定，文字源保留原段落框和换行。
- 图层查找标记带文字源的智能对象。双击查找结果的文字图标进入排版，单击图层名称仍定位图层。
- 排版窗口默认接近 Photoshop 工作区大小，沿用 Caps 投影。鼠标滚轮以指针所在位置缩放。

本版按要求先发布。Photoshop 实机写回、双击及窗口显示复验待补。

## 0.4.462（UXP 0.3.140）

- Photoshop 24.0.1 的矢量文字可在符合条件的原文档中导出，覆盖已保存和从未保存的 RGB 8 位文档。紧凑 PDF 保留文字的原稿坐标。更新独占内容时保留原图层，更新共享副本时保留其他实例内容。一次撤销恢复原选层和保存状态。[矢量文字对象](docs/TEXT-VECTOR-OBJECTS.md)
- 高级段落排版加入日文标点间距、避头尾、避头尾方式和东亚标点悬挂。普通文字和矢量文字源都支持按段落应用。[文本工具](docs/TEXT-TOOLS.md#画布排版)

## 0.4.452（UXP 0.3.139）

画布排版在读到正文后即可编辑，背景取图等待、失败或重试时保留草稿。字体样本由后台线程生成，连续调整排版窗口时合并同一帧的尺寸变更。查找替换、整理和列表的有效结果可直接确认，继续编辑和撤销会保留对应的局部样式与列表选项。[文本工具](docs/TEXT-TOOLS.md#画布排版)

Caps 在确认嵌入矢量对象带有有效文字源后显示「文字源」。水平点文字和段落框根据置入四角换算编辑位置和字号。输入法保护增加对 TSF 上下文变化的即时复核，并隔离不同会话的旧恢复记录。[输入法兼容性](docs/HOOK-COMPATIBILITY.md)

本机运行版本与安装包哈希已核对。Photoshop 24.0.1 上完成实际文字源、字符及段落样式和编辑几何读取。原位 PDF 仍用于隔离开发验收，已验证一组 72 ppi 生成和置入，完整撤销、300 ppi 与更新仍待验证。正式矢量生成沿用现有流程。紧凑 PDF 裁切、C++ 宿主插件和故障电脑的输入法复验仍待完成。

## 0.4.444（UXP 0.3.137）

画布排版在点选和编辑时保留同一份本地文字布局。段落框沿左右两边拖动可调整宽度并固定对边，底边和底角可调整高度。排版窗口可拖动标题移动，也可拖外缘或角落调整大小。段落框的变化留在草稿中，确认后才写入 Photoshop。[操作说明](docs/TEXT-TOOLS.md#画布排版)

本机已更新后台、原生组件及 UXP。原生自测通过，Photoshop 24.0.1 的隔离副本已验证 Caps 唤出、点击前后文字框及内容稳定、左边缘调整的写回与一次撤销。副屏实机拖拽复验受系统光标落到显示器边界影响，待补齐文字框和窗口的完整拖拽。原稿与资源已恢复，证据见 `.runtime/text-444/`。

## 0.4.443 本机候选（UXP 0.3.136）

画布排版默认根据选区决定字符和段落的作用范围，同一草稿可以保留多处独立的格式，重选时读回各字段原值或混合状态。新增逐行或全段排版、罗马标点悬挂、断字条件及两端对齐的词距、字距和字形缩放参数。

排版窗口只读取 Photoshop 画布，编辑期间使用本地草稿，关闭时丢弃未提交的正文和样式。生成、更新或拆分需主动确认。背景、颜色、缩放和作用范围单独保存，可一键恢复视图默认。字符和段落设置可保存为具名预设。正式写入的换行、字偶和字形以 Photoshop 为准。[操作说明](docs/TEXT-TOOLS.md#画布排版)

已核对本机后台、原生菜单、热键组件与 UXP，并通过 Caps 实按验收。Photoshop 24.0.1 的隔离文档验证了关闭时历史保持、选区字体和指定段落可独立写入，以及高级段落设置写入后可读回和一次撤销。一次字体写入超过验收等待时限，按原对象读回确认写入结果后关闭隔离副本。证据见 `.runtime/text-440/` 与 `.runtime/text-443/`。

## 0.4.439 本机候选（UXP 0.3.135）

进阶字符和 OpenType 的开关改为可直接点击的图标。开启状态高亮，混合或继承状态显示短线，悬停可读名称和当前值。保留数字样式、大小写和上下标的多选下拉。右侧编辑、查找替换、整理、拆分、列表和表格统一使用图标加文字，窄窗中整组按钮按可用宽度换行。

本机后台与原生资源已核对。原生自测验证开关开启、关闭、恢复和查找替换的命中。实机核对 Caps 唤出、200% DPI 的左右栏、520 逻辑像素窄窗及最大化／还原。实体点击后的预览复验尚未稳定完成，隔离副本已关闭，原稿和历史已核对。证据见 `.runtime/text-439/`。

## 0.4.438 本机候选（UXP 0.3.135）

调整画布排版左侧属性栏。字体和字重分行，字号、缩进和缩放等数值标注单位。段落项目常驻，当前文字不适用时显示为禁用。OpenType 名称与选项优先同排，窄窗重新排列，确认按钮固定在右下角。

本机后台、原生菜单与热键组件已完成版本和哈希核对。通过原生自测，并在 Photoshop 24.0.1 的隔离副本上核对 200% DPI 下的正常窗口、520 逻辑像素窄窗、属性栏滚动、最大化与还原。系统 Caps 输入唤出通过，排版实屏通过项目入口打开。隔离副本已关闭，核对原稿的历史与未保存状态。证据 `.runtime/text-438/`。

## 0.4.437 本机候选（UXP 0.3.135）

修复在画布输入中文候选后，Photoshop 因缺字回退到其他字体而导致准确预览报错。原生排版校验记录实际使用的字体范围，分层 PSD 保存重开后仍可继续编辑。新建及重开后的更新均与预览逐像素一致，四倍预览通过恢复核验。

0.4.437 已更新到实际后台。在 Photoshop 24.0.1 的独立排版窗口中通过 Windows 系统输入验证 Caps、鼠标缩放、中文拼音候选、上屏及准确预览。两个新字进入同窗草稿，测试文档仍处于原历史状态。隔离文档已关闭，原稿与插件读取核对一致。证据 `.runtime/text-437/ime-input.json`、`.runtime/text-437/ime-fallback-acceptance.json` 和 `.runtime/text-437/ime-fixture.json`。

同一版本通过 Windows 鼠标输入核对拖选、按选中文字绘制候选字体样本、悬停试用、移开恢复和点击选定。试用和选定均只应用于同一文字选区，三个准确预览均保留 Photoshop 原历史。证据 `.runtime/text-437/font-system-acceptance.json`。

## 0.4.436 本机候选（UXP 0.3.135）

画布排版的缩放、背景、工具切换、列表和表格操作改用常见的排版图标和悬停提示。缩放和背景可同行排列，窄窗时换行。保留字体名、数值、OpenType 专业选项和写回动作文字。

已更新本机后台。Photoshop 24.0.1 隔离文档上通过 Windows 系统键鼠输入验证 Caps 唤出、鼠标打开排版、悬停提示、放大到 120% 和适合窗口。中文输入法候选可上屏，真实输入发现新字缺字回退导致准确草稿报样式校验错误。测试副本已关闭，原稿、历史与文件哈希核对一致。证据 `.runtime/text-436/`。

## 0.4.435 本机候选（UXP 0.3.135）

画布排版采用连续属性栏，上方是常用字符与段落，下方是进阶字符、手动字偶和 OpenType。左栏无需展开即可滚动，去掉重复的字体名称输入。缩小窗边留白，调整三栏宽度和分隔线，最大化和关闭采用 24×30 逻辑像素的窗口图标。确认按钮固定在右下角，按文字、拆分或表格显示对应的动作。

包含 0.4.434 验证过的混合字体预览修复。原生构建、控件回归和冻结资源校验通过。本机实际后台已从 0.4.433 切换，Photoshop 原会话、原稿、监视器位置与配套进程身份已核对。真实键鼠验收单独追踪。证据 `.runtime/text-435/`。

在实际排版窗口会话中通过项目接口验证选区字体试用、移开恢复、选定及矢量写回。预览前后历史一致，写回与预览逐像素一致，测试副本已关闭并恢复原稿。界面自动化无法绑定本机 Photoshop 窗口，字体下拉的实际鼠标操作和 Caps／输入法待验。证据 `.runtime/text-435/interactive-fixture.json`。

## 0.4.434 本机候选（UXP 0.3.135）

修复混合中英文字选区换字体后独立预览停在旧画面的问题。Photoshop 在生成矢量草稿时会补齐继承段落的默认属性，校验现识别等效的读回，同时核对具体字体和非默认属性。独立画布工具条显示排版进度，并在准确预览失败时提供重试。

用反馈文档的隔离副本验证普通选区换等距更纱黑体 Slab SC 和已有对象选区换字重。选区外字体保持，原尺寸草稿与写回逐像素一致，四倍预览和原稿恢复通过。证据 `.runtime/text-434/accepted-mixed-font.json`。冻结候选已构建，实际后台切换与窗口验收另行核对。

## 0.4.433 本机候选（UXP 0.3.135）

字体和字重下拉显示当前选区的候选字形。段落文字可拖右侧、底部和右下角调整文本框。画布排版按当前图层提供一个矢量生成或更新按钮，列表可以直接写回成矢量对象。

本机 Photoshop 24.0.1 验证普通段落和编号列表的直接生成，以及移动和缩放后的对象更新。四种创建／更新场景的原尺寸草稿与写回逐像素一致。四倍预览、原稿恢复及一次撤销和重做通过。编号列表的更新使用双核配置，完成后已恢复资源设置。已切换本机后台，实机键鼠验收继续跟踪。证据 `.runtime/text-432/vector-acceptance.json` 与 `.runtime/text-433/`。

## 0.4.430 本机候选（UXP 0.3.134）

画布排版保留在所属 Photoshop 工作区，失焦和外部点击保留草稿并暂停新的宿主请求。选区样式在设置时记录目标范围，移动光标保持原范围。已切换本机后台，通过原生窗口状态、文字范围和外部点击模拟。截图工具及实体 Caps、输入法仍待实按复验。

## 0.4.429 本机候选（UXP 0.3.134）

Caps 圆环左侧放置「画布排版」和「文字源」，右侧固定「选择相邻图层」。原生点击、手势松键和三档字号通过回归，已切换本机后台。

## 0.4.428（UXP 0.3.134）

修复更纱黑体等字体应用到文字选区后出现的读回错误。Photoshop 会按字体重算内部标记，校验继续比较实际字体、选区及其他排版属性。Photoshop 24.0.1 的普通文字和矢量文字在隔离文档中通过预览与写回的逐像素对照，选区外的字体保持，原稿已核验恢复。

已知问题包括画布排版随外部截图工具获得焦点而关闭，以及用户反馈部分点击后画布显示回退。上述像素对照通过 Photoshop 接口完成，点击复验、Caps 与输入法验收仍待完成。

## 0.4.427 本机候选（UXP 0.3.133）

字符与段落常用字段采用图标和输入框。字体族与字重可以作用于画布选区，悬停候选时由 Photoshop 渲染临时预览。点击选定后可确认写回。新增手动字偶微调、显式零字偶及恢复自动，并提供上下文连字、样式替代、花体、标题替代、装饰字形、分数、序数和数字样式。

普通文字和矢量文字通过相邻字偶与 OpenType 组合的原尺寸逐像素对照及四倍草稿恢复。五次同文档的完整画布读取中位数为 0.55 秒。原生模拟中的自动草稿请求从约 0.60 秒缩短至 0.39 秒。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.424 本机候选（UXP 0.3.131）

排版窗口左栏改为可收起的字符与段落区，新增字体族和样式、字偶间距、文字颜色、常用高级字符选项、七种对齐及断字。窗口操作和对齐使用带悬停提示的图标。文本在背景载入期间即可编辑，字体目录按需批量读取。五次同文档读取的中位数从 13.72 秒降到 0.59 秒。普通文字与矢量文字的组合排版通过 Photoshop 原尺寸逐像素对照、四倍预览恢复和单步历史写回检查。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.421 本机候选（UXP 0.3.128）

画布居中，左栏提供字体、字符和段落控制，右栏保留文字处理、表格与写回。顶部可拖动窗口，右上角可最大化、还原和关闭。字体选择器读取 Photoshop 已识别的字体与样式。画布提供文档、透明和可选色纯色背景。普通文字、矢量文字、新建表格及移动缩放后的表格均通过 1×／4× 预览恢复检查，1× 隔离草稿与正式写回后同样隔离的参考图逐像素一致。实体 Caps 和输入法留待统一验收。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.420 本机候选（UXP 0.3.127）

矢量文字和独立表格在同一个画布自动显示草稿，放大时重新置入矢量 PDF 合成高清画面。已在 Photoshop 核对 300 DPI 矢量文字、72 DPI 新建表格和移动缩放后的表格。三组原尺寸草稿与正式写回逐像素一致，四倍草稿通过恢复核验。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.419 本机候选（UXP 0.3.126）

普通文字、样式和编号列表的准确草稿自动显示在左侧画布。输入停顿后刷新，继续编辑可在文字框撤销和重做。画布放大时自动请求更高分辨率的 Photoshop 合成。编号列表和段落样式的四倍图通过行位及恢复对照，原尺寸草稿和正式写回逐像素一致。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.418 本机候选（UXP 0.3.125）

画布排版加入自动／固定行距、基线偏移、字符水平／垂直缩放和左／中／右段落对齐。普通文字通过低 CPU 和正常配置的草稿、逐像素写回及一次撤销检查。矢量对象的生成、更新和可编辑源读回通过。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.416 本机候选（UXP 0.3.123）

Caps 直接打开画布排版。普通段落文字使用 Photoshop 的实际文字框，在透明背景上编辑；框内字号随画布缩放。支持的普通文字草稿在离开文字框后自动刷新 Photoshop 合成。拖动窗口顶部标题可在 Photoshop 工作区内移动面板。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.415 本机候选（UXP 0.3.123）

独立排版窗口在同一 Photoshop 工作区内保持在前方，支持在排除当前文字层的画布上编辑。右侧提供字符、段落和普通文本工具。可以在同窗生成矢量智能对象；分层 PSD 保留可从 Caps 的“文字源”重新编辑的正文与样式。实际后台已更新，排除目标的背景与 Photoshop 参考合成逐像素一致，已核验矢量写回和源文字读回。真实窗口焦点与输入交互、矢量草稿的准确预览及缩略图双击仍待验收或实现。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.412 本机候选（UXP 0.3.122）

排版窗口支持普通段落文字的左缩进、右缩进和首行缩进。三个字段与原有排版共用作用范围、Photoshop 草稿预览和一次写回。72 DPI 双核及 300 DPI 正常配置通过静默预览、恢复和逐像素比对。Caps 与中文输入法的实体操作留待统一验收。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.411 本机候选（UXP 0.3.121）

维护脚本统一运行原生菜单模拟及低 CPU、正常 CPU 下的 Photoshop 隔离测试。自动阶段通过现有服务核验图层读取、修改、多选和撤销，Caps 与中文输入法实按集中记录到同一份报告。[低干扰测试](docs/QUIET-TESTING.md)

## 0.4.410 本机候选（UXP 0.3.121）

Photoshop 生成草稿画布期间保留原生排版窗口。草稿图像就绪后仍在原窗口内显示，结果未知时继续显示忙碌保护。

## 0.4.409 本机候选（UXP 0.3.121）

在同一排版窗口预览普通文字层的正文、样式和列表草稿。Photoshop 24.0.1 的 sRGB／RGB 8 位文档通过静默取图、历史恢复以及与最终写回逐像素比对。可缩放和平移草稿画布，最新预览完成后可一次写回。[操作说明](docs/TEXT-TOOLS.md#画布排版)

## 0.4.408 本机候选（UXP 0.3.120）

排版窗口增加独立表格。可编辑单元格、增减行列，新建时保留原文字层。表格使用 Photoshop 字形轮廓和矢量网格，单元格数据随智能对象保存。移动或自由变换后仍可从“文字源”进入同一窗口继续编辑。[操作说明](docs/TEXT-TOOLS.md#独立表格)

## 0.4.407 本机候选（UXP 0.3.119）

通过可选 Generator 组件，在独立 C++ 排版窗口读取 Photoshop 合成原画布，保留透明边缘，支持缩放和平移。正文、列表和排版共用目标快照。六项排版支持整层、文字选区或当前段落，跨段选区中的段距按段应用。当前读取的是原画布，未提交的排版草稿仍在正文区编辑。[用法与边界](docs/TEXT-TOOLS.md)

## 0.4.405 本机候选（UXP 0.3.118）

Caps 文本工具增加整层排版，普通文字和原生 PDF 文字对象共用样式草稿。PS 24.0.1 在 72／300 DPI 核对了普通文字的六项字段和一次撤销。矢量对象已核对创建、缩放后独立更新、字距、保存重开及恢复原稿。生成文字对象时减少了原稿和生成文档之间的切换。独立画布与无感写回继续跟踪。[文本工具](docs/TEXT-TOOLS.md)

## 0.4.404 本机候选／UXP 0.3.117

短按 Shift+F 可进入可编辑的图层隔离，点击画布提示或再次短按可退出；长按用于临时独显。Ctrl+Shift+F 可切换 PS 原生屏幕模式。PS 24.0.1 已核验退出后的编辑保留、长按恢复和关闭渐变叠加后的首次 Caps 唤出。[用法及限制](docs/LAYER-FOCUS.md)

## 0.4.399 本机候选／UXP 0.3.112

在 Photoshop 非输入区域按住 Shift+F，可临时聚焦并独显选中的图层或组。松开任一键或按 Esc，恢复图层可见性与聚焦前的视图。支持多选及嵌套组。本版需要同时更新主程序和内置插件。

## 0.4.398 本机候选／UXP 0.3.111

形状图层的「图案」列表支持缩略图，展开后在后台加载。经典模式复用渐变小样纹理，编辑颜色、透明度、形状或尺寸会刷新。叠加面板随画布平移时保持可见；画布跨过工作区上下缘时，面板会移回可用区域。

## 0.4.397／UXP 0.3.111

后台「概览」新增「重启后台」。服务正常退出后重新打开，保留设置和任务记录。旧版 Photoshop 预览返回无法识别的结果时，后台会结束主动等待，转为核对原请求。只有收到有效回执才恢复新的修改。

## 0.4.396／UXP 0.3.111

渐变叠加按 Esc 或点击 × 会立即收起面板和画布控制柄。草稿通过原关闭请求保存，Photoshop 在后台完成撤回。若旧版 Photoshop 的脚本退出回执仍待核对，服务继续保护原请求，新修改需等待核对结束。

本版同时包含 Caps 原生设置、纯色和图案入口、两阶段悬停加载渐变、吸管光标和 R 旋转视图。

## 0.4.395 本机候选／UXP 0.3.111

Caps 悬停渐变入口时显示占位面板，移入面板才加载图层渐变和草稿。纯色和图案入口支持点击切换。可点击入口显示手形，取色使用尖端对准采样点的吸管。角度渐变以细线显示范围，画布支持按住 R 拖动旋转。

## 0.4.393 本机候选／UXP 0.3.111

普通 Caps 菜单右下角可就地打开原生全局设置，调整菜单行为、快捷键、渲染、远程兼容及渐变编辑偏好。

## 0.4.392 本机候选／UXP 0.3.111

形状菜单悬停当前填充可直接编辑，其他类型需要点击。经典渐变面板提供五种形状、RGB 形状示意、上下两条节点轨道和渐变参数。打开菜单时一次读取填充数据。

## 0.4.391／UXP 0.3.110

切回 Photoshop 后，渐变叠加通过当前插件会话静默核对画布位置。前台工作区的渐变面板与控制柄保持在画布上方，切到其他应用或打开模态窗口时让开。

## 0.4.388 本机候选／UXP0.3.110

渐变条先按画布宽度展开，取色器接在右侧。拖动顶部「参数」和「应用」之间的空白处可移动整组面板。画布空白处显示滴管光标，可直接为颜色节点取色。移除常驻状态行、节点百分比和单独的取色按钮。单独按住 Z 或空格时保留渐变预览，实际导航后再重新读取画布。

## 0.4.387 本机候选／UXP0.3.110

渐变叠加窗口以非激活方式显示。调整色标、透明度或颜色时保留 Photoshop 的键盘焦点，进入数值输入时才激活编辑器，结束输入后将焦点交回 Photoshop。

## 0.4.386 本机候选／UXP0.3.110

渐变草稿仅在首次成功读取画布后自动进入实时预览。画布重新核对、切回 Photoshop 或临时导航完成时保留草稿，不自动重播。瞬时窗口几何变化在稳定前暂停控制柄输入；若很快恢复原位置，继续使用原预览。

## 0.4.385 本机候选／UXP0.3.110

渐变预热使用当次核验的 Photoshop 窗口身份。实时预览模式首次读取有效画布后自动预览已恢复的草稿。切到其他应用会恢复原渐变，切回后继续显示编辑控件，下一次调整才更新画布。输入保护同步核对当前 TSF 上下文并在进入输入框时恢复原值。

## 0.4.384 本机候选／UXP0.3.110

后台渐变模式的圆点和文字对齐。Caps 的纯色、渐变和图案组沿圆环居中，避开上方排序和下方操作。叠加模式保留 150 毫秒防误触，Caps 菜单唤出时补充预热隐藏窗口，悬停计时结束后即发出打开请求。

## 0.4.383 本机候选／UXP0.3.110

启用叠加模式时，Photoshop 工作区就绪后提前准备一扇隐藏的渐变窗口。打开编辑器时复用同一工作区的窗口，仍按当前文档、图层和画布位置进行核对。

## 0.4.382 本机候选／UXP0.3.110

单选形状图层时，「选择相邻图层」移到圆环右侧，左侧保留竖排编辑入口。叠加模式移入已有渐变的入口即发出打开请求。原生窗口初始化与 Photoshop 目标读取并行，完成焦点、输入保护和画布核对后显示。

## 0.4.381 本机候选／UXP0.3.110

渐变编辑设置改为「经典模式」与「叠加模式」二选一。经典模式打开原有简易面板，叠加模式直接打开画布编辑。

## 0.4.380 本机候选／UXP0.3.110

形状图层的纯色、渐变、图案入口改为竖排。后台的渐变画布叠加设置新增「悬停渐变时直接进入叠加编辑」。默认打开简单面板。勾选后，悬停现有渐变即可打开画布叠加，其他填充类型仍需先确认使用渐变。

## 0.4.379 本机候选／UXP0.3.110

透明度取色区、时间轴和画布透明度节点使用棋盘格。0% 显示完整格纹，100% 显示实心白色。切回 Photoshop 时，位置仍有效的画布控制柄继续显示，完成核对后恢复编辑。写入前取消的预览保留草稿并回到编辑状态。

单选形状图层的填充与描边提供纯色、渐变、图案三个悬停入口。更换类型仍由点击对应操作或选定图案触发。

## 0.4.378 本机候选／UXP0.3.110

打开渐变叠加时将焦点留在 Photoshop，恢复的草稿在继续编辑时才启动实时预览。画布位置重新核对期间保留底部面板和关闭入口。退出可以立即受理，正在恢复的预览继续走原事务核验。

## 0.4.377 本机候选／UXP0.3.110

画布叠加在完成定位并提交首帧后显示。左侧由 246 降至 138 逻辑像素，可在时间轴与参数之间切换，右侧取色器继续底对齐。

## 0.4.376／UXP0.3.110

渐变叠加改为紧凑布局。类型和应用操作放在顶部，位置、中点与渐变参数按三列对齐，颜色通道移至右侧取色器下方。两块面板保持底对齐，主面板高度缩至 246 逻辑像素。

画布校验保留临时禁用但几何未变化的 Photoshop 视图，减少宿主重绘引起的隐藏和预览取消。编辑器所属下拉窗口纳入前台身份校验，回到原 Photoshop 工作区后，经新视图和目标核对恢复当前草稿预览。叠加窗口在显示前等待热键组件确认登记，原生 IME 交接同时识别渐变面板、控制柄和所属弹出窗口。

状态显示「正在更新 PS 画布…」，只有当前草稿对应的宿主帧已确认才显示「已更新 PS 画布」。22 项渐变专项、26 项共享预览测试、UI 契约、正常／双 CPU 原生自测及热键自测通过。原生自测覆盖临时禁用的视图几何保留、真实几何改变失效、字号与颜色通道布局，并核对浅灰主题截图。Photoshop 24.0.1 正常／低 CPU 的填充和形状接口验收通过，预览取消与一次撤销已读回，隔离文档关闭，原稿和资源恢复。已备份 12 份渐变草稿，正常退出旧服务并更新实际入口与 dist，运行服务、菜单、热键及 PS 均为 Medium。桌面窗口绑定故障仍影响连续拖动、下拉框和首次唤出 IME 的实机键鼠验收，这些范围保留待验。默认受限环境未提供自测窗口的 IME 上下文，正常本机环境的完整自测通过，原失败日志保留。证据在 `.runtime/gradient-376/`。

## 0.4.375 本机候选／UXP0.3.110

渐变编辑直接进入画布叠加。底部主面板宽度限制为 560–900 逻辑像素，右侧调色区加宽到 222 逻辑像素并底对齐。原有方向、缩放、中心及插值参数在底部编辑。选中透明度节点时，右侧自动切换为黑白不透明度条、百分比和中点控件，选中颜色色标恢复取色器。画布节点统一使用同一投影，角度渐变首尾沿各自轨道错开。

实际运行入口及 dist 已更新到 0.4.375，服务、MenuHost、HotkeyHost 与 Photoshop 均为 Medium 完整性级别。18 项渐变专项、UI 契约、正常／双 CPU 原生自测及冻结资源核验通过。原生自测覆盖黑白条点击、节点类型切换、三档字号、完整参数、宽度边界与旋转／反向投影，已核对两种右侧面板的渲染截图。Photoshop 24.0.1 正常／低 CPU 填充及形状接口验收通过，预览取消和一次撤销已读回，隔离文档已关闭，原稿及资源恢复。桌面工具持续返回窗口身份绑定错误，实际 Caps 唤出与叠加面板键鼠验收待完成。证据位于 `.runtime/gradient-375/`。

## 0.4.374 本机候选／UXP0.3.110

画布叠加渐变的底部面板可直接选择 Photoshop 的线性、径向、角度、对称和菱形。与独立窗口共用形状控件，填充和描边分别调整，切换保留色标与其他参数。

实际运行入口与 dist 已更新至 0.4.374，配置和冻结资源已核对。18 项渐变专项、UI 契约、前端构建及正常／双 CPU 原生自测通过，原生自测覆盖五种形状点击、三档字号和填充／描边布局。Photoshop 24.0.1 正常／低 CPU 隔离接口验收通过，覆盖径向／对称预览、取消恢复和一次撤销，测试文档已关闭，原稿和资源已恢复。服务、MenuHost、HotkeyHost 与 PS 均为 Medium 完整性级别。桌面控制工具返回窗口身份绑定错误，实际 Caps 唤出和叠加面板键鼠验收待完成。证据在 `.runtime/gradient-374/`。

## 0.4.373 本机候选／UXP0.3.110

「维护 → 应用更新」中的发行说明保留原文换行，长文本随窗口宽度折行。展开时随页面滚动。版本标签显示上次检查到的正式版。

## 0.4.372／UXP0.3.110

后台改用系统 WebView2 Runtime，关闭浏览器扩展支持。默认窗口为 760×340 逻辑像素，概览可直接看到连接、文档和常用操作。插件页将版本明细和正常的加载登记收入「安装详情与维护」。内容较长的页面可单独滚动，窗口可按需放大。缺少 Runtime 时可在浏览器手动打开本机后台地址。

此次也包含下列 0.4.370 和 0.4.371 的 Photoshop 版本检测、后台导航及渐变叠加改进。

## 0.4.371 本机候选／UXP0.3.110

后台默认窗口缩小到 840×650，主导航集中为概览、菜单设置、插件管理和维护。概览优先显示 Photoshop 连接和常用动作，维护集中更新、诊断、稳定性、任务和日志。原页面链接仍可打开对应分区。

渐变叠加的显式吸管使用画布命中区域，保持 Photoshop 前台焦点。图层行高亮在画布导航期间保持可见，并容忍同一图层面板的短暂重绘。切换目标或离开 Photoshop 工作区后仍隐藏。

渐变的 COM 读取与旧版实时预览绑定当前运行的 Photoshop 路径及版本。画布渐变条可点击新增不透明度节点，拖动中心旁的方向手柄可旋转。Ctrl 和 Shift 支持颜色与不透明度节点多选，再成组调整位置、颜色或不透明度。

## 0.4.370 本机候选／UXP0.3.110

后台自动合并 Adobe 安装登记、Windows 安装信息、标准安装目录与 COM 登记。点目标版本旁的「设为默认」即可切换，目标 Photoshop 可以保持关闭。Windows 的默认类、版本指向和启动路径全部匹配才报告成功。缺少有效 COM 入口的安装仍会显示。

后台采用紧凑顶栏和分隔线，连接、诊断和稳定性分成独立页签。常用设置、插件管理和快捷键使用并排布局，任务和日志在各自内容区内滚动。

## 0.4.369／UXP0.3.110

后台「插件管理 → 插件与版本」增加 Photoshop COM 默认版本切换。选择当前打开的 Photoshop 版本可设为当前 Windows 用户的默认 COM 入口。切换后会确认通用入口连到同一版本。失败时恢复切换前的设置，也可手动恢复首次切换前的设置。

后台页面和标签页使用独立链接。可复制链接，重开时保留相应页面，浏览器前进后退可返回上一个分区。应用窗口使用独立 Edge 配置，启动时禁用扩展。后台正文、链接及右键沿用浏览器操作。

已核对实际运行入口、Caps 唤出和 Esc 关闭。在本机 Photoshop 24.0.1 上，通过后台写入默认 COM 设置、验证连接，再恢复原始设置。已覆盖 Photoshop 2023 与 2024 的切换及失败恢复单测，双版本实机切换待验证。

## 0.4.368 随 0.4.369 发布／UXP0.3.110

当 Windows 的 Photoshop COM 注册指向其他已安装版本且无法连接时，支持原生 UXP 实时重绘的 Photoshop 可从当前插件读取画布位置。读取前后校验 UXP 会话、文档和图层。仅有一个 Photoshop 进程且与编辑器窗口相符时才使用此路径。

在 Photoshop 24.0.1 隔离文档中，正常及双逻辑处理器条件下的填充和形状均核对了 UXP 与 COM 的画布变换、视口、文档尺寸与图层边界。专项测试覆盖 COM 不可用时的分流及多进程拒绝。已备份并恢复本机原稿，双版本装机的 Photoshop 2024 仍待实测。

## 0.4.367／UXP0.3.109

实时渐变在 Photoshop 忙于处理上一帧时只保留最新的待处理值。松手后的最终坐标优先发送，仍需 Photoshop 完成当前重绘。Esc 结束预览并恢复原渐变，应用继续使用一次撤销。旧版 Photoshop 的画布叠加将左键按下和松开直接交给编辑器拥有的画布控件，以免宿主在拖动时等待全局左键松开。

Photoshop 24.0.1 上用同一隔离 RGB 形状、相同视图和系统鼠标输入对比 0.4.366 与 0.4.367。每种 CPU 配置均执行三段约两秒的拖动，采样四个真实画布像素。首个像素变化正常配置从 2.09 秒降至 0.83 秒，双逻辑处理器从 2.11 秒降至 0.90 秒。两种配置在鼠标按住期间都从 0 次可见更新增至 4 次。六次松手的最终值送达宿主范围从 98–168 毫秒变为 27–98 毫秒，中位数由 133 毫秒降至 27 毫秒。新版有五次捕获到最终值实际显示，约 0.34–1.53 秒。另一次在旧帧仍重绘时按 Esc，原渐变经像素与终态确认恢复。双 CPU 租约已恢复原优先级及亲和性。

本次公开版还包含 0.4.363–0.4.366 的紧凑双轨、范围两端缩放、可自定义的绿色图层高亮、F 聚焦、画布直接取色与渐变条点击加色标。UI 契约、49 项专项和冻结资源已核对。拖动性能覆盖本机 Photoshop 24.0.1 的画布叠加，更新频率仍受宿主重绘限制。其他 Photoshop 版本及复杂原稿的拖动延迟未测。原始数据见 `.runtime/gradient-367/`。

## 0.4.366 本机候选／UXP0.3.109

RGB 画布叠加默认可从画布取色，颜色写入当前颜色色标。渐变条主体仍用于新增色标，已有手柄保留自己的操作。按住空格或 Z 时交还 Photoshop 导航。用于接收鼠标输入的透明范围覆盖画布，彩色控制器仍只绘制局部位图。

隔离 Photoshop 文档实测直接取色与屏幕 RGB 一致，点击渐变条可新增色标，两次预览均经 Esc 恢复。针对全画布命中区复验了空格平移、Z 缩放和松键恢复。17 项渐变专项、UI 契约、正常及双 CPU 原生自测通过，实际入口和冻结资源已核对。隔离文档已关闭，原稿与原工具已核对。证据见 `.runtime/gradient-366/`。

## 0.4.365 本机候选／UXP0.3.109

图层高亮默认改为绿色。独立及叠加渐变编辑器使用更小的文字、按钮和间距。底部范围条可以拖动两端缩放，拖动中间平移。

画布导航限于按住空格平移或按住 Z 缩放，松键回到原工具和渐变控件。禁止空闲时画布滚轮移动和切换其他工具。单击画布渐变条主体即可加色标。重绘复用位图和渐变采样，只上传控制器覆盖的区域，视图位置确认后先恢复控制器再接回实时预览。

实际入口已更新。在 Photoshop 隔离文档验证绿色、范围条两端拖动、短按 Z、按住 Z 缩放、按住空格平移、松键恢复、空闲滚轮及 B 被拦截和点击条身加色标。当前测试视图中，控制器的单次上传由 3,518,080 像素降为 238,576 像素。17 项渐变专项、前端及原生 UI 契约、正常与双 CPU 原生自测通过。测试预览已恢复，隔离文档已关闭，原稿和原工具已核对。未实测极端放大倍率与混合 DPI。证据在 `.runtime/gradient-365/`。

## 0.4.364 本机候选／UXP0.3.109

画布叠加时，图层面板里的目标行沿用 Photoshop 原生选中边界，显示可自定义的临时底色。默认红色，在「菜单设置 → 常用 → 渐变画布叠加」可更换颜色或关闭。颜色保存在本机菜单设置，退出或切到独立窗口时撤去高亮。

已部署本机实际入口。隔离 Photoshop 文档验证默认红色、自选蓝色、关闭偏好、相邻行及命中保持、换选隐藏与切回恢复、实时预览期间高亮及 Esc 恢复原生灰底。17 项渐变专项、32 项 Caps 输入与设置兼容检查、前端和原生 UI 契约、正常／双 CPU 原生自测及冻结资源核对通过。隔离文档已关闭，原稿与原工具已核对，无活动待核对请求。未实测其他主题、混合 DPI 和实体 Caps 键。证据见 `.runtime/gradient-364/`。

## 0.4.363 本机候选／UXP0.3.109

画布叠加的底部渐变轨与右下取色器缩小留白，常用操作合并为一行。只选中不透明度节点时，取色器仍可调节轨道当前位置附近的色标。新增画布吸管，采样 Photoshop 画布显示的 RGB。F 保留所选图层聚焦，长按松开恢复视图，实时渐变预览在聚焦前恢复原值并于视图稳定后接回草稿。

隔离 Photoshop 文档验证了 Caps 入口、底部叠加布局、两种取色方式、F 的短按和长按、预览中按 F 以及 Esc 退出和恢复。取色时两端色标及不透明度保持原值。渐变专项、UI 契约、正常和双 CPU 原生自测、热键自测、冻结资源与实际入口核对通过。隔离文档已关闭，原稿、原工具及叠加偏好已核对。未实测实体 Caps 键、非 RGB 与混合 DPI，未加入 Photoshop 快速蒙版的图层行底色。证据见 `.runtime/gradient-363/`。

## 0.4.362／UXP0.3.109

画布叠加时，双轨、刻度及全览条固定在 Photoshop 视口底边，RGB 取色器固定在右下。双轨、取色器及画布控制柄共用同一草稿与选区。导航期间三者同时隐藏并释放鼠标命中，视图稳定后恢复。画布变换在导航手势结束后读取，避免干扰 Photoshop 的临时抓手。

实际运行入口和资源已核对。15 项渐变专项、6 项 UI 契约及正常／双 CPU 原生自测通过。隔离 Photoshop 文档实测空格平移、滚轮、Z 缩放，逐项核对隐藏、原位恢复及图层几何不变。底部色标与右下取色器以原生窗口按钮消息验证联动和实时预览，Esc 使用系统键盘事件验证恢复。首轮隔离测试的抓手异常已修复后复验，原稿与使用前的偏好状态已恢复。此次未扩测非 RGB、混合 DPI 与第三方截图快捷键。证据见 `.runtime/gradient-362/`。

## 0.4.361 本机候选／UXP0.3.109

「独立窗口／画布叠加」保存上次明确选择，重开渐变和重启程序后自动恢复。画布暂不可用时沿用独立窗口，保留偏好。修正启动时自动读取视图与打开渐变事务的先后关系。

实际入口、冻结资源和 Windows 完整性级别已核对。15 项渐变专项、6 项 UI 契约和正常／双 CPU 原生自测通过。通过真实 Caps 入口和原生窗口按钮消息，在 Photoshop 隔离文档中分别验证叠加、独立模式跨服务重启恢复。首轮读取过早的失败及两次指针定位失败保留，不计通过。原稿及原偏好状态已恢复，证据见 `.runtime/gradient-361/acceptance.json`。未公开发布。

## 0.4.360／UXP0.3.109

画布渐变的键盘保护收窄到文字、数字、符号及 Delete／退格／Enter，保留空格与 Z 导航；截图键、功能键和 Windows 组合键放行，PS 对话框不沿用画布工具锁。切出 PS 后，渐变条和面板留在 PS 上方、被其他窗口正常遮挡，最小化或工作区不可用时隐藏。预览可信撤销后，在继续写入前重新读取并严格比对原目标、完整填充／描边基线和参数，仅更新宿主版本号，避免缓存失效被误报成外部修改；真正的外部修改仍拒绝写入。

实际入口已更新至 360，服务、MenuHost、HotkeyHost 与 PS 均为 Medium，资源哈希和配置保持已核对。13 项渐变专项、6 项 UI 契约、正常与双 CPU 原生自测、热键自测及冻结校验通过。隔离 PS 文档 646 的同一窗口完成三次实时预览与可信取消，切出后继续拖动可重新预览，没有填充／描边版本报错；实屏和窗口层次核对确认前台测试窗口遮住渐变条、其余部分及面板仍显示。真实 Print Screen 唤起 Windows 截图覆盖层，B 仍保持 moveTool，最后真实 Esc 关闭编辑器并完成预览恢复。临时文档已正常关闭，原稿 63、10 个图层及 zoomTool 恢复，无活动未知任务。

测试中工作区启动链的 Low 权限、缺失临时字体资源及鼠标裁剪失败均保留，不计通过。最终自测由临时目录的完整同哈希组件以 Medium 运行。菜单按钮与中心拖动最终通过原生窗口鼠标消息验收，不能当作实体鼠标拖动已通过；Caps、Print Screen、B、Esc 使用系统键盘事件。Win＋Shift＋S 本轮仅代码分支自测，未做系统截图实测；未扩测第三方截图快捷键、全部渐变类型、非 RGB 与混合 DPI。证据集中在 `.runtime/gradient-360/`。发行包将 UXP 显示名称的版本号同步为 0.3.109，沿用原候选的原生组件和交互验收证据。

## 0.4.359 本机候选／UXP0.3.109

继续实屏补验，修正两处漏项：窗口通过 SetWindowPos 重新显示时同步恢复渐变面板透明度；Photoshop 移到另一显示器后，将离开画布的紧凑面板移回当前视口，画布内已有位置保留。画布太小时返回独立窗口。新增原生隐藏／显示及跨屏边界回归。

358 的实际运行入口已验证 6400% 下连续色条和完整面板；359 保留相同绘制及透明度修复，并完成约 26° 旋转画布的投影与中心点点击、两块 200% DPI 显示器间来回移动及面板可见性。最终 359 在普通画布实测空格平移 96×48 像素、滚轮移动 32 像素、Z 拖动从 100% 到约 149%；B、V 和工具栏切换被拦截，点击蓝色中心点后面板透明度保持 1000／1000；Esc 关闭全部编辑窗口，退出后 V 恢复切换工具。此前 357 的预览拖动与可信取消恢复回执继续适用于未改动的事务／热键链路。

原生正常／低 CPU 自测、6 项 UI 契约、冻结资源与实际入口一致性通过，运行组件与 Photoshop 均为 Medium。隔离文档已正常关闭，原稿、原工具和原 Photoshop 窗口位置恢复，无活动未知任务。测试脚本提前读取旧文档快照、焦点切换、鼠标裁剪和受限环境 IME 失败样本保留，不计通过。旋转组合首轮输入未产生位移；在新隔离目标上完成原生对照与叠加复验后，约 26° 旋转状态下空格平移 96×48 像素、滚轮移动 32 像素也通过矩阵读回。本轮未扩展全部渐变类型／颜色模式及混合 DPI 硬件矩阵。证据 `.runtime/gradient-357-followup/`、`.runtime/gradient-358/`、`.runtime/gradient-359/`，最终逐项断言见 `gradient-359/acceptance.json`。仅更新本机候选，未发布。

## 0.4.357 本机候选／UXP0.3.109

修正点击画布渐变中心点后控制面板消失：控制柄不抢占 Photoshop 前台，紧凑面板固定在自身原生视口。直线渐变条改用连续描边和渐变画刷，消除分段抗锯齿接缝。Esc 在按下时关闭编辑并消费对应松键，避免传入 Photoshop 中断预览恢复。

实际运行入口经 Caps 和 Windows SendInput 验证中心点点击、拖动与实时预览；最终面板仍显示应用、模式切换及节点操作。1200% 实际 Photoshop 画布中的渐变条连续，空格平移后位置正确。预览拖动后 Esc 退出，匹配回执确认取消及恢复成功。原生正常／低 CPU 自测、热键与进程范围自测、6 项 UI 契约及冻结组件校验通过；800—800000 像素的绘制对照消除了旧分段细缝。导航和工具锁定复用 356 的既有实屏证据，未改动的范围不重复扩跑。

高倍率补验中，测试脚本超过缩放上限触发 Photoshop 提示，关闭后该调用明确取消；随后 6400% 补验遭遇测试鼠标裁剪／入口点击失败，均未计入通过。高于 1200% 的实屏连续性、角度渐变、旋转和跨屏仍待验，不以绘制专项代替实屏结果。

旧 Esc 问题产生的测试请求未知记录已完整归档；在用户明确授权后仅结束旧项目服务并释放已弃置测试的活动记录，原未知与恢复未确认状态保留，未重发或改成成功。最终入口为 357，服务、菜单、热键与 Photoshop 均为 Medium；原稿和 Photoshop 原会话保持，测试文档正常关闭，无活动待核对任务。证据见 `.runtime/gradient-357/`，原未知审计见 `.local/recovery/gradient-357/unknown-88d591aa35a1ce0001ada90ca9552ee2/`。本机候选未发布。

## 0.4.356 本机候选／UXP0.3.109

画布叠加使用实际 Photoshop 视口结构定位，不再依赖固定子窗口编号；返回 Photoshop 焦点后保持叠加可见，退出叠加恢复普通窗口层级。视图读取被 Photoshop 临时拒绝时限时重试。

2026-11-15 在实际运行入口，以 Medium 权限的 Windows SendInput 经 Caps 菜单打开隔离形状渐变，完成实屏自动交互验收：空格平移 96×48 像素、滚轮上移 32 像素，控制柄均等量移动；Z 点击及恢复原 Scrubby Zoom 选项后的水平拖动缩放均更新叠加，后者从约 104.6% 到 152.3%。B、V 和工具栏点击被拦截；Esc 关闭编辑及全部叠加窗口，退出后 V 恢复切换工具。首轮短点击未产生有效缩放与鼠标裁剪异常保留为失败样本，不计通过。测试驱动修正权限和键盘定位检查后完成上述验收。

原稿、原工具与 Scrubby Zoom 选项已恢复，临时文档正常关闭，服务空闲且无恢复任务。复用此候选已有专项、原生正常／低 CPU、构建及运行组件校验；本轮未改产品代码或重新发布。证据见 `.runtime/gradient-input-356/`、`.runtime/gradient-356/`。这是系统输入驱动的真实 Photoshop 自动测试，未冒称人工实体按键验收；连续导航逐帧延迟、旋转及跨屏仍未测。

## 0.4.354 本机候选／UXP0.3.109

画布叠加期间，Photoshop 的工具栏、其他编辑快捷键和非导航画布点击暂停。空格、Z、滚轮与画布滚动条仍可导航。在原 Photoshop 工作区按 Esc 或关闭面板即可退出并保留草稿。渐变条和命中窗口由编辑窗口统一收尾，Photoshop 拒绝读取视图时延长重试间隔。

工具和导航输入分流、原生关闭及草稿一致性、低 CPU 布局与隔离 Photoshop 工具读回均通过。本机原入口已经更新，旧渐变进程正常退出，Photoshop 保持原会话，运行组件均为 Medium。实体 Caps、Z／空格和鼠标工具切换仍待实机复验。证据见 `.runtime/gradient-354/`。

## 0.4.353 本机候选／UXP0.3.109

按手绘草图，画布叠加使用直接显示在画布上的渐变条。色标、不透明度节点与中点分布在渐变条两侧，紧凑面板保留应用、模式切换与节点增删。独立模式继续提供双轨和取色器。

缩放和平移过程中按可用的 Photoshop 视图坐标更新长度和位置，导航期间控制柄让出指针。渐变专项、低 CPU／正常原生自测、隔离 Photoshop 文档的实际缩放矩阵、冻结资源和实际入口完整性通过。隔离填充和形状描边均通过低 CPU／正常两组预览、取消恢复与一次撤销，已关闭测试文档并核对原稿。实体 Caps、滚动期间的显示连续性和真实控制柄拖动待验。证据见 `.runtime/gradient-353/`。

## 0.4.352 本机候选／UXP0.3.109

修正渐变叠加跟随 Photoshop 视图的问题。独立或紧凑面板持有焦点时，交给 Photoshop 画布的滚轮也会刷新控制柄。拖动离开视口后松手会重新对齐，滚动期间返回的过时坐标不会覆盖新位置。

用 Photoshop 竖向滚动前后的坐标复现 544 像素错位。滚轮路由、画布外松手、坐标原生回归和冻结资源均通过，本机原入口已更新。Photoshop 保持原会话，服务、菜单、热键与 Photoshop 均为 Medium。桌面工具仍无法绑定 Photoshop，实体 Caps 与缩放、滚动的完整交互待复验。证据见 `.runtime/gradient-352/`。

## 0.4.351 本机候选／UXP0.3.109

渐变编辑器新增「独立窗口／画布叠加」可选模式，默认打开独立窗口。叠加直接操作 Photoshop 画布上的中心、方向、范围、色标与中点，紧凑面板保留双轨；切回恢复完整参数和取色器。两种模式共用草稿和预览，切换本身不提交；辅助线和空白区域继续由 Photoshop 处理。

Photoshop 24.0.1 的隔离文档核对了 200% DPI 下的实屏原点、100%／200% 画布缩放及原生渐变取样。351 实际入口的低 CPU／正常两配置中，渐变填充和形状描边均通过预览、取消恢复、确认后一次撤销；测试文档已关闭，原稿保持。渐变专项、热键和原生自测、冻结资源、原入口组件一致性通过。实际服务、菜单、热键和 Photoshop 均为 Medium。桌面操作工具两次报告同一窗口归属错误；实体 Caps、完整画布拖动、旋转及跨屏仍待验。证据 `.runtime/gradient-351/`。

## 0.4.350 本机候选／UXP0.3.109

后台菜单设置分为“常用／快捷键／高级”。常用只保留三个日常开关；渲染与兼容尺寸、输入保护诊断及旧执行器的更新地址归入高级。宽高明确仅作用于兼容面板，Caps 环绕布局由控件决定。核对调用后保留全部有效选项和原配置字段，无迁移或重置。

47 项前端测试、17 项配置持久化／旧配置兼容专项、UI 文字门禁和构建通过。浏览器当前主题的桌面与 600 像素窄窗口无横向溢出，键盘 End 导航、跨页草稿 361 保留及放弃恢复 360 通过，未写入用户配置。实际入口和 dist 已更新，冻结资源、用户配置及服务／菜单／热键／PS 的 Medium 权限一致。原生、UXP 与 349 相同，复用其已完成验收，未重启 Photoshop；实体 Caps／渐变控件仍待确认，公开版本仍为 342。证据 `.runtime/settings-350/` 及 `.runtime/todo-349/frontend-*-next*`。

## 0.4.349 本机候选／UXP0.3.109

独立渐变编辑器增加中心 X／Y 原生百分比偏移，区分径向半径缩放、角度渐变起始角度和其他类型方向。沿用草稿、实时预览、取消恢复和一次撤销链路，旧草稿只补齐新增的中心字段。最小窗口高度调整为 510 逻辑像素，保持全部控件无滚动。

本机 Photoshop 24.0.1 的低 CPU／正常两配置，渐变填充与形状描边共四组均通过中心偏移、连续预览、取消精确恢复、确认与一次撤销及草稿恢复。原稿先分层备份并正常重载插件，恢复后核对内容与配置；测试文档全部关闭，资源恢复，无活动未知请求。18 项 Python 专项、渐变描述符／插件版本模拟、原生交互与三档字号／五种类型／四种颜色通道的无滚动最小布局通过。首轮高度不足、第二轮高 DPI 边界失败记录保留，510 高度复验通过。

实际入口、dist、嵌入资源与运行组件已核验一致，服务／菜单／热键／PS 均为 Medium。桌面工具两次返回相同窗口归属错误，实体 Caps、面板拖动与实屏效果仍待用户确认，未以接口或自测代替。本轮全部 TODO 持续实施，未将尚未完成项目标为完成；公开版本仍为 342。证据 `.runtime/todo-349/`，宿主报告 `b6ad8d323187497b95ef75f61caec47d`。

## 0.4.348 本机候选／UXP0.3.108

形状工具切换在 Photoshop 确认后立即提交回执，图层状态由原有后台读取更新。点击已激活的工具时，核对目标后直接完成。文档、图层、前台、输入和未知结果保护保持。

Photoshop 24.0.1 前后各用同样的隔离夹具测试两轮。第二轮切换五种不同工具的接口中位数从 820 ms 降至 755 ms，重复点选同一工具从 468 ms 降至 139 ms。两轮不同工具合计中位数从 836 ms 降至 768 ms，最慢样本从 889 ms 增至 1286 ms。工具选择调用是新链路里的主要耗时，记录约 279–971 ms。计时口径为本地接口往返，实体点击到屏幕未量化。

另在隔离文档中对照 Photoshop 原生脚本的工具选择和读回，十次为 326–450 ms，和 UXP 第二轮的切换调用 316–384 ms 接近。两种测量均在宿主内部，不含菜单和回执时间。

本机已从原入口运行 348，实际加载 UXP 0.3.108。用户在画布实测确认首次 Caps 正常，形状切换手感明显更快。两个隔离测试文档已关闭，工作文档从最新分层备份重新打开，原文件未被覆盖。公开下载仍为 342。

## 0.4.347 本机候选／UXP0.3.107

重绘画布菜单的五枚形状图标。矩形、椭圆、三角形和多边形使用完整的深色外框和浅灰内面，直线使用同宽的斜线。轮廓比例参考 Photoshop 工具栏，使用 Caps 菜单的共享主题色。

本机已从原入口运行 347。浅灰与深色主题原生预览已核对，直接点击、松键选择和分隔取消通过原生自测，实际画布上的视觉效果待确认。

## 0.4.346 本机候选／UXP0.3.107

画布形状工具采用指南规定的 24×30 逻辑单位按钮。五枚图标参考 Photoshop 原生轮廓，并沿用项目的 9×9 网格、16 逻辑单位图标内容及主题描边。屏幕右缘为整排按钮和阴影预留空间。

本机已从原入口运行 346，Photoshop 继续使用 UXP 0.3.107。原生自测核验五项的尺寸、命中和右侧预留空间。

## 0.4.345 本机候选／UXP0.3.107

画布 Caps 菜单在创建图层组上方直接并排显示矩形、椭圆、三角形、多边形和直线图标。点击或按住 Caps 移到图标后松开，即可选择对应 Photoshop 工具。

本机原入口已运行 345，沿用实际加载的 UXP 0.3.107。原生自测覆盖五项的直接点击、松键选择、分隔取消和输入保护。

## 0.4.344 本机候选／UXP0.3.107

画布 Caps 菜单在创建图层组上方增加形状工具展开按钮。可选择 Photoshop 的矩形、椭圆、三角形、多边形和直线工具，再在画布上绘制。形状入口需要 Photoshop 实际加载 UXP 0.3.107。

独立渐变窗口始终显示更细的色标全览条。100% 和放大时占用相同位置，切换缩放时下方控件保持原位。正常和受限 CPU 的原生自测验证了缩放、色标定位、展开和五个按钮的命中。

修正插件仍上报旧版本号、导致形状入口隐藏的问题。Photoshop 24.0.1 已重启并实际加载 UXP 0.3.107，五个工具均通过隔离文档切换与读回，图层、选择和历史保持。已重新打开原 PSD，用户确认实际画布菜单出现形状入口，随后要求直接显示五项，见 345。公开下载仍为 342。

## 0.4.343 本机候选／UXP0.3.106

图层读取合并相邻的文件检查。取消、更新菜单和新命令仍在读取期间检查，颜色／蒙版批次及结果发布保留即时检查。需要正常重启 Photoshop 并确认加载 UXP 0.3.106。见[读取策略](docs/READ-STRATEGIES.md)。

本机 Photoshop 24.0.1 已完成 4／100／300 层同会话对照。300 层选中 200 个像素层时，基本能力就绪中位数 7952 → 7778 ms。选中 96 个矢量蒙版时，完整就绪中位数 14851 → 14550 ms，受限 CPU 下 16442 → 16417 ms，受限 CPU 的 P95 有回升。真实 Photoshop 接口核验取消和新命令让行，测试文档均已关闭，正式构建已从本机原入口运行。

本机已确认 Photoshop 加载 UXP 0.3.106，在非输入区域第一次按 Caps 即可打开菜单。实体按键到屏幕延迟和其他电脑仍待测。公开下载仍为 0.4.342。

## 0.4.342／UXP0.3.105

普通鼠标移动时，只有切换应用判定或记录状态确实需要才识别任务栏。键盘、鼠标和后续 Hook 分别记录峰值，保留至下一次成功上报，便于排查偶发输入延迟。滚轮继续交给目标窗口处理。

本机对照中，非 Photoshop 前台稳定窗口的鼠标移动回调本体由 1.05–1.19 微秒降至约 0.073 微秒（每批平均耗时的中位数，直接调用，正常及受限 CPU）。用户在 Photoshop 24.0.1 确认滚轮正常，从其他应用切回后首次 Caps 即可打开菜单。跨机器和高回报率鼠标待验。排查口径见[Hook 迁移与验收](docs/HOOK-COMPATIBILITY.md)。

## 0.4.341／UXP0.3.105

独立渐变编辑窗口采用 Caps 主题，无系统标题栏，最小客户区为 580×480 逻辑像素。时间轴随缩放调整刻度，全览条可查看色标位置并平移。窗口提供五种渐变样式、角度方向盘、右侧常驻取色器及右上角关闭按钮。切出原 Photoshop 工作区时窗口隐藏，关闭工作区时保留草稿并关闭编辑器。操作见[独立渐变编辑](docs/GRADIENT-EDITOR.md)。

Photoshop 在后台时暂停选层读取，输入与窗口观察延长空闲等待，切回由现有前台事件唤醒。没有后台页面连接时，完整状态刷新降为每 15 秒，切回 Photoshop 或连接后台时立即刷新。活动任务、待核对结果和输入法恢复沿用原来的处理节奏。

同机 Photoshop 关闭，后台进程合计的 30 秒整机 CPU 均值为 339 的 0.146%、340 的 0.127%、341 的 0.033%。已更新原运行入口，原生热键、菜单和内置 UXP 组件与 339 的文件一致。输入保护、菜单恢复和焦点事件唤醒专项通过。证据见 `.runtime/idle-341/`。

补测 341 时，Chrome 全程在前台，Photoshop 24.0.1 留在后台、无文档且已连接 UXP 0.3.105。30 秒内本程序合计占整机 CPU 0.046%，Photoshop 进程占 1.65%。服务、菜单、热键和 Photoshop 均为 Medium。桌面操作工具两次未能绑定 Photoshop 窗口，随后用户从 Chrome 切回 Photoshop 非输入区域，实机确认第一次按 Caps 即可打开菜单。

## 0.4.339 本机候选

渐变全览条显示全部色标在 0–100% 内的位置。独立窗口随原 Photoshop 工作区隐藏、重新显示和关闭，关闭沿用保留草稿流程。缩放预览直接采样颜色与透明度，Photoshop 关闭时暂停图层监视器的 UXP 文件读取。

原生低 CPU／正常自测核对全览色标在平移和缩放前后的坐标，以及渐变采样结果。隔离窗口通过切出隐藏、切回不抢焦点、随所属窗口最小化和关闭，关闭请求携带原草稿。本机实际入口已更新。Photoshop 保持关闭，整机 CPU 六秒均值从 338 的 0.57% 降至 339 的 0.20%。真实 Photoshop 窗口交互和滚轮手感待复测。证据见 `.runtime/gradient-339/`。

## 0.4.338 本机候选

独立渐变窗口右上角新增关闭图标，沿用关闭并保留草稿的行为。顶部文档名区域可拖动，最小客户区保持 580×480 逻辑像素。

原生低 CPU／正常测试均核对关闭图标只发出一次取消请求并携带当前草稿。200% DPI 的独立窗口核验了图标、拖动与缩放各自的命中区域。实际入口已更新，Photoshop 原会话保持。用户确认 Caps 能打开独立渐变窗口，右上角图标能正常关闭。证据见 `.runtime/gradient-338/`。

## 0.4.337 本机候选

独立渐变窗口使用 Caps 主题圆角和描边。最小客户区为 580×480 逻辑像素，保留边缘拉伸和顶部拖动。控件完整显示，窗口无滚动，时间轴仍可缩放和平移。反向、仿色和与图层对齐使用共享分段。

原生低 CPU／正常验证最小尺寸下的三档字号、RGB／CMYK／Lab／灰度、双轨选中和放大状态。200% DPI 实际窗口核验了客户区尺寸、缩放与拖动命中，顶部像素与主题描边一致。Photoshop 隔离文档在低 CPU 和正常配置下均通过径向填充、对称描边、角度读回、取消恢复和一次撤销。已更新原运行入口，原 Photoshop 会话保持。用户实机确认顶边和最小尺寸合适，并要求补上关闭图标。证据见 `.runtime/gradient-337/`。

## 0.4.335／UXP0.3.105

Caps 调整渐变后可直接进入独立窗口。入口先确认当前颜色调整，读回成功后打开同一图层和同一填充或描边。窗口在 Caps 所在屏幕工作区居中打开，默认显示全程时间轴，保留手动缩放窗口和轨道。窄窗口可滚动，取色器移到参数下方。包含 328–334 的渐变、快捷键留白和屏幕边缘定位改动。操作见[独立渐变编辑](docs/GRADIENT-EDITOR.md)。

原生低 CPU／正常自测覆盖调整后点击、一次交接和过期响应保护。隔离窗口在 200% DPI 下以可调整的边框显示并完整位于工作区。Photoshop 低 CPU／正常的渐变填充和描边事务共四组通过，原稿、会话和配置保持。334 的实体 Caps 和常驻取色器已确认，335 的实体交接与窗口手感待复验。证据见 `.runtime/gradient-335/`。

## 0.4.334 本机候选

RGB 独立渐变窗口在参数区右侧常驻 Caps 同款取色器。点击色标可直接调色，多选时从最后点击的已选色标取值并应用到已选色标。CMYK、Lab 和灰度继续使用原生通道数值。

原生低 CPU／正常自测覆盖取色器随色标切换、只改已选色标和空选禁用。Photoshop 低 CPU／正常各验证渐变填充与形状描边的色标改色、取消恢复及应用后一次撤销。隔离文档已关闭，原会话与配置保持。已更新原入口和 dist，热键及输入组件与 333 哈希一致。用户实机确认 Caps 能打开独立渐变窗口，点击色标后可用右侧取色器直接调色。证据见 `.runtime/gradient-334/`。

## 0.4.333 本机候选

右侧屏幕边缘按原生最右按钮组及阴影占用宽度定位，保留按钮排列。回放用户截图位置，200% 缩放下圆环到触发点的水平距离从 514 像素降到 336 像素。

双屏接缝回归、低 CPU／正常原生布局与命中测试通过。实际入口和 dist 已更新，Photoshop／UXP105 会话保持。用户已在右缘同位置实按确认，圆环比之前更近，距离合适。证据见 `.runtime/caps-333/`。

## 0.4.332 本机候选

恢复选层、排序栏和其他操作组相对圆环的原布局。相邻显示器 DPI 一致且工作区连续时，Caps 弹窗可跨屏，圆环仍与鼠标触发点重合。外缘空间不足时按完整布局限制位置。

按实机日志的五个 200% 缩放触发坐标回放，圆环与触发点一致。低 CPU／正常原生自测覆盖排序栏居中、选层在左、分段命中与取消。原 Photoshop／UXP105 会话保持。用户已确认双屏接缝处位置和排列均正常，并反馈右侧外缘仍偏远。证据见 `.runtime/caps-332/`。

## 0.4.331 本机候选

修正 330 实机反馈的左侧双屏接缝偏移。Caps 圆环按触发坐标贴近鼠标，按钮组在可用范围内重新排列。鼠标停在跨屏边框时，菜单使用 Photoshop 工作区所在显示器。以 330 记录的 200% 缩放坐标回放，屏内两次触发的水平偏差为 11 和 0 像素。

低 CPU／正常原生自测验证边缘按钮组、命中和分隔取消。切换时保持同一 Photoshop／UXP105 会话，沿用 330 的原生渐变与 Photoshop 事务结果。实体触发日志显示圆环与触发点一致，用户反馈按钮排列改变，332 恢复原布局。证据见 `.runtime/caps-331/`。

## 0.4.330 本机候选

独立渐变窗口改用 C++／Dear ImGui。单击轨道空白处添加节点，拖动框选。实时预览因切换应用而恢复时，窗口和草稿保留。Caps 使用触发坐标定位，左侧空间不足时将颜色／羽化面板布置到圆环右侧。

原生窗口显示与关闭、低 CPU／正常交互自测、负坐标和高 DPI 锚点回归均通过。Photoshop 低 CPU／正常各验证渐变填充、形状描边的新增色标读回、多帧预览、取消恢复、一次撤销和草稿恢复。原 UXP105 会话及配置保持。用户确认实体 Caps 能打开，双屏接缝的位置仍偏；该问题在 331 继续修正。渐变窗口鼠标实点仍待验。证据见 `.runtime/gradient-330/`。

## 0.4.329 本机候选

底部 c／v／f／w／s 的水平内边距从左右各 4 收到各 2，最小宽从 18 收到 14。高度为 20，沿用 Shortcut 字号。绘制、点击范围和分隔线使用同一宽度。

当前浅灰主题的三档字号预览、原生低 CPU／正常自测与冻结构建通过。实际入口和 dist 已切到 329，Photoshop 与 UXP105 会话保持，服务、菜单、热键与 Photoshop 均为 Medium。用户已确认 329 的 Caps 在 Photoshop 中正常唤出。证据见 `.runtime/shortcut-329/`。

## 0.4.328 本机候选

Caps 颜色面板增加独立渐变窗口。单层渐变填充及形状渐变可缩放和平移时间轴，多选色标与不透明度节点、整体移动、增删及编辑属性。窗口自动保存本机草稿，可在同一图层与原渐变上恢复编辑。实时预览以 Photoshop 宿主能力为准。操作方式见[独立渐变编辑窗口](docs/GRADIENT-EDITOR.md)。

实际入口与 dist 已更新，UXP0.3.105 已加载，服务、菜单、热键与 Photoshop 均为 Medium。PS24.0.1 低 CPU 和正常配置下，渐变填充、形状渐变描边各通过两帧读回、取消恢复、应用后一次撤销及草稿恢复。原稿从分层备份恢复，隔离文档已关闭。初次透明度量化读回失败保留，修正版按 PS 的 255 级精度核对。证据见 `.runtime/gradient-328/`。

用户已确认 328 的 Caps 在 Photoshop 中正常唤出。渐变窗口点击、缩放和画布目视待验。非 RGB 渐变新增控件、其他 PS 版本和原生预设库等范围待验证或实现。本候选尚未公开分发。

## 0.4.327

- 底部c／v／f／w／s的左右留白由各6收为各4，保留Shortcut字号、20逻辑高度与18最小宽；绘制、命中、分隔取消及tooltip同步。
- 智能对象采用颜色标签左侧的上下分段位置；单选仅上项。
- 合并323至326已验证功能：PS原生排版的矢量文字生成／独立更新，以及CMYK／Lab／灰度8／16位原生通道数值编辑。内置UXP0.3.103；原生通道确认后写入，保持模式／位深／ICC，不提供未验证的RGB／HSV转换或实时预览。
- 327原生低CPU／正常交互、当前主题三档字号与冻结内嵌资源核验通过；复用323文字对象及326颜色的真实PS事务证据，不重复写入原稿。实际入口与dist已更新，UXP103保持，无PS重启。参数／编译证据归档／稳定性专项通过。
- 独立EXE烟雾首次在就绪前退出，诊断补验同样在服务日志前退出（代码−1）；两份失败保留，未记通过。正常桌面入口已运行327，实际组件另行核验。实体颜色控件／327快捷键手感、其他PS与真实低配等未验范围保留。
- 可缩放、多选、实时写回并保存草稿的独立渐变面板，以及文本列表／缩进／级别／表格、文字对象无感写回已记录需求，本版未实现。

## 0.4.326 本机候选（未发布）

颜色面板新增CMYK／Lab／灰度原生数值编辑，支持小数、Lab负值、原生渐变节点和描边，使用本地草稿确认后写入。保持文档模式、位深、ICC及原始通道数据；不提供未验证的RGB／HSV转换、屏幕取色或实时预览。UXP为0.3.103，智能对象保持325的颜色标签左侧位置。

实际入口及dist、加载的UXP与内嵌组件已核验。PS24.0.1低CPU／正常各三模式8／16位共12组通过，8位渐变／描边另6组与一次撤销通过；原稿分层备份并正常重载恢复，最终历史、测试文档收尾、配置与资源保持。服务／菜单／热键／PS均为Medium；用户在326明确确认Caps“能正常打开”。原生低CPU／正常自测、当前主题三档字号、参数／脚本／稳定性专项及冻结门禁通过。初次脚本编译拒绝保留原未知归档，核验固定脚本与顶层编译拒绝证据后分类为未开始，原失败不改成功；默认描边初始化、灰度精确浮点断言和非活动文档历史夹具失败均保留。

实体颜色控件点击与画布目视、其他PS／真实低配、自定义ICC及16位渐变未实测；未扩跑全仓回归、未公开分发。完整范围见[原生颜色数值](docs/NATIVE-COLOR-CHANNELS.md)，证据`.runtime/color-modes-326/`。

## 0.4.325 本机候选（未发布）

按用户澄清将智能对象放在颜色标签左边、与标签顶部对齐，保持共享间距及上下分段。仅调整菜单坐标与命中断言；UXP100和文字对象执行器不变。列表草稿尚未写回时仍先写回普通文字列表，再生成矢量对象；截图中的拒绝发生在修改前。

低CPU／正常原生交互自测、UI契约、三档字号智能对象区域及冻结／内嵌资源核验通过。实际入口与dist为325，正常桌面启动后的服务、菜单、热键与PS均为Medium，配置与PS会话保持。用户在325明确确认“能打开，位置正确”，日志包含真实hold_begin／hold_pin；新位置转换按钮的PS写入未另测。未公开分发、未扩跑全仓回归；电脑控制窗口归属错误和既有离屏局部缺失未在本轮解决。证据`.runtime/menu-left-325/`。

## 0.4.324 本机候选（未发布）

智能对象操作组移到圆环左下、选择按钮下方，右边缘对齐；上“单层智能对象”、下“多层智能对象”，单选只显示上项。共用分段外框、Control字号、实际命中、分隔取消、tooltip及禁用保护保持，UXP沿用0.3.100。列表拆分与独立矢量文本工具的新需求仅加入TODO，尚未实施。

低CPU／正常原生交互自测、三档字号单／多选智能对象区域布局、原生／前端／冻结UI契约及构建通过；实际安装入口、dist及运行组件已核验。PS窗口捕获连续报告窗口归属不匹配，本轮未完成PS实点；部分离屏预览的其他既有区域仍局部缺失，GPU与软件对照均保留，不算完整菜单实屏通过。未运行全仓回归，未公开分发；323的独立EXE烟雾超时也未在本轮解决。证据`.runtime/menu-left-324/`。

首次切换后用户报告Caps无效：服务为Medium，菜单与热键子进程为Low，而PS为Medium；日志只有系统Caps状态变化，钩子回调未收到按键。正常退出后通过桌面应用启动同一324，三个进程均为Medium，用户明确确认Caps恢复，日志包含真实hold_begin／hold_pin。没有修改PS文档、热键配置或系统安全设置。首次ready／哈希核验不等于热键验收，部署规则已补充完整性级别和真实唤出验证；失败与恢复证据保留在同目录。

## 0.4.323 本机候选（未发布）

新文字智能对象恢复PS原生PDF排版，保留可编辑正文／样式和矢量显示；新对象不依赖Edge，旧浏览器排版对象沿用原渲染器。列表选项改变需先写回普通文字，再生成对象。新增服务内固定文字对象验收模式，避免外部打开JSX带来的逐次确认，不改变PS安全设置。

实际入口及dist为323／UXP100。PS24.0.1低CPU与正常各10步通过：72／300DPI生成、缩放位移副本更新、一次撤销重做、PSD保存重开及自建文档收尾。资源恢复；82项专项、最终稳定性补验及内嵌资源核对通过。独立EXE烟雾工具仍菜单注册超时，实际入口与真实接口批次通过，未将该门禁标为通过。实体输入、其他机器／PS、独立编辑器与双击接管仍未验或未实现。本候选未公开分发。详见[文字对象范围](docs/TEXT-VECTOR-OBJECTS.md)。

## 0.4.322

- Caps智能对象按钮改为完整名称：上“单层智能对象”、下“多层智能对象”，上下合并为共用圆角外框与水平分隔线；单选只显示上项。
- 智能对象按共享Control字号测量宽度，上下对齐；底部c/v/f/w/s按钮改为20逻辑高度、18最小宽、左右各6留白，并采用更小的Shortcut字号（9／10／11设计em）；绘制、hover圆角、命中、分隔线取消及共同tooltip范围同步。单层合成一个，多层各自转换，跨父组／锁定／输入限制及F5保持。
- 包含321的F稳定接管和长按持续蓝框修复；UXP沿用 **0.3.99**，本次未改执行器或F协议。

验证：PS24.0.1低CPU与正常配置各3项实际菜单窗口消息点击通过（单选、多选合并、多选各自转换），单选隐藏下项无任务；两档均补水平分隔线点击无任务、紧凑w按钮点击实际选中上层；均核对结果数量／类型与一次撤销后完整图层身份／名称／类型，原稿、配置、窗口与资源恢复。当前浅灰主题单／多选三档字号、原生完整交互自测、构建UI门禁、冻结／运行组件匹配及EXE启停／重启通过。F和未改执行器复用321／320已有验证，不重复宣称本轮重测。

限制：窗口消息及渲染不冒充实体鼠标手感；其他机器／PS／DPI仍待验。保留早期夹具与构建调用记录，无性能提速声明。详见[智能对象转换](docs/INDIVIDUAL-SMART-OBJECTS.md)。

## 0.4.321

- **修复快速选层后F不稳定与原生透传**：在PS消息线程处理选层之后识别并消费已核验非输入区的F，忙碌、目标拒绝和通知失败都不回放原生F；输入及未知区域仍让行。Ctrl+F查找、Caps+F样式保持。
- 修复F按下已经放行给Windows、松开却被全局钩子截断，导致下一次按下被判成长按重复的问题。按下／松开完整交给Windows，PS线程负责消费原生消息；保留单次手势身份、真实焦点／输入世代、重复键、Esc、租约和未知恢复保护，不排队。
- **长按持续蓝框**：视图改变后退出模态再等待手势收尾，按住时原生蓝框可以持续绘制；松开关闭并恢复原视图，短按约0.5秒后关闭边框并保留聚焦。正常健康长按取消30秒上限，失联恢复仍保留。图层面板不再误判为文字画布。
- 内置 **UXP0.3.99**。更新后保存原稿并正常重启PS，确认实际加载与已安装版本一致。

验证：最终321第四候选，PS24.0.1低CPU与正常各5项真实合成F手势及Ctrl+F；快速图层列表窗口消息紧接SendInput F两档各6次，逐次核验新图层ID、PS线程接管及实时屏幕模式不变；两档各补空层拒绝不落原生、真实Edit／caret编辑状态不误触发聚焦。长按实屏确认蓝框，核对视图、选择／历史、原稿／配置与资源恢复。同UXP99接口两档各12项、86项受影响Python、Node视图模型、原生快捷键／输入夹具、真实启动协议、构建UI门禁、冻结及实际组件核验通过。完整证据与保留失败见[聚焦所选图层](docs/LAYER-FOCUS.md)。

限制：实测是合成按键与已核验的PS窗口消息，不冒充实体键鼠；切回首键、快速多选／组鼠标序列、全部IME候选／组字、其他PS／Windows／电脑及长期可靠性仍待验。长按超过30秒由模型覆盖。未宣称性能提速；既有Caps布局未改，复用320验证。

## 0.4.320

- **F临时边框与长按聚焦**：短按聚焦后，原生边框约0.5秒自动关闭并保留视图；长按至少250ms临时聚焦，松开恢复原缩放／位置，Esc也可取消。额外内容恢复原值，图层边缘结束时明确关闭，清除319遗留常显。
- 松键、Esc和失联沿用同一原请求收尾，不排队、不另发恢复任务；保留目标／会话、输入、失败回滚和恢复未知保护。长按最多30秒，发布中断后由租约恢复。
- 修正F已被接管后被自身busy清空非输入证据而误拒绝：忙碌前封存内部资格，写前仍核对真实焦点与输入世代。**快速选层后的原生F透传及偶发拼音候选仍未修复**，不把这条修复等同于所有F问题解决。
- **Caps智能对象收窄与移位**：位于右侧新建／调整区下方；单选仅“智能对象”，多选才显示左“单层”、右“逐层”，操作组约减半宽度、实际命中同步。保留共享字号和完整tooltip、跨父组／锁定／输入限制。F5转换、Ctrl+F查找、Caps+F／固定菜单f样式保持。
- 内置 **UXP0.3.98**，更新主程序后需正常重启PS核对加载。本机已恢复最新分层备份，实际入口使用最终320构建。

验证：PS24.0.1低CPU（双逻辑处理器／Below Normal）与正常接口各12项通过，含单／多选、组、锁定、隐藏／空目标拒绝、文字层、短／长按协议、失联租约与提前松键；忙碌资格修复后的实际320真实合成F按键两档各5项及Ctrl+F通过；最终显示修正另补Extras关闭／开启及长按恢复两档各3项，核对缩放／中心、边框关闭、选择／历史、原稿／显示及资源恢复。Caps最终构建的窗口消息点击两档各3项通过（单选、多选合并、多选逐层），单选右侧隐藏命中不提交，均一次撤销精确恢复图层身份／名称／类型。30项受影响Python、UI契约、前端构建、原生热键／输入／菜单交互、两个Node专项、当前主题单／多选三档字号、冻结资源及EXE启停／重启通过。

限制：Caps点击证据为实际PS及已核验菜单窗口消息，不冒充实体鼠标手感验收；早期合成鼠标无任务及前台切换批次保留。文字编辑F负向、实体键鼠、其他PS／Windows／输入法、长期和跨机仍待验。早期资格拒绝、busy自拒绝、鼠标无任务、Extras原生联动读回失败与前台切换记录保留。无性能优化或端到端加速声明。证据与完整范围见[聚焦所选图层](docs/LAYER-FOCUS.md)、[智能对象转换](docs/INDIVIDUAL-SMART-OBJECTS.md)。

## 0.4.319

- **F聚焦所选图层，Ctrl+F保留查找**：支持单层、多选、组及锁定目标，按内容边界并集使用PS原生适合图层到屏幕，缩放限制0.01%—400%，显示PS原生图层边缘。图层内容、选择和历史保持；Caps+F及固定菜单f仍为图层样式。
- 保留首次新鲜非输入证据，提交前重新读取原生焦点和输入世代，避免本次任务的busy状态清空缓存后自我误拒绝；输入／外部前台／忙碌／目标变化继续拒绝，不排队。
- 内置 **UXP0.3.97**，需要保存原稿并正常重启PS，核对实际加载。菜单树只定位命令，原生勾选用实时uiInfo核验，避免缓存导致重复F反向开关或恢复误判。
- **已知问题**：用户反馈F后偶发拼音候选，重新点击激活PS窗口后恢复，尚未修复。发布后用户进一步确认：快速点击图层后立即按F，还可能直接触发PS原生F功能，且未必出现候选框；该透传问题未修复。用户要求的描边自动消失尚未纳入本版；当前可在PS“视图→显示→图层边缘”手动关闭。按用户要求先发布当前已验证聚焦版本，再进行后续专项。

验证：PS24.0.1实际319／UXP97，低CPU与正常配置隔离接口各8项通过（单层、连续、多选、组、锁定组、隐藏／空目标拒绝、文字层），核对选择、历史、原稿、显示状态及资源恢复。低CPU完整真实合成F／Ctrl+F批次通过；正常中止批次有单层及连续F分项通过，外部前台变化后停止，不将整批改为通过。实屏确认原生边界。原生热键、视图模型、59项受影响Python、冻结核验与EXE启停／重启通过。

尚未覆盖：文字编辑F实机负向、多选F实体键盘、其他PS／输入法／Windows、长期／冷启动及跨机；用户候选框现象保留待修复。没有性能优化或端到端加速声明。使用与完整边界见[聚焦所选图层](docs/LAYER-FOCUS.md)。

## 0.4.318

- 图层查找统一改为 **Ctrl+F**，包括菜单内；裸 F／Shift+F 保留 PS 原行为，Caps+F 图层样式保持。
- **置顶／置底／上移／下移**合并为一排四段胶囊，绘制、实际命中、分隔线取消和 tooltip 同步。
- 修复原生文字编辑未结束时写回遇到 `host is in a modal state`：明确写回／拆分／生成前，使用 PS 官方 `endModalToolState(true)` 确认同一文字目标的原生编辑，然后进入文本事务。原生内容或样式与预览不同则拒绝旧草稿，提示重新读取；退出结果未知仍保护，不重发，不取消用户文字。
- 包含317候选的画布中文编辑恢复、自有查找菜单返回及 UXP 工具观察乱序修正；内置 **UXP0.3.96**。保存原稿并正常重启 PS，确认实际加载96；只更新 EXE 不足以加载本次文字修复。
- 包含312候选的非PS前台钩子范围优化：同机既有311→312低CPU非PS鼠标回调中位0.049→0.002ms（N=2000，-95.9%），按键0.055→0.006ms（N=400，-89.1%）；正常分别0.050→0.002ms、0.056→0.006ms。完整P95／最大、变化及退化样本见 [Hook迁移与验收](docs/HOOK-COMPATIBILITY.md)。这是回调耗时，非318重测、实体按键或冷启动／闲置延迟。

验证：PS24.0.1／UXP95项目合成按键中，低CPU和正常配置连续Ctrl+F重开各3/3，裸F放行、实际文字输入保护及退出恢复有有效样本。最终318／UXP96的隔离PS文字文档经已核验窗口消息进入原生编辑（Edit／caret实证）、PS内部焦点交接后，两配置均通过读取、写回和一次撤销；低CPU另通过真实Caps文本面板请求链路。窗口消息、接口与面板会话测试不等于实体键鼠；未确认进入、前台变化、输入保护拒绝和字符夹具失败均保留。2026-11-08发布后，用户实测反馈“可以写回”，原截图中的文字编辑→文本工具写回场景已确认通过，拆分／矢量入口本轮只有专项模型覆盖，不冒称全面实机通过。

原生输入／ImGui自测、既有67项与文字修复50项受影响检查、前端构建、三档当前主题预览、最终冻结组件核对与系统临时目录EXE启停／重启通过。项目目录内两次冻结启动未就绪及保留日志的诊断失败未改为通过；同一EXE改用系统临时目录后完整通过。PS实屏确认四段布局；实体鼠标点击矩阵、其他机器／输入法／PS／Windows、冷启动／闲置仍待验。最新原稿7层与文字从分层备份恢复，隔离文档已关闭，资源恢复。

已知限制：本机 Listary 双Ctrl全局行为会抢占快速重复 Ctrl+F；临时正常退出后才完成连续重开，之后已恢复Listary，未修改配置，不标兼容通过。单F线程内消费只是未启用的隔离原型。待移动对象／上下粘贴、后台UI精简、F聚焦选层按用户要求只记TODO。构建仍含未完成的既有文字实验，不作为稳定功能承诺。

### 既有钩子回调速度对照（毫秒）

基线0.4.311→候选0.4.312；同一电脑／PS24.0.1／输入序列，低CPU为双逻辑处理器，正常配置另测。318包含该路径，未把旧样本冒充318新测。以下分别列中位／P95／最大（ms）；括号内为各指标的绝对变化ms和百分比。

| 配置／前台／输入 | 每版N | 中位：前→后（变化） | P95：前→后（变化） | 最大：前→后（变化） |
| --- | --- | --- | --- | --- |
| 低CPU／非PS／鼠标 | 2000 | 0.049→0.002（-0.047，-95.9%） | 0.075→0.020（-0.055，-73.3%） | 0.432→0.221（-0.211，-48.8%） |
| 低CPU／非PS／按键 | 400 | 0.055→0.006（-0.049，-89.1%） | 0.089→0.013（-0.076，-85.4%） | 0.185→0.104（-0.081，-43.8%） |
| 低CPU／PS／鼠标 | 2001 | 0.016→0.015（-0.001，-6.2%） | 0.026→0.024（-0.002，-7.7%） | 0.306→0.233（-0.073，-23.9%） |
| 低CPU／PS／按键 | 400 | 0.043→0.043（+0.000，+0.0%） | 0.099→0.133（+0.034，+34.3%） | 0.507→0.353（-0.154，-30.4%） |
| 正常／非PS／鼠标 | 2000 | 0.050→0.002（-0.048，-96.0%） | 0.075→0.019（-0.056，-74.7%） | 0.370→0.413（+0.043，+11.6%） |
| 正常／非PS／按键 | 400 | 0.056→0.006（-0.050，-89.3%） | 0.087→0.015（-0.072，-82.8%） | 0.179→0.215（+0.036，+20.1%） |
| 正常／PS／鼠标 | 2000 | 0.016→0.015（-0.001，-6.2%） | 0.025→0.024（-0.001，-4.0%） | 0.290→0.763（+0.473，+163.1%） |
| 正常／PS／按键 | 400 | 0.043→0.042（-0.001，-2.3%） | 0.176→0.131（-0.045，-25.6%） | 0.808→0.289（-0.519，-64.2%） |

低CPU PS鼠标2001样本沿用原批次附加标记，原始样本和CPU增量保留在[完整技术对照](https://github.com/mianxiu/151500px-menu/blob/v0.4.318/docs/HOOK-COMPATIBILITY.md)。低CPU PS按键P95及正常PS鼠标最大值上升均如实保留，不能确定为稳定变化。这里只是钩子回调处理耗时；没有实体按键到屏幕、首帧、冷启动或闲置首触发的同口径加速证据，也没有减少PS读取次数或返回量的声明。

## 0.4.311

**同步焦点策略取代异步租约。** PS UI 线程在 `WM_SETFOCUS` 内同步解除已验证非输入根窗口／画布 `PSViewC` 的 IME 关联；焦点转到 `Edit`、面板、未知窗口或浮动对话框时同步恢复。删除策略模式下的鼠标按下、`Enter`／`F2` 恢复及 1.5 秒租约续约；手动切换输入语言后按当前焦点重新套用；失去前台、返回、自有菜单往返、PS 自行替换关联和服务退出均按原保护恢复。焦点策略在 UXP／工具证据就绪前即可开启。内置 UXP 升到 **0.3.92**，列表排版门槛同步到 0.3.92；打包门禁补上 `InputService.dll`。

问题 A 回归：自建临时文档中按住 Z（13 次 keydown，含多轮重复）、向已核验的 PS 画布投递点击、继续 Z 重复后释放，全部 Z 以 `0x5A` 送达、无 IME 组字。合成按住／释放未能让 PS 的临时缩放工具自动回落（与本策略无关的合成输入限制），测试后已用一次显式工具恢复。问题 B：冷启动 PS 主窗口出现后约 0.47 秒策略已保护；F／Caps 钩子在启动早期均已收到，F 因 PS 首页无文档被拒，Caps 因鼠标在 PS 窗口外被拒；打开文档并把鼠标移入 PS 后 F 与 Caps 均正常打开菜单。未发现需要修改 HotkeyHost 的输入证据缺口。

验证：原生自测正常与双逻辑处理器／Below Normal 各 1 轮通过；受影响后台 125 项、输入／诊断 146 项通过；最终 EXE 构建、内嵌四组件与 UXP 0.3.92 逐字节核对、冻结 smoke 通过。真实 PS 24.0.1／中文布局：画布文字 ESC 与 Ctrl+Enter 各 3 次退出后立即 M 均为选框且重新进入 A 组字（6/6）；新建文档对话框内 A 组字且未禁用该对话框画布，关闭后 M 为选框；自有占位应用切换返回后 M 生效；连续 20 次退出＋M 低 CPU 20/20、正常 20/20 通过。冷启动策略启用无 0.4.310 同口径基线，不声明启动加速；策略事件到 M 的合成样本中位数为低 CPU 184.1 ms、正常 182.3 ms，不是实体按键到屏幕延迟。

未验证：文字工具点击画布进入编辑的专项自动化未能完成（投递点击不进入 PS 文字编辑；真实点击目标受前台／光标裁剪影响），该焦点转移与已通过的 6/6 Edit 恢复路径相同；实体键盘、其他输入法、其他 PS／Windows、故障机 PS25.5.1 及其他电脑仍未验收。真实 PS 测试期间一次桌面点击在前台竞态下使 WeChat 成为前台；随后改为只向已核验的 PS 窗口投递点击并完成其余场景，未再向其他应用发送键鼠。

**已知问题（2026-11-07 补记）**：

- 文字工具**点击画布**进入编辑后无法输入中文。临时办法：选中文字图层按 Enter 进入编辑，或退出本服务后再编辑。
- 部分电脑上其他程序处于前台时出现鼠标／输入卡顿、CPU 偏高。原因已定位为全局钩子的前台范围判断开销，修复在 0.4.312 进行中；0.4.312 候选在真实 PS 门禁 A 未通过（UXP 模态事件不随画布文字编辑触发），不能视为本版已修复。

## 0.4.310

**跨机测试版本。** 项目正式更名为 **151500px-menu**：GitHub 仓库／远程地址、软件显示名、EXE、统一安装包、内置 UXP 包、更新源和文档同步调整；旧配置目录、插件内部身份和 `PhotoshopMenu` 兼容入口保留。内置 UXP 0.3.91。更新／安装／语言／数据路径专项33项、插件管理25项、打包4项、UI契约5项、前端46项、原生输入保护及冻结启动／退出／重启通过；0.4.310已构建、打包并切换实际新名称入口，四个内嵌原生组件与 `native/` 逐字节一致，旧配置保留，PS正常重启并从分层备份恢复1份文档。Windows因目录占用拒绝物理更名，`G:/Github/151500px-menu`为指向原目录的兼容入口，实际迁移仍待释放占用；不影响本版运行。

本版包含 0.4.307–0.4.309 的本机候选改动：

- **0.4.307 钩子加固**：全局键盘钩子回调内不再跨进程等待，快捷键资格收敛为“PS 工作区前台”，进程身份按 PID＋镜像＋创建时间核验，删除每秒全系统进程枚举；配置解析失败保留上一版，Caps 采样16→250 ms，健康日志1→2 s。注入按键矩阵通过；实体按键、PS 22–27／Win10 1809／远程与受管电脑未验。没有完整的实体按键到屏幕前后对照，不声明整体性能提升。
- **0.4.308／0.4.309 TSF 输入服务**：已实现并验证 `InputService.dll`、注册／卸载与提权回执，但实测 PS 启动时不会自动加载已启用的 TIP，已启用的 `tiptsf` 同样不加载，结论为本机 TSF 自动加载方案不可行。0.4.308 的“已注册就不再注入”曾关闭唯一可用通道；0.4.309 已恢复进程内注入并让 TIP 侧让位。已注册 HKLM 项保持惰性、枚举不到、不加载；后台只保留“卸载（管理员）”。实际非输入状态核验 `confirmed_disables=1`、`ime_open=0`、`tsf_disabled=true`、布局 `0x08040804`、焦点 `PSViewC`。实体 A／拼音候选、其他 PS／输入法、故障机 PS25.5.1 仍未验。
- **未完成的文字实验代码**：本构建包含列表排版／矢量对象渲染等未完成实验代码，相关入口状态以 TODO 为准，不作为本版稳定功能承诺。

**从旧名版本迁移**：0.4.306 等旧名版本内置旧仓库地址和严格下载校验，不能依赖应用内自动更新跨过更名；请手动下载本版安装包完成第一次迁移。普通旧安装会继续使用原 `PhotoshopMenu` 数据目录；新安装默认使用 `151500px-menu` 数据目录；使用过自定义目录的用户继续传入原 `--data-dir`。步骤见 docs/UPDATES.md。

**验证边界**：本版仅完成本机构建、冻结核验、隔离启动／退出／重启及重命名专项；其他电脑、实体按键、其他 PS／Windows 版本、故障机 PS25.5.1、远程／受管电脑和长时间使用仍未验证。发布不等于实机验收通过。

## 0.4.306

修复“原工具观察属于旧会话”使新PS永久无法读取工具状态的阻塞。严格确认原只读请求、旧会话／请求早于当前PS、当前PS身份及存活、完整进程清单无其他PS后，完整归档原始字节并核验，再释放旧读取槽位，使用新身份独立读取。历史未知不改成功／恢复，不重发旧请求；归档、宿主或文件核验失败继续保护。写入、原生IME及旧布局恢复记录不清除，后台区分当前IME待核对与历史布局未知。

138项受限CPU专项和46项受影响补验、7项前端专项通过；覆盖旧槽位到新读取、旧生产者未退出、其他PS／PID复用、归档失败／损坏及非只读原请求保护，并核验真实Win32进程枚举。原生及UXP0.3.91不变，未纳入文字实验。该阻塞与故障机305截图对应；故障机实体F及IME禁用／恢复仍待更新后验收，不将本机夹具、构建或发布等同于PS25实机修复通过。

## 0.4.305

修复UIA初始化失败后缺少定时重连，以及已有画布安全识别分支未读取工具状态的缺口。仅在新鲜画布点击、正确窗口及有效非编辑工具证据下允许恢复，硬性失效会清除旧点击意图；不放开文字／数值／未知输入保护。工具观察新增旧会话、未确认请求、宿主工具接口失败、字段不兼容、状态失鲜等分类，可信失败在释放对应读取槽位前保存脱敏证据；原未知不重发、不清除。后台及统一报告显示具体分类，无独立采集脚本。

51项受限CPU输入／工具／诊断专项、7项前端专项通过。原生与UXP0.3.91不变，未纳入文字实验。PS25.5.1的304报告已确认激活放行、6次F均到达后被输入保护拒绝，工具读取为RuntimeError；本次修复已确认代码缺口并补齐失败原因，故障机具体工具失败原因及实体F恢复仍待核验，不将此版本宣称为已修复全部PS25输入故障，也不声明性能提升。

## 0.4.304

后台运行状态新增“Hook与输入保护”：区分热键进程、健康上报及过期、配置确认、最近菜单键／F、焦点识别、工具和IME核验状态。统一诊断合并按键判断及各采集阶段的保护状态；单项检测失败仍可导出已有证据，不读取正文、不提交PS操作、不放开输入或清空未知记录。操作见docs/DIAGNOSTICS.md。

102项受影响专项（含受限CPU）、7项前端专项与构建门禁、冻结54模块／24项资源、隔离EXE启动／正常退出／重启通过；实际后台显示和综合报告下载已核验。原生及UXP0.3.91保持，未纳入工作区文字实验。此次更新检测工具，不声明修复F：PS25.5.1故障机已确认303／UXP0.3.91连接，但F仍无效；该机新报告仍待采集。无实体按键或速度提升验收。

## 0.4.303

修复输入状态观察不必要的进程内存读取权限。旧布局请求仅在原PS进程已确认退出、原记录完整归档核验后，允许不同PS会话独立建立IME保护；原未知及活动槽保留，不重发、不标恢复。F读取失败后等待原核对通道；本地JSON／任务历史的原子发布允许Windows短暂占用的有界重试，任务历史flush／fsync保留。

151项受限CPU输入专项、34项后续专项、最终构建／冻结／隔离启动及正常退出重启、实际入口与组件核验通过。PS24.0.1／UXP91接口禁用与离开PS恢复已观察，自建文档及工具收尾通过；交互工具绑定失败，实体按键未测。PS25.5.1故障机及其UXP未加载原因仍待确认，不声明全故障修复或性能提升。基于正式302源码，未纳入未提交文字实验；无原生或UXP组件变更。


## 0.4.302

- 将单独F的查找拦截与IME临时禁用／恢复分开，普通工具字母不再反复使F的非输入判断失效；迟到查找请求只关闭自身菜单回合。
- 修复画布文字编辑退出后的首键交接：处理PS线程的真实排队输入，接收编辑结束通知，在当前窗口／焦点／输入代次内核验原始首键。连续按键不再被“普通字母尚未全部松开”或旧明确拒绝冷却阻挡；不补发字母，不更换中文输入法或键盘布局。
- 保留文字、重命名、数值、搜索、未知状态与外部应用保护，以及未知请求不重发。内置UXP0.3.91和新版原生输入组件；从旧正式版升级前保存文档并正常退出PS，更新后重新启动，不能只重启后台。
- 2026-11-04用户确认退出画布文字后立即快速按A／V／F，“第一轮和连续按键都正常”。196项低CPU专项、原生两配置、构建和隔离启动／退出检查通过；其他PS／输入法、原故障硬件、全部输入区域和长期使用仍待独立验证，没有可比实体速度基线，不声明性能提升。
- 正式包从已提交源码构建，不包含本地未提交的文字列表／排版实验。矢量文字对象仍未完成可用性验收，不作为本次稳定功能。在线版本检查期间正常退出可能等待网络工作完成，此限制尚未修复。

## 0.4.287

- 新增“生成矢量文字对象”：嵌入式PDF负责矢量显示，图层XMP保存可编辑正文、样式及列表源；保存PSD、改名、复制后可通过Caps“文字源”继续编辑。独立画布、字体／段落编辑控件与双击接管仍未完成。
- 更新前核对源和实际矢量校验；所选对象通过独立副本更新，不覆盖其他实例。核验完整画布裁剪、位置、变换、标签及一次撤销，沿用未知保护与匹配执行退出凭据，不重发。
- 当前仅RGB8水平普通源，缺失字体、不支持布局、蒙版／效果／剪贴及不正常混合／透明度拒绝。原生导出的PDF不携带图层文字源，完整保存请用PSD；内容预览仍不是PS准确排版，列表悬挂缩进未修。
- 实际287／UXP82、正式低CPU／正常接口与安装入口菜单链路通过，原稿备份恢复及配置／资源保持。生成约5–6秒、更新约7秒为功能性单样本，不是性能提升；完整范围见docs/TEXT-VECTOR-OBJECTS.md，实体键鼠、其他PS与全字体未验。

## 0.4.286

- 修复文本写回前的菜单焦点交接：不再同步等待菜单窗口消息返回，避免`text.replace`直接报1460／SendMessageTimeout。只投递一次有会话与有效期的请求，确认实际PS前台后继续，沿用目标、输入和写前校验。
- 关闭菜单、切换会话／窗口、进入其他应用及请求过期均拒绝执行；迟到请求不重新激活PS，不自动重发文字修改。Windows确实未允许交接时显示明确的“本次未执行”提示。
- 沿用UXP0.3.81，只需更新主程序，不重启PS。专项复现旧同步异常，验证延迟交接与取消／失效；冻结启动、必要原生显示／焦点保护及实际菜单低CPU写回／一次撤销通过。正常配置因Windows未允许激活PS而在写入前停止，未计通过；实体键鼠和其他PS未验，没有性能提升声明。

## 0.4.285

- 列表选项随原生文字图层保存在PSD中。确认写回并保存后，重新打开文本工具恢复项目符号、编号样式与起始值；改名、同文档／跨文档复制保留选项，以PS最新正文为准，不用旧缓存覆盖文字。
- “将结果继续编辑”保留列表草稿选项；“移除列表”清除自有标记，保留其他插件元数据。文字与选项同一事务，单独改选项也可一次撤销；写后核对文字／样式／XMP，保留失鲜、失败恢复与未知保护。
- 内置UXP0.3.81，需正常重启PS实际加载；旧执行端在修改前拒绝。实际285／UXP81、冻结资源及原生组件一致，正常退出、最新分层副本备份／内容恢复、配置与历史未知核验通过。
- 688项回归、原生输入／焦点／取消／生产SHOWWINDOW与列表恢复专项、冻结启动／重启通过。PS24低CPU72DPI点文字／正常300DPI段落文字两组完整保存重开、复制、最新正文、仅选项像素与一次撤销通过；最终EXE生产读取也通过。失败取样和报告占用记录保留，无未知写入重发。
- 仍是原生文字层：未接管双击，未实现智能对象外壳或字体／行距准确预览；其他PS、原故障硬件、实体键鼠／PS实屏待验，不声明性能提升。[用法与完整边界](docs/TEXT-LIST-OBJECTS.md)。

## 0.4.284

- 修复修饰键缓存残留导致Caps被当成Alt／Ctrl／Shift组合、按键已收到却不打开菜单的问题。非修饰键按下前核对未被插件占用的Shift／Ctrl／Alt实际状态，空闲维护同步；当前修饰键事件不使用尚未更新的异步状态，保留左右键和按下／松开配对、被插件消费的修饰键及Win右键映射。
- 修饰键仍按住时不重挂钩子，减少持有按键时丢失状态的机会；不注入修正按键，不关闭输入／焦点／对话框／忙碌保护。原始Caps日志可见PS范围有效、非输入，却有残留Alt并没有匹配动作；无法仅凭日志确定最初松键丢失的来源。
- 原生专项覆盖六个左右Shift／Ctrl／Alt的漏松键、真实按住、左右组合、消费配对及系统采样，10,000组原有Caps／Tab与30次钩子重建通过；683项低CPU回归、冻结启动／重启及实际284／UXP80资源一致。用户确认最终284可正常打开Caps，匹配按键日志核验通过；PS会话／配置／旧未知保持，未重启PS。Windows交互工具初始化失败，未发送自动键鼠，不把自动实屏矩阵或其他硬件计为通过。本次为功能恢复，无速度提升声明。

## 0.4.283

- 列表页支持当前行／选中行增减缩进、Tab／Shift+Tab与最多六级层次。项目符号可随层级变化或选择圆点、圆圈、方块、短横、勾号、自定义单个符号；编号支持数字、括号、大小写字母／罗马数字、分级和混合层级，起始编号可调，下级重新计数，空行保留。
- 自动预览后“写回预览结果”，沿用原有文字样式映射和一次撤销。为兼容旧版PS，使用普通文字前缀与每级四空格；不设置PS原生列表、悬挂缩进或回车续号，原段落设置保持。已有标记可替换或移除，重复格式化不叠加。
- 长文本缩进使用输入控件原有撤销机制，扩大有界撤销字符容量并记录第三方源码补丁；显式重新读取／继续编辑使用新缓冲身份，避免旧输入状态覆盖正文。快捷键仅拦截实际Tab键，粘贴中的Tab按原文保留。
- 683项回归及原生输入／选区／撤销／焦点／取消／生产SHOWWINDOW矩阵、当前主题三档字号、冻结启动／重启通过。PS24.0.1低CPU／正常各四组分级编号、混合编号、自定义符号和移除列表写回／一次撤销通过；正常配置另补齐282的四类草稿写回／独立拆分。原稿、配置、资源、PS会话和旧未知保持。最终补充缩进粘贴、Shift+Tab焦点和列表预览续行悬挂对齐均通过；实际最终283组件／资源匹配并可读取PS文字。12组修改检查来自相同Python／UXP代码的前一原生候选，最终原生补丁后追加修改核验因Windows前台激活拒绝而未提交，不计为通过。其他PS、实体键鼠／实屏与原故障电脑未测，不声明性能提升。

## 0.4.282

- 文本写回与拆分独立：拆分页可直接“写回当前文字”并保留原图层，不受分组／正则错误阻塞；“拆成多个图层”仅接受当前有效拆分计划。处理页已有有效结果时明确标为“写回预览结果”；未计算成功的处理不默认为已应用。
- 按行分组默认留空，随当前草稿的实际换行自动更新；手填分组优先、清空恢复自动，最多64组。没有真实换行的原文默认逐行排列，多行原文默认保留位置，仍可手动选择。操作阶段、草稿／结果及原层去向在面板中明确区分。
- 680项回归、最终原生按钮激活／待处理输入／焦点／取消／生产SHOWWINDOW完整矩阵、当前主题三档字号离屏布局及冻结启动／重启通过；实际入口282／UXP80，PS未重启。PS24低CPU四类写回／独立拆分及一次撤销通过，正常配置尚待真实PS焦点核验，未计为通过。原稿、配置、历史未知保持，无活动pending。本次是操作逻辑调整，没有新的速度提升声明。
- 保留真实目标、菜单会话、版本与busy保护；非法分组不再禁止草稿写回，但空正文／失鲜／忙碌／输入／未知结果仍拒绝。Windows激活拒绝、菜单失鲜、一次焦点交回超时及夹具预期错误记录保留，不伪装交付。原故障电脑、其他PS和实体键鼠／PS实屏待验。

## 0.4.281

- 文本自动预览复用独立计算进程，避免每次编辑启动EXE；保留2秒超时、单个在途、身份／草稿／目标与未知保护。预览期间正文仍可点击／输入中文；无效正则或分组原因直接显示，拆分区显示实际行数，软折行不算新行。
- 独立冻结计算阶段的编辑热态对照（每版n=6，中位／P95／最大ms）：低CPU 1010.067／1021.981／1021.981→4.888／5.846／5.846，中位−1005.179ms（−99.52%）；正常983.860／997.798／997.798→4.265／4.846／4.846，中位−979.595ms（−99.57%）。完整冷／闲置／热态及拆分／正则速度、各统计的绝对／百分比变化见[完整测量](docs/TEXT-PREVIEW-PERFORMANCE.md)。本地计算PS读取0→0、返回0→0字节；不是实体按键到屏幕提升率，180ms停顿触发保持。
- 677项回归、冻结启动／重启、原生输入／焦点／取消／SHOWWINDOW及预览中点击编辑矩阵、当前主题三档字号离屏检查通过。PS24低CPU3项／正常2项预览零写入、确认单历史／一次撤销通过，真实面板低CPU／正常各1组读取／正则预览通过。正常编辑夹具的位置变化和历史容量断言失败均保留、不计通过，实体输入／PS实屏及原故障电脑待验。
- 沿用UXP0.3.80，已加载80时本次不必重启PS；实际入口已切到281，配置、PS会话、原稿及旧未知保持。

## 0.4.280

- 修正文本拆分“无法核对文字基线”：接受明确的点／像素单位，按文档DPI比较物理偏移；保留零、正负及混合样式的原基线，不把未知单位猜成零。读回的等价基线仅容许0.0001像素换算误差，其他样式与原字形／位置校验保持；失败仍核验回滚。
- 内置执行端更新UXP0.3.80，需正常重启PS实际加载；旧执行端在拆分发布前拒绝，只更新后台不够。
- 676项回归、点单位故障模型／双向单位读回／无效单位与基线篡改拒绝、冻结启动／重启通过。PS24低CPU／正常共8组覆盖混合基线、零／正负偏移、72／300DPI、折行与居中，像素与预期一致、单历史及一次撤销恢复；本机原始读回为像素单位，点单位读回分支为模型验证。原截图电脑、其他PS版本和实体键鼠／实屏未实测，不声明全版本解决或性能提升。

## 0.4.279

- 颜色标签固定每行4项：12项由两行六列改为三行四列，基础8项仍为两行。保持单格、颜色顺序和色板顶部锚点，缩窄色板以避让右侧按钮；新增一行时底部字母栏及信息区同步下移。
- 沿用UXP0.3.79；已加载79时只更新主程序即可。675项回归、原生三行命中／间距／锚点／取消与生产SHOWWINDOW矩阵、冻结启动／重启通过，实际入口已更新。部分GPU／CPU离屏图有局部缺图，窗口工具绑定拒绝，未标为视觉或PS实屏验收通过；不声明性能提升。

## 0.4.278

- 修正新增图层标签的显示／执行判断不一致：统一使用同一UXP宿主版本，执行端通过原有心跳报告能力。只有PS25.2+、实际加载UXP0.3.79并明确支持时显示12项；旧PS、旧执行端或能力未确认时保持8项，后台写前同步拒绝不支持的新增颜色。
- 需正常重启PS加载UXP0.3.79；只更新主程序不够。原生主题色表、标签顺序、目标校验、父组继承及一次撤销保护保持。
- 675项回归、宿主版本存在但DOM版本缺失的故障复现、现代四色模型和原生输入／焦点／取消／可见性矩阵、冻结启动／重启通过。PS24低CPU／正常共16次基础标签写入／一次撤销、8次新增颜色写前拒绝通过；现代PS和原截图电脑、实体键鼠／实屏尚未实测，不声明全版本修好或性能提升。

## 0.4.277

- 文本工具的编辑、查找替换、整理、拆分和列表均在修改后自动更新预览，移除“计算预览”按钮；旧结果立即失效，确认后才写入PS。
- 新增列表页：项目符号、从1编号、移除列表标记；按真实非空行处理，保留空行和缩进，转换不重复叠加。列表为文字前缀，不是PS自动编号段落，不生成多级列表。
- 沿用UXP0.3.78，从276升级无需为功能重启PS。674项回归、原生矩阵、三档字号与冻结启动／重启通过；PS24低CPU／正常共6组列表写回及一次撤销通过。实体输入／PS实屏及其他PS版本仍待验；没有性能提升声明。

## 0.4.276

- 针对“无法读取独立文字字形”修正测量副本：保持可见且完全透明，结束时恢复并读回原透明度／可见性；支持明确的像素／点单位，错误附阶段、单位和DPI。
- 逐行排列不再使用空格副本强制比较原字形宽高；保留位置继续严格核验，失败时提示可改用逐行排列。目标、样式、顺序、一次撤销与未知结果保护保持。
- 内置UXP更新0.3.78，需要正常重启PS加载；旧执行端在提交修改前拒绝拆分，不能只更新后台。
- 672项回归、冻结包和PS24.0.1低CPU／正常8组接口像素／撤销对照通过。另一台故障电脑、其他PS版本与实体输入／实屏仍待验；首轮本机进程退出及模型边界复现单独保留在TODO，不声明全版本解决或提速。

## 0.4.275

- 查找替换在修改原文、查找、替换或选项后自动更新匹配和输出预览。匹配区使用当前PS主题强调色，继续保留原文编辑、自动折行和明确确认写回。
- 使用同一Python3.11正则计算匹配与替换，支持分组引用和内联标志；不是执行任意Python代码的接口。旧结果不能写回，非法正则／引用及计算超时显示错误。
- 671项回归、原生矩阵、三档字号／四主题、冻结计算／超时与最终启动／重启通过。PS24低CPU菜单一次字面替换／撤销通过，低CPU和正常配置的只读文字／正则预览检查通过；正常CPU宿主写回、焦点转交、实体输入及实屏仍待验。
- 主程序更新至275，内置UXP仍为0.3.76，从274升级无需重启PS。没有可比性能基线，不声明提速；完整验收异常与原稿Nudge历史观察保留在TODO及诊断中。

## 0.4.274

- 按实际能力移除无法静默预览的宿主入口：PS24.0.1及无getPixels的版本不显示预览图标，搜索／类型筛选／定位保留。支持直接像素读取的版本仅给普通图层提供预览，组／单独调整层不显示按钮。
- 删除临时文档生成路径和PNG导出回退；后台及UXP拒绝旧缩略图命令，不以错误／超时／旧心跳重新启用。已有直接读取与同次搜索缓存保留。
- 本机COM曾静默导出PNG，但显式图层ID没有导出指定目标，且UXP内未确认PNG完成；因此未将该方案标为可用。失败原始记录保持未知，不重发、不改成功；技术资料保留。
- UXP升级0.3.76，需要正常重启PS才能加载。原稿备份／恢复与实际入口状态分别核验；不声明性能提升。

## 0.4.273

- 修复缩略图已经生成、却一直不显示图片：桌面服务漏转发menu.tools.preview.result，现在成功像素、空内容和错误均送达原生菜单，并保留原会话／请求身份校验。
- 匹配的预览结果返回且宿主实际空闲后，解除本次遗留运行反馈；未知／仍忙、旧会话不解除保护。
- 旧PS仍通过临时副本文档生成缩略图，可能短暂切换画布；副本关闭后在查找内显示图层图片，原稿保持。UXP0.3.75未变，本次无需重启PS。
- 不声明性能提升；实屏、实体点击与现代PS接口验收分别记录。

## 0.4.272

- 按用户明确范围，仅去掉F查找输入框外圈的蓝色焦点边框；恢复类型筛选原有蓝色选中底色，移除271新增的筛选下划线。
- 仅保留共享输入控件的中性焦点样式，分段控件恢复原实现。键盘导航、输入焦点及中文输入路径保留；UXP仍为0.3.75，从271更新无需重启PS。
- 667项回归、原生独立复测及冻结启动／重启通过，实际272／UXP75组件已核验；PS低CPU只读搜索／筛选通过，正常组后半段被面板会话保护拒绝，未计通过。首轮原生自测退出1且stdout缺失，记录保留。PS实屏与实体输入尚未验收，无性能提升声明。

## 0.4.271

- F查找去掉输入框常驻蓝色焦点圈及类型筛选的蓝色选中底色，改用主题中性色；当前类型用细下划线标识，悬停反馈保留。
- 复用共享控件，不关闭键盘导航、中文输入、筛选、命中或取消保护。UXP仍为0.3.75，原生IME组件未改变；从270更新无需重启PS。
- 667项低CPU回归、原生交互、冻结启动／重启及6张主题／字号渲染通过；实际271／UXP75已切换，PS24低CPU／正常只读查找、窗口内容／边界、原稿历史与资源恢复通过。实际PS实屏和实体输入仍待验，不以渲染示例代替。无性能提升声明。

## 0.4.270

- 修复在已确认的PS非输入区域手动切中文后，临时保护持续让行至下一轮编辑的问题。保留所选输入法／键盘布局，输入、未知、暂停和离开PS时继续恢复。
- 原生保护核对真实IMM关联、TSF禁用值和当前COM上下文身份；输入法重置或更换上下文后恢复旧租约并重新核验。IMM解绑导致暂时没有TSF焦点时，仍保留原TSF禁用值，不退回只有IMM的保护。状态查询只读。
- 原生应答上限从200ms改为1000ms，收到即返回，无固定等待；新增错误码诊断。首条未确认请求完整保留未知，依既有全局授权保存分层备份、正常退出原PS并确认进程退出后释放活动槽位，不重发或假报成功。
- 实际270／UXP75和PS内DLL与最终构建一致。666项回归、27项输入专项、原生菜单及IMM／TSF低CPU／正常夹具、冻结启动／重启通过；PS24.0.1低CPU保护→恢复→自动重新保护及查找框恢复、中文布局不变通过，原稿／配置／资源保持。
- 普通CPU的PS后半段因真实焦点切离暂停；实体切中文后的A键／拼音候选仍未验，Computer Use窗口归属校验失败而未发送按键。保留快速首键的异步竞争边界；无性能提升声明。
- **更新后须保存文档并正常重启PS。** 本次原生输入组件有更新，即使UXP仍为0.3.75，只重启主程序也不能替换PS已加载的组件。


## 0.4.269

- 修复CMYK转RGB且保留图层后，组内纯色层可能缺少颜色入口：兼容原生浮点RGB字段，仅换算显示；无改色时保留原始色域外描述，改色和一次撤销均校验。
- 新增海沫色／靛蓝／洋红／紫红按PS25.2细分判断，旧25.x不再误显示；菜单、UXP和JSX执行同步限制。色表读取接受有效小数、有限重试启动失败并识别同进程多窗口；缺项保留明确备用来源，不宣称与未测试的PS25原生配色完全一致。
- 点击缩略图时，图层组使用隔离副本；现代直接接口明确返回不支持后可转隔离合成，未知、超时或失鲜不重试。临时副本先合成再取边界，支持只有纯色的组；原稿不插入空白层。直接读取按长边限制尺寸并指定sRGB；兼容路径仍限RGB／8位、6400万像素和512层组。
- 内置UXP0.3.75。664项低CPU回归、原生完整矩阵、最终冻结启动／重启和实际入口组件核验；PS24.0.1低CPU／正常配置验证转换纯色编辑与一次撤销、14张缩略图、10次零宿主请求缓存及16次标签写入／一次撤销，原稿／配置／资源保持。完整证据见TODO与docs/UI-GUIDE.md。
- 本轮是兼容修复，无性能提升声明；失败夹具、20步历史容量导致的测试断言失败及修正后记录均保留。PS25原故障、现代Imaging实机、新增四色及原生色块逐像素对照、实体点击／实屏仍待验。PS原生组导出PNG行为未修改。


## 0.4.268

图层搜索的预览改为点击结果右侧的小图标后生成，再次点击收起；悬停只提示，不再自动向PS读取像素。结果行仍用于定位，两者独立命中。当前搜索最多缓存16个结果，修改条件、重新搜索或重开面板后刷新。

UXP0.3.74增加旧版兼容：把目标层复制到隔离临时文档，裁切缩放后导出最多128×128的白底缩略图，关闭临时文档并确认原选择、源历史和文档集合。原稿不写入；临时写入走持久任务通道，忙碌拒绝、未知不重发。现代PS仍优先使用直接像素接口。升级需更新内置插件并正常重启PS。

旧版路径目前支持RGB／8位；超过6400万像素或512层的组不生成，单独调整层没有独立图像。预览表示单层内容，不保证与完整文档合成一致。首次生成需要等待，适合点击按需使用。

661项低CPU回归、原生完整矩阵、最终EXE启动／重启与实际268／UXP74组件匹配通过。PS24.0.1低CPU／正常各验证像素、文字、组、隐藏层和跨文档，共10项真实缩略图及10次不发宿主请求的缓存复用，原稿／选择／历史／配置／资源保持。接口侧首次生成样本约2078–3873ms；这是不同目标的独立样本，不是实体点击延迟。267在该PS无可比完成时间，不计算提速比例。

实体点击和真实PS实屏仍待验：两次菜单链路分别被焦点切换超时、前台关闭保护拒绝，未提交预览修改；之后通过隔离接口验证真实图片。中／大字号离屏图标输出仍有不稳定，267同字库对照也出现空图，未将离屏输出当作PS实屏通过。现代接口与其他硬件待验。

[图层搜索与预览](https://github.com/mianxiu/151500px-menu/wiki/Layer-search) · [版本状态](https://github.com/mianxiu/151500px-menu/wiki/Versions)


## 0.4.267

Caps标签色块改用当前运行PS自带色表，跟随四种主题区分正常／禁用颜色，清除斜线也随主题保持对比。数量仍按宿主适配：旧版7种颜色加清除，共8项；PS25+为11种颜色加清除，共12项。不会为旧PS提供无法正确写入的新增枚举。

UXP73补齐运行中主题同步：本机PS24不发出主题通知时，使用本地CSS四主题状态，通过已有心跳更新；不新增PS偏好查询或定时器。色表按会话缓存，读取失败保留备用颜色。升级后需更新内置执行插件并正常重启PS，核对实际加载版本与已安装版本一致。

658项低CPU完整回归、原生完整矩阵、四主题正常／禁用预览及最终EXE启动／重启通过。实际267／UXP73在PS24.0.1低CPU／正常共16次标签写入与一次撤销、8组主题切换通过，配置、原稿、原主题和资源保持。实体点击、与PS原生界面的实屏逐像素对照、现代新增四色及其他硬件仍待验；本轮为正确性修复，没有性能提升声明。

[菜单用法](https://github.com/mianxiu/151500px-menu/wiki/Menu-guide) · [版本状态](https://github.com/mianxiu/151500px-menu/wiki/Versions)


## 0.4.266

文本工具的“编辑文字”现在会随可用宽度自动折行，与结果预览一致。此前只给预览启用了折行，编辑框仍横向滚动。自动折行只改变显示，不向原文添加换行符；Enter才会插入真实换行，供按行拆分使用。保留中文编辑、光标／选区、精确复制粘贴及撤销。

使用官方固定版本ImGui1.92.7的编辑软换行能力，沿用共享字体角色、三档PS字号、DPI校准和隐藏预热；同步修复新后端首帧前纹理所有权、CPU／GPU切换释放、IME回调恢复和旧数值输入串入新目标的问题。未改PS写入协议，UXP仍为0.3.71，无需重新加载执行插件。

650项低CPU回归、优化原生完整矩阵、三档字号预览及冻结EXE启动／重启通过。实际266／UXP71在PS24.0.1完成低CPU／正常共12项文本写回／拆分、两组查找检查；预览零写入、一次撤销精确恢复、两种拆分零BMP像素差，原稿／配置／会话／历史未知与资源保持。一次面板打开因焦点保护拒绝，未提交修改，已归档并在新文档补齐。实体键盘／PS实屏、其他DPI／硬件仍待验；本轮为功能修复，不声明性能提升。

[文本工具用法](https://github.com/mianxiu/151500px-menu/wiki/Text-tools) · [版本状态](https://github.com/mianxiu/151500px-menu/wiki/Versions)


## 0.4.265

查找顶部的图层类型筛选改为“全部／像素／文字／组／形状／智能对象／调整／填充／其他”文字标签，结果行保留类型图标与预览入口。复用Caps共享文字分段及Control字号，宽度不足自动换行；同步外层窗口预留，避免较大字号挤住结果和关闭按钮。鼠标锚点、PS边界、中文输入、自动搜索、定位、焦点与取消规则保持。UXP仍为0.3.71，无需为本轮更新重新加载PS插件。

24项专项、低CPU原生完整矩阵、三档字号布局及冻结启动／重启通过。实际265／UXP71在PS24.0.1低CPU／正常各通过中文筛选、类型过滤、空结果、定位、可见内容和PS窗口边界检查；原稿、历史、工具、会话、配置及资源保持。较大字号初版结果裁切和两处旧几何夹具失败已保留，最终高度修正后复验通过。GPU离屏大字号仍有既有图标缺失观察，不冒充PS实屏通过。本轮是界面调整，没有性能提升声明；实体键鼠及其他DPI／硬件仍需独立验收。


## 0.4.264

- Caps“文本工具”整合直接编辑、普通／Python正则查找替换、去空白／删空行／合并行／大小写整理，以及按行、分隔符或正则拆分。不换行文字可选择逐行排列；结果预览折行，明确确认后才写回，支持一次撤销。
- F搜索使用同家族图层类型图标和紧凑结果行，点击整行定位。悬停小预览图标可请求有界缩略图；PS24.0.1没有所需像素接口，会明确提示不支持。现代接口的实机预览仍待验。
- 现代PS25+标签补为12项含清除；PS24和旧执行插件保留8项，避免写入不支持的枚举。新增颜色尚无现代PS实机证据。
- 临时IME保护改为PS线程内解除IMM关联并禁用当前TSF上下文，保持中文HKL；输入、离开或租约失效时恢复。修复只读工具观察因文件共享占用未发布却留下pending，以及菜单关闭／忙碌结束后不重新判断的问题。产品快捷键和IME仍只在PS前台生效。

650项低CPU完整回归、正常专项、原生完整矩阵、冻结启动／重启及资源一致性通过；最新测试范围授权另通过17项专项。实际PS24.0.1低CPU／正常各6项文字操作通过，预览零PS写入、单历史和一次回退精确恢复，两种拆分与期望排版零BMP像素差。搜索和标签有两配置真实接口记录。IME原生组件两配置状态35→21、中文HKL不变，实际加载DLL与最终包一致。最终共享占用故障测试在实际UXP71通过：持续占用安全拒绝不留幽灵槽位，短暂占用保持同一请求有界发布成功；PS未重启、原稿和资源保持。

最终264实际入口已重复完成文字12项及IME两配置验证，12次文本任务／面板关闭后无需键盘活动即可重新禁用。最终运行入口、dist与冻结资源重新核验。实体F／Caps、A／B快捷键、拼音首字／候选、快速编辑／重命名、完整PS区域、现代PS新颜色／缩略图及其他硬件仍待验；普通Caps测试被真实鼠标范围保护拒绝，未绕过。自动回归、接口和离屏渲染不冒充这些验收。

本轮为功能扩展与修复，没有可比成功／实体按键延迟基线，不声明性能提升。正则计算上限2秒，超过只停止自建计算进程，不终止PS。样式映射、原换行位置拆分和新行排列的限制见[文本工具](docs/TEXT-TOOLS.md)，故障证据见[IME记录](docs/INPUT-LANGUAGE-ASSESSMENT.md)。

主程序264内置UXP0.3.71；从261升级需更新内置执行插件并正常重启PS，核对实际加载71。操作说明见[Wiki](https://github.com/mianxiu/151500px-menu/wiki)，正式下载状态集中到[Versions](https://github.com/mianxiu/151500px-menu/wiki/Versions)。


## 0.4.261

保持当前中文输入法，PS非输入区域临时关闭IME输入状态，进入输入、未知区域、菜单输入或离开PS时恢复本功能关闭过的原上下文。生产入口不再发起切换美式英文键盘布局，不要求安装US布局；旧版本已有布局记录只用于安全恢复。

修复查找面板附着输入队列后，PS焦点返回菜单窗口导致IME恢复无法读回的问题。校验原PS进程／线程／上下文后读取同一请求的结果，不重发未知请求。保留输入、忙碌、焦点、人工选择和退出恢复保护。

621项低CPU回归、60项正常专项、原生完整矩阵和冻结启动／重启通过。实际261／UXP68入口在PS24.0.1低CPU及正常配置各通过一次IME关闭与恢复，中文HKL全程保持，查找面板可见且文档历史不变；离开PS后恢复和Chrome状态不变已读回核对。原测试文档／工具／CPU及配置收尾完成，当前无pending，历史未知记录保留。实际EXE、dist和原生／UXP资源匹配。

实体A、拼音首字／候选、快速文字编辑／重命名／数值、全PS范围与其他IME／系统／硬件仍待验。计算机控制因浏览器URL无法可靠确认而安全停止，没有继续桌面输入；上述状态读回不能替代实体输入。异步检测存在首键竞态，不承诺全场景首键保护。不宣称性能提升，无可比成功基线；完整失败与阶段样本见[IME技术记录](docs/INPUT-LANGUAGE-ASSESSMENT.md)。

主程序261内置UXP0.3.68；已加载68且文件匹配时只更新主程序。正式下载状态见[Wiki Versions](https://github.com/mianxiu/151500px-menu/wiki/Versions)。


## 0.4.260候选（未公开）

修复旧PS已退出、残留已确认ENG切换记录阻塞新PS的问题。仅在原进程退出有证据且没有pending时，先归档再释放旧ownership；不向新PS发送旧布局恢复，不清未知请求。实际入口已切换并核验归档，新的PS切换／恢复实机测试仍待前台条件允许。正式下载目前为259，完整说明见[ENG记录](docs/INPUT-LANGUAGE-ASSESSMENT.md)。

## 0.4.259

扩大自动ENG到整个PS前台可确认的非输入区域，支持闲置文字工具；明确输入和未知状态保留保护，只恢复本功能改动的原布局。修复pywin32焦点列表比较、PS实际classId字段兼容，以及UIA超时后的自主往返。钩子仅转发，不吞键或补发，不改变系统全局默认输入法。

同时纳入255的统一文字角色：Caps、查找／拆分、颜色数值和状态跟随共享语义字号，后台统一字体／行高／字重；原生、前端、冻结打包及GitHub构建门禁约束后续功能。保留原布局和预设专用层级。Wiki按用途、安装、快速开始、功能和限制重组，版本状态集中维护。

595项低CPU回归、原生矩阵、正常34项专项及冻结启动／重启通过。PS24.0.1低CPU／正常各4次布局确认切换和恢复、路径／直接选择／闲置文字工具检查通过；正常静置2秒及实际原生链低CPU静置约4秒无追加切换。原文档／历史／布局／资源恢复，实际259／UXP68、dist和组件匹配。500ms仅为独立辅助功能查询的失败上限，不是固定等待；慢查询仍可能延后检测。

未完成：实体A快捷键、拼音首字／候选、快速输入／重命名、完整跨应用、三档完整PS面板及原低配／其他PS版本。异步切换仍有首键竞态，不宣称速度提升或全场景中文输入已验收。完整技术记录和失败样本见[ENG评估](docs/INPUT-LANGUAGE-ASSESSMENT.md)。

升级：主程序259内置UXP0.3.68；旧版用户更新执行插件后正常重启PS，核对实际加载版本。已加载68且文件匹配时本轮只更新主程序。正式下载状态见[Wiki Versions](https://github.com/mianxiu/151500px-menu/wiki/Versions)。

## 256历史候选（已由259替代）

扩展自动ENG到整个PS前台可确认的非输入区域；UIA保护输入框，UXP66官方工具编辑状态区分闲置文字工具与编辑，不再要求先点画布。590项低CPU回归、原生矩阵、正常29项专项、自建Windows控件UIA、冻结UIA加载及启动／重启通过。当前QQ前台，未发PS测试命令；实际入口仍255／UXP65，公开最新254。加载66、真实中文／原生A快捷键和完整输入矩阵后再交付，不承诺首键零竞态；无本轮可比性能数据。[范围与限制](https://github.com/mianxiu/151500px-menu/wiki/Input-language)。

## 0.4.254（历史发行）

254／UXP0.3.65，将230后已完成的本机功能纳入正式下载。

- Caps新增并排“逐层智能对象／单层智能对象”：前者分别转换，后者沿用原转换命令，多选同父组图层合成一个，默认F5行为保持。增加文档顶／文档底；新建／调整图标移到标签右侧，保留圆环基本操作。
- 单独F在鼠标附近打开单框自动图层搜索，点击类型标签筛选；Shift+F交给PS。Caps单选未锁文字层可打开拆分，面板可拖动且限制在PS／工作区内。后台图层搜索／文本工具页面已移除。
- 查找、拆分与Caps共用字体／控件／主题，新增UI构建检查；修复中文IME定位、动态补字和重开带回旧文字，修正移动按钮边距与画布菜单遗留排序命中。
- 托盘注册恢复与更新就绪检查；修复可复现的原生长批次诊断消息泵饥饿。截图具体未响应进程未能追溯，不宣称所有生产未响应已解决。
- 有限自动ENG已启用：仅PS前台明确点击画布、确认非文字工具且焦点符合条件时异步切换；T／Shift+T保护输入，只恢复本功能改动的布局。不是全场景强制英文，也不保证实体第一键已经切换。
- 投影使用预生成缓存纹理，消除原描边方案的分层边线；它是Win11风格近似，不是系统默认投影，也不是本轮新提出的薄接触影。没有实时模糊；当前有影／无影增量尚未测定。

验证：570项Python回归、43项前端测试（最终前端代码未再变化）、原转换Node回归、双逻辑处理器Below Normal原生矩阵、冻结EXE启动／重启通过；本机实际254／UXP65、dist及原生菜单／热键／网页资源一致，PS未重启。原稿、配置、CPU和195历史未知记录保持，无当前pending。

PS24.0.1：逐层转换此前249低CPU／正常共8项零RGB差、精确父组／选择及一次撤销通过；254实际原生按钮用窗口鼠标消息触发，低CPU／正常各1次两层合成一对象、零像素差／单历史／一次撤销精确恢复。最终仅删除tip快捷键提示后重建，原生矩阵和冻结检查重新通过；补充PS批次因鼠标不在PS窗口内，在点击／任务提交前拒绝，未重复提交，临时文档收尾。上述两组宿主证据来自同一254转换逻辑、文案调整前构建；不把拒绝项标为通过。253中文搜索、空结果、关闭重开及PS边界两配置通过。

升级：解压主ZIP运行PhotoshopMenu.exe。230及更早已加载的UXP59不能仅靠换EXE获得UXP65能力；请保存文档、正常关闭PS，在后台安装／更新内置UXP0.3.65，再手动启动并核对实际加载版本。已加载65且文件匹配的本机仅更新主程序即可。安装和打开后台不会自动启动PS。

限制：实体F／Shift+F／Caps、中文拼音组合和候选操作、冷启动／长闲置、原低配／低内存／集显、PS24.2／Win10等仍待验。模拟CPU并发受限不等于原故障硬件；窗口消息、接口和离屏预览不冒充实体输入。背景、锁定、跨组单对象转换等不支持范围继续拒绝；忙碌不排队、目标校验、一次撤销及未知不重发保持。

[完整用法与限制](https://github.com/mianxiu/151500px-menu/wiki/Menu-guide) · [智能对象](https://github.com/mianxiu/151500px-menu/wiki/Individual-smart-objects) · [ENG范围](https://github.com/mianxiu/151500px-menu/wiki/Input-language)

## 249 → 250 投影可比数据（253沿用250的同一投影实现）

同机、PS24.0.1会话与文档保持，浅灰／大字号／普通Caps；先双逻辑处理器／Below Normal，再正常配置，RTX4080与Microsoft WARP分别比较。每侧热态200样本。submission为CPU构帧及DX11提交，completion含EVENT驱动／队列等待，不含Present、PS操作或实体按键到屏幕。initial为已预热进程的场景首帧；idle仅250ms，各侧1样本，均不能替代冷启动或长闲置。253另外包含移动控件高度、画布分流、中文输入和后台入口调整；不把250数据标成253全功能实测。

下表每格均按“中位／P95／最大”，ms；绝对与百分比依同一顺序。n=1的三者相等，仅保留原始观察，不据此宣称收益。

|配置／渲染／阶段|每侧n|249 ms|250 ms|绝对变化 ms|变化 %|
|---|---:|---|---|---|---|
|low/gpu/warm-submission|200|0.09325 / 0.11090 / 0.24850|0.05920 / 0.07400 / 0.18660|-0.03405 / -0.03690 / -0.06190|-36.5 / -33.3 / -24.9|
|low/gpu/warm-completion|200|0.17105 / 0.24180 / 0.42850|0.12150 / 0.17080 / 0.40030|-0.04955 / -0.07100 / -0.02820|-29.0 / -29.4 / -6.6|
|low/gpu/initial-render|1|0.57830 / 0.57830 / 0.57830|0.46480 / 0.46480 / 0.46480|-0.11350 / -0.11350 / -0.11350|-19.6 / -19.6 / -19.6|
|low/gpu/idle-250ms-render|1|0.18810 / 0.18810 / 0.18810|0.18830 / 0.18830 / 0.18830|+0.00020 / +0.00020 / +0.00020|+0.1 / +0.1 / +0.1|
|low/cpu/warm-submission|200|0.19590 / 0.28870 / 0.56890|0.22130 / 0.33500 / 0.39690|+0.02540 / +0.04630 / -0.17200|+13.0 / +16.0 / -30.2|
|low/cpu/warm-completion|200|15.69510 / 16.31750 / 39.33380|11.31880 / 16.01360 / 19.80370|-4.37640 / -0.30390 / -19.53010|-27.9 / -1.9 / -49.7|
|low/cpu/initial-render|1|0.86590 / 0.86590 / 0.86590|1.12600 / 1.12600 / 1.12600|+0.26010 / +0.26010 / +0.26010|+30.0 / +30.0 / +30.0|
|low/cpu/idle-250ms-render|1|0.31610 / 0.31610 / 0.31610|0.24900 / 0.24900 / 0.24900|-0.06710 / -0.06710 / -0.06710|-21.2 / -21.2 / -21.2|
|normal/gpu/warm-submission|200|0.08640 / 0.12530 / 0.20680|0.04860 / 0.07040 / 0.19160|-0.03780 / -0.05490 / -0.01510|-43.8 / -43.8 / -7.4|
|normal/gpu/warm-completion|200|0.15605 / 0.27570 / 0.43670|0.10735 / 0.13420 / 0.42130|-0.04870 / -0.14150 / -0.01540|-31.2 / -51.3 / -3.5|
|normal/gpu/initial-render|1|0.52690 / 0.52690 / 0.52690|0.60050 / 0.60050 / 0.60050|+0.07360 / +0.07360 / +0.07360|+14.0 / +14.0 / +14.0|
|normal/gpu/idle-250ms-render|1|0.18320 / 0.18320 / 0.18320|0.14240 / 0.14240 / 0.14240|-0.04080 / -0.04080 / -0.04080|-22.3 / -22.3 / -22.3|
|normal/cpu/warm-submission|200|0.23830 / 0.31850 / 0.38250|0.23110 / 0.34380 / 0.72620|-0.00720 / +0.02530 / +0.34370|-3.0 / +7.9 / +89.9|
|normal/cpu/warm-completion|200|15.53360 / 16.08360 / 17.06110|12.17725 / 15.86350 / 16.35540|-3.35635 / -0.22010 / -0.70570|-21.6 / -1.4 / -4.1|
|normal/cpu/initial-render|1|0.85170 / 0.85170 / 0.85170|1.11640 / 1.11640 / 1.11640|+0.26470 / +0.26470 / +0.26470|+31.1 / +31.1 / +31.1|
|normal/cpu/idle-250ms-render|1|0.23200 / 0.23200 / 0.23200|0.59340 / 0.59340 / 0.59340|+0.36140 / +0.36140 / +0.36140|+155.8 / +155.8 / +155.8|

全部8次前后运行成功，缺失0；有效样本失败／忙碌拒绝／失鲜均0。原始样本及日志保留于 `.runtime/shadow250-comparison`，CPU资源已恢复。顶点8228→2020，绘制命令1→20，预热纹理294912字节；宿主读取0→0、返回量0→0。内存峰值未测。GPU提交中位下降，但低CPU WARP提交中位／P95增加13.0%／16.0%，正常WARP提交P95／最大增加7.9%／89.9%；不能只用GPU收益概括所有配置。

253未做新的性能优化，也未重复250对照；中文新字仍按已有字体缓存机制补齐，未测实体中文首键延迟。原低配电脑、低内存／集显、PS24.2／Win10／PS2024、长闲置及冷启动未覆盖。

230／UXP0.3.59：新增图层搜索、普通文字查找替换及按行／连续行号分组拆分。搜索结果按ID定位，过期或目标变化拒绝；文字预览与取消不写PS，确认一次提交，拆分为独立可编辑层，保持父组、层序与字形位置，并提供一次撤销。当前仅字面查找，正则已完成离线评估但未启用任意表达式。拆分最多64组；路径／弯曲文字、效果、剪贴、多栏及溢出文字等不支持范围明确拒绝。

修复正常长任务被版本自检误报为未知；真正未知、会话改变、失鲜、损坏记录和身份不匹配继续警告，busy／pending与不重发规则保留。修复稀疏继承文字样式、抗锯齿默认重置、中文长替换传输上限，以及64组长拆分等待期限；Windows拒绝激活PS时本次不执行，先激活PS再主动确认。

本机已运行230／UXP59，EXE、原生菜单和热键组件一致。532项Python回归、沿用229未改动的31组Node／45项前端、构建与冻结启动重启通过。PS24.0.1低CPU（双逻辑处理器／Below Normal）优先，再正常配置：搜索／跨文档定位、文字混合样式替换、拆分及64组上限、独立读回与一次撤销、过期及超限拒绝通过；实际后台无头浏览器验证三宽度、本地预览取消零写入和确认只提交一次。72／300dpi点文字、旋转／段落／自动换行样本零像素差；BMP诊断使用历史状态恢复，实际一次撤销另由核心批次验证。正常长任务43份缓存观测均不误报未知，原pending与busy保持到可信终态。

原稿、配置、历史未知与资源恢复已核验，自建临时文档已收尾，无当前待核对请求。原64组45秒超时依据原请求匹配终态核对成功，原未知时间线保留，没有重发。低CPU64组实际后台确认至返回55.271秒，仅为完成阶段，不是实体输入延迟；功能此前未实现，无可比完成时间，不宣称提速。

从225升级需保存文档、正常关闭PS并更新内置插件，重新启动后确认实际加载UXP0.3.59；只更新EXE而仍加载55不足以启用新功能。实体Caps／鼠标、冷启动／闲置持续退化、原PS24.2故障机及其他宿主仍待验，低CPU模拟不等于低内存／集显机器。

[文本工具](https://github.com/mianxiu/151500px-menu/wiki/Text-tools) · [图层搜索](https://github.com/mianxiu/151500px-menu/wiki/Layer-search) · [版本自检](https://github.com/mianxiu/151500px-menu/wiki/Version-health)

本版同时包含226起的原生反馈读取优化（225→226算法对照，230沿用）：同机PS24.0.1诊断读取器，三个选择位置交替热态样本，每策略每格n=9，独立预热。生产原生分支用于PS24.2；本机24.0.1生产仍沿用DOM策略，不能将诊断阶段当作24.2生产、全操作或实体输入延迟。

| 配置／层数 | n前／后 | 中位ms 前→后 | P95＝最大ms 前→后 | 中位减少ms／比例 | P95＝最大减少ms／比例 |
|---|---:|---:|---:|---:|---:|
| 低CPU／4 | 9／9 | 34→9 | 43→11 | 25／73.53% | 32／74.42% |
| 低CPU／100 | 9／9 | 38→10 | 50→15 | 28／73.68% | 35／70.0% |
| 低CPU／300 | 9／9 | 38→11 | 49→32 | 27／71.05% | 17／34.69% |
| 正常／4 | 9／9 | 29→7 | 41→10 | 22／75.86% | 31／75.61% |
| 正常／100 | 9／9 | 44→11 | 57→17 | 33／75.0% | 40／70.18% |
| 正常／300 | 9／9 | 44→10 | 48→14 | 34／77.27% | 34／70.83% |

54对能力一致，无失败／拒绝／失鲜／新未知；被丢弃DOM快照1→0，原生调用及返回量逐对相同：每样本4次调用、12–19描述符、4–6层记录、1635–2352字节。DOM各属性内部调用数及字节未采集。原始样本、预热和阶段诊断保留；冷启动、闲置首触发及原PS24.2实测未完成。[详细对照与证据范围](https://github.com/mianxiu/151500px-menu/wiki/Layer-performance)。

225／UXP0.3.55修复多选收拢后下一步选层取消／报错丢失原选择的问题。核验原文档、选择和顺序后，只恢复本请求收拢的多选；活动层最后选回并读回。恢复不能确认或目标变化时保留未知，不覆盖新选择、不重发原选层步骤。

已更新实际225／UXP55入口，EXE、原生菜单与热键组件匹配。513项后端、28组Node、冻结启动／重启及本机PS24.0.1低／正常22项生产UXP接口检查通过。另在Node执行生产函数、以真实PS COM选层和读回，注入取消／错误／异常：224六次丢失原选择，225六次恢复。该注入不是实际UXP模态自然错误，实体Caps／鼠标、原24.2故障机及冷启动／闲置仍待验。原失败路径无可比正确恢复时间，不计算提速率。

原稿分层备份／恢复、配置、CPU与历史未知保持，自建临时文档已收尾。需正常重启PS确认加载UXP55；只更新EXE而仍加载54不足以启用本项。[使用与验证范围](https://github.com/mianxiu/151500px-menu/wiki/Caps-execution)。

224／UXP0.3.54修正图层／文档通知的API v2注册参数，接住同步异常和异步拒绝，并保留读取过程中到达的失效通知。原轮询、写前目标校验、忙碌拒绝与未知结果保护保持。

已构建并更新本机实际入口，EXE、菜单与热键组件一致。513项后端、28组Node、冻结启动／重启，以及PS24.0.1低CPU和正常配置各7项接口检查通过；原稿、配置、旧未知记录和CPU资源保持，临时文档已正常关闭。

真实注册ready并收到close回调。脚本选层／创建／删除不一定发通知，已核验原轮询正确更新；接口检查不能代替全部UI事件、实体Caps／鼠标及原24.2故障机验收。无可比通知速度基线，不计算提速率；旧PS取消仍约1.4秒，重绘替代候选无收益，未进入本版。

首次升级本版需正常重启PS，确认实际加载UXP0.3.54；只更新EXE而仍加载53不足以启用本项。使用及限制见[Wiki](https://github.com/mianxiu/151500px-menu/wiki/Layer-tests)。

223／UXP仍0.3.53：修复旧版独立预览普通填充在取消时误访问空的矢量蒙版参数，导致面板失败、恢复结果未知的问题。

错误已由原匹配收据定位到maskClose；实际PS24.0.1 ExtendScript引擎验证：混合`&&`／`||`按不同于现代JS的优先级求值，旧取消条件会在vector=false时调用空蒙版比较。旧锁定表达式同样存在误判风险。现在先明确判断是否矢量目标，再读取蒙版，补齐相关锁定、渐变节点及准备校验的分组；没有新增按PS版本适配、放宽校验或跳过最后一帧。原DOM引用候选未解决问题，已撤回。

真实PS24.0.1：双逻辑处理器／Below Normal优先，再正常配置；普通填充及形状各完成确认→一次撤销、取消恢复，共8项可信终态。填充类型、描边、形状羽化／密度、目标、原生点击保护解除、原文档及CPU恢复已核验；自建临时文档均已收尾。两次失败的旧请求仅在匹配可信退出及明确授权后弃置原临时文档，原未知、pending身份和审计保留，未改为恢复成功。用户已授权后续本项目PS测试和临时文档收尾自动执行。

普通填充取消此前失败，无可比完成时间，不计算提速率。修复后每配置仅1次取消，低CPU1475.750ms、正常1409.978ms；形状取消1346.139／1335.624ms，旧PS重绘和恢复仍有约1.4秒等待，本次不声称消除收尾延迟。正常与低CPU的确认各1样本只作功能验证，不与此前不同时段样本拼接。221补测仍显示低CPU中位退化、正常配置改善，整体提速未稳定。

本次为实际PS接口及原生保护验收，未代替实体Caps／鼠标／画布视觉、24.2原故障硬件、冷启动／闲置或所有宿主。已有UXP53只更新EXE，不需重启PS。证据.runtime/PS223-verification.json、ordinary223-engine-proof.json、ordinary223/*（仅completed批次）、shapes223/*、uxp223-guards-regression.log。Adobe社区报告：https://community.adobe.com/questions-712/bug-logical-and-operator-precedence-is-broken-1173827 。

221收尾补测（运行于222、预览代码未变）：同机PS24.0.1、同一新隔离形状，仍从就绪后确认到可信终态及原生点击保护解除，非实体输入／焦点交接。每策略每配置3次，不与此前4对样本合并。

| 配置 | n前／后 | 中位数ms 前→后 | P95／最大ms 前→后 | 中位减少 | P95／最大减少 |
|---|---:|---:|---:|---:|---:|
|低CPU|3／3|164.801→216.620|259.353→216.729|-51.819ms／-31.4%|42.624ms／16.4%|
|正常|3／3|206.739→165.292|237.512→194.008|41.447ms／20.0%|43.504ms／18.3%|

负值为退化。整体确认收益尚不稳定，不能把先前低CPU4对的14.4%视为普遍提速。12次确认及低／正常各1次形状取消均已知，核验一次撤销／恢复、目标、描边、原生保护和CPU／原文档恢复；取消单样本分别1435.916／1424.649ms，无可比基线，不计算提速。上次保留的221临时文档已核验并关闭。

另行普通填充测试的确认／撤销通过，但随后的取消复现恢复未知；明确授权仅弃置ID153后，DOM引用候选再测仍复现（新ID161，也已按后续自动授权弃置并保留原未知）。错误行号101及后续实际PS引擎已确认混合逻辑优先级问题；显式矢量分支修复后28组Node、513回归及低／正常8项真实接口事务通过，详见223记录。两次旧未知均保留并审计弃置，未改恢复成功；服务已正常更新运行。

说明纠正：旧发布器原本通过stopped事件即时退出；221实际消除的是确认／取消等待下一次80ms轮询，不能计为两段80ms收益。证据.runtime/closing221-retest222-summary.json、ordinary222/1792579488011794400/authorized-discard.json、ordinary223/1792579839507249000/original-read-only-audit.json。Adobe报告：https://community.adobe.com/questions-712/bug-logical-and-operator-precedence-is-broken-1173827 。

222／UXP仍0.3.53：等待菜单结果时，只对同一请求、同一稳定文件版本解析一次；原采样时间、轮次、目标、截止时间、输入／焦点、预览保护和原生接收仍逐次核验。删去可选编辑数据的第二次相同规范化。未改轮询频率、PS读取或写事务。

221原Desktop为基线，同机Windows／5800X／RTX4080，比较本地菜单文件轮询。低CPU仅限制**测试进程**为双逻辑处理器／Below Normal，未改PS资源。每格为“前→后（减少毫秒／百分比）”，负值表示退化；每种配置、场景和版本有360个重复轮询样本。

| 配置／场景 | 中位数ms | P95 ms | 最大ms |
|---|---|---|---|
|低CPU／基本能力等待|0.2293→0.1284（0.1010ms／44.0%）|0.2513→0.1566（0.0947ms／37.7%）|0.4107→0.3679（0.0428ms／10.4%）|
|低CPU／目录＋输入保护等待|0.4754→0.1709（0.3045ms／64.1%）|0.5375→0.1931（0.3444ms／64.1%）|0.8266→0.3417（0.4849ms／58.7%）|
|正常／基本能力等待|0.2288→0.1258（0.1030ms／45.0%）|0.2745→0.1405（0.1340ms／48.8%）|0.3648→0.2338（0.1310ms／35.9%）|
|正常／目录＋输入保护等待|0.4781→0.1714（0.3068ms／64.2%）|0.5765→0.2206（0.3559ms／61.7%）|0.8250→0.5315（0.2935ms／35.6%）|

首次处理单列：每版本每场景3个样本，为本地文件的首次解析，**不是PS冷启动／闲置首触发或磁盘冷缓存**。

| 配置／场景 | 首次中位数ms | 首次P95 ms | 首次最大ms |
|---|---|---|---|
|低CPU／基本能力等待|0.3334→0.5951（-0.2617ms／-78.5%）|14.5233→0.6279（13.8954ms／95.7%）|14.5233→0.6279（13.8954ms／95.7%）|
|低CPU／目录＋输入保护等待|0.5785→0.7903（-0.2118ms／-36.6%）|0.5925→0.7910（-0.1985ms／-33.5%）|0.5925→0.7910（-0.1985ms／-33.5%）|
|正常／基本能力等待|0.3633→0.5687（-0.2054ms／-56.5%）|0.3643→0.6621（-0.2978ms／-81.7%）|0.3643→0.6621（-0.2978ms／-81.7%）|
|正常／目录＋输入保护等待|0.5354→0.8616（-0.3262ms／-60.9%）|0.6052→0.8700（-0.2648ms／-43.8%）|0.6052→0.8700（-0.2648ms／-43.8%）|

每121次同文件轮询，读取121→1次；基本结果约24.3KB→0.20KB，128项图案目录约12MB→99KB，实际逐组字节量保存在原始记录。宿主调用0→0，原生消息保持基本场景1次、输入保护场景0次；本地回归样本失败／拒绝／失鲜0，不是PS请求或未知结果压力测试。

重复处理单次减少约0.10–0.31ms，但首次处理中位增加约0.21–0.33ms。收益是减少等待期间的后台文件I/O和解析，不能称PS读取、Caps首帧或整项操作同幅提速。真实PS、实体Caps／鼠标、原24.2故障机、冷启动／闲置仍待验；现有221收尾对照和普通填充取消未知记录保持。

代码回归覆盖文件不变而过期／焦点变化、不同请求复用同路径、消费方不能修改缓存目标，以及保留mtime／长度的原子替换；未改静态时限、清除未知或重发操作。证据：`.runtime/menu222/benchmark.json`、`resources-low.json`、`baseline-desktop.py`、`tests222.log`。

221／UXP仍0.3.53：确认／取消立即唤醒原预览发布器，结束时立即唤醒并退出发布循环，消除确认／取消等待下一次80ms轮询，发布器结束仍立即退出。拖动仍合并最新值，最终一帧、写前目标校验、新鲜读回、一次撤销及未知结果保护保持；不提前隐藏收尾提示或释放点击保护。已有UXP53只更新主程序，不需重启PS。

本机PS24.0.1／Ryzen5800X／RTX4080，在双逻辑处理器、Below Normal下，对220原预览模块与221交替测试同一隔离形状的颜色＋羽化确认，均在实时预览已就绪后计时，到可信终态及真实原生点击保护解除。每个版本4个有效样本：

| 配置／阶段 | 样本 前／后 | 中位数 前→后 | P95 前→后 | 最大 前→后 | 减少 |
|---|---:|---:|---:|---:|---:|
| 低CPU／预览确认收尾 | 4／4 | 201.123→172.093ms | 260.904→205.886ms | 260.904→205.886ms | 中位29.030ms／14.4%；P95及最大55.018ms／21.1% |

8个有效请求均核验真实目标、描边保留、最终颜色／蒙版、一次撤销和已知终态，最终更新次数均为2，未省略最后一帧；失败、忙碌拒绝、失鲜和未知均0。随后前台切到远程软件，下一请求按原保护取消且已获已知终态，后续测试暂停，CPU资源恢复；此安全停止不计入速度样本。普通填充取消的旧未知记录保持，不据本批宣称已解决。509项后端／原生回归、27组Node检查、冻结程序启动／重启、实际221入口及组件核验通过。

这是热态接口收尾测量，不是实体Caps到画面消失延迟。正常配置、冷启动／闲置首触发、完整取消对照、实体Caps／鼠标及PS24.2故障机尚未完成；本批样本少，不外推所有硬件。日志新增本地确认／取消到文件发布、控制器收尾的阶段耗时，不新增PS读取。


212性能第二批（UXP仍0.3.48）：菜单结果文件读取、JSON解析、结构校验及图案目录整形移到窗口锁外，避免慢磁盘挡住Caps／收起／重开。提交时重新校验确切待处理对象、当前轮次、焦点、输入保护及原始快照新鲜度；迟到结果不能覆盖新菜单。序列化与原生同步投递仍在锁内，后续继续按证据优化，不宣称锁范围已全部收敛。

493后端回归及新增慢文件读取并发屏障测试通过：读文件未返回时窗口锁仍可获取，重开后旧结果零投递。冻结EXE启动／重启通过，实际入口和原生组件匹配；双逻辑处理器／Below Normal标准117步和54菜单循环通过。正常配置完成73步后因前台应用变化安全停止，不记为全轮通过；原请求无未知，确认所有权后仅关闭原测试文档并恢复原文档。实体按键与故障机待验。没有改变刷新间隔、修改事务或UXP，不需重启PS。

211性能第一批（UXP仍0.3.48）：后台只读观察复用经确认的宿主端点，0.5秒内仍逐次检查真实心跳；每次发布操作仍完整发现，拒绝多宿主。图层文件按路径／会话／mtime／长度复用解析，原时间不刷新，每次仍检查2秒新鲜度；解析缓存不暴露可变引用，部分覆盖及会话变化继续保护。正常刷新频率保持。

492后端回归及新增发现复用／多宿主写前拒绝／会话变化／过期／缓存引用隔离检查通过，冻结EXE启动及重启通过。本机真实状态文件三轮各200次交替对照（测试进程双逻辑处理器、Below Normal，无PS查询或输入）：210中位2.52–3.14ms、P95 3.36–4.13ms；211中位0.56–0.61ms、P95 0.76–0.89ms。每200次目录扫描200→0–1，图层文件读取200→0–1。此为本机文件观察开销，不是PS读取或实体按键延迟，也不是故障机提速证明。

实际入口211及组件／资源核验通过；UXP会话保持。低CPU标准117步／54菜单循环完成；正常配置完整117步／54菜单循环也通过。UU双按按用户要求降低优先级，不阻塞性能优化；读取范围、调度和窗口锁等后续批次尚未实现。

210／UXP0.3.48（本机已更新，尚未发布Release）：修正24.2.x无文档时仍查询“当前文档”的缺陷。选择读取先用应用级numberOfDocuments识别首页，零文档直接返回none；捕获操作在无文档时明确拒绝。原生只读get／multiGet统一silent，检查后关闭文档的竞态也不会弹出宿主错误对话框，错误仍返回且不假定成功、不重发修改。

故障机需要保存文档、正常关闭PS，在210后台安装内置UXP，再手动启动并核对实际0.3.48；仅替换EXE或仅下载插件包不代表已加载新版。489后端回归及原生选择契约检查通过，含20次空文档、关闭竞态与全部描述符silent检查；本机24.0.1应用级查询、首页轮询、原文档副本恢复另有实机证据。24.2弹窗消失仍待原机验收，不能以本机结果代替。

209（本机更新，UXP0.3.47）：取色或调整颜色后，重新悬停原展开／收起按钮会确认当前调整；可信终态、预览保护解除及新鲜图层快照到达后，返回固定的普通菜单继续操作，不再按通用成功规则关闭整个窗口。普通Caps确认和其他操作仍沿用自动收起。未修改时直接收起颜色面板；拖动／输入／取色期间不切换。失败、未知、输入保护、关闭／切走或旧轮次不会恢复，旧命中清除且菜单轮次更新。兼容草稿提交也走同一返回意图。

验证：488项后端回归、补充草稿入口回归、双逻辑处理器／Below Normal原生完整矩阵及可见普通菜单内容、冻结EXE启动／重启通过；PS24.0.1两轮低CPU确认／取消及一轮正常确认，核验同目标、取消恢复／一次撤销和资源恢复。实体鼠标取色→重新hover→继续点击及其他PS／故障硬件待验，不能以模拟和接口通过代替。UXP未重载，PS未重启；本次未新增GitHub Release，公开版仍208。

本机PS24.0.1：双逻辑处理器／Below Normal完成117步、54个独立菜单轮次及151份系统采样，原生接收、按钮能力、可见内容帧、关闭及原文档恢复通过；157.35秒包含测试核对及闲置，不是实体按键延迟，也不是24.2.0提速对照。486项Python、40项前端、25套脚本、原生矩阵和冻结EXE启动／重启通过。24.2原生标量适配另有126组原能力算法对照、锁定／父组／变选／损坏数据和无DOM／无空闲模态检查；本机真实批量协议读回通过。前两次观察失败分别为内容帧观测缺失和后台外部点击干扰，均留证且资源恢复，不计为通过；已知测试文档仅经原所有者核对后关闭，未清除未知或重发修改。

208／UXP0.3.47：针对PS24.2.x逐属性DOM读取延迟，改用有界批量标量读取与新鲜身份核对，沿用原能力算法和写前校验；仅显式颜色元数据采用短时只读模态。自动测试补齐标准54次／持续180次原生菜单显示、请求／接收、按钮能力、内容帧和收起，记录心跳失鲜及最后菜单观测。需保存文档、正常关闭PS后更新内置UXP，再手动启动并确认实际0.3.47。

[使用说明和验证边界](https://github.com/mianxiu/151500px-menu/wiki/Stability-test)。PS24.2.0故障机仍待复测；实体Caps、UU远程及调色面板提前关闭未计为已修复。以下为此前版本记录。

## 207：一键自动稳定性测试

207／UXP0.3.46新增后台“运行状态 → 自动稳定性测试”：一键执行固定图层与增层序列、菜单新鲜读取、颜色／羽化确认与取消、一次撤销、多选和闲置后读取；自动保存并导出逐步耗时及CPU／频率／内存／磁盘采样。标准3轮，持续10轮，使用隔离临时文档，未知结果不重发。升级后请保存文档、正常关闭PS，在后台安装／更新内置UXP，再手动启动PS并核对实际0.3.46。

本机PS24.0.1已完成双逻辑处理器／Below Normal的116步标准测试，资源恢复；正常配置也完成116步及真实后台开始／禁用／导出检查。485项Python、40项前端、24套脚本和冻结EXE启动／重启通过。剪贴板尺寸读取增加串行保护及按序号缓存，修复后160次并发状态请求通过。接口测试不等于实体键鼠或故障机验收；两台Win11／i5-12400／UHD730持续退化及UU远程Caps双按仍未确认解决。

详见[操作与报告边界](docs/STABILITY-TEST.md)。以下206及更早条目为当时记录，不代表当前发行状态。

206／UXP45：修正慢图层读取与长期预览清理。大列表回退、成员核对及多选遍历现在分小批检查新请求／取消；保持同一套目标、父组、锁定、顺序和最终身份校验。插件确认开始读取后，菜单沿用该请求固定的30秒完成窗口，解决首份快照超过10秒时被菜单提前放弃的路径；未接收、关闭或旧会话不能延期，读取标记不能启用按钮，快照仍须在2秒新鲜度内。已确认结束且超出最近64项的预览进度／原生退出文件随原收据一起清理，未知及历史会话证据保留，不扫目录、不重发修改。

本机已构建并切换实际入口206，正常重启PS加载UXP0.3.45，分层副本恢复且原文件／配置／历史未知记录保留。476项Python、23套脚本和冻结EXE启动／重启通过；PS24.0.1双逻辑处理器／Below Normal的80次固定图层标色与增层操作全部完成并读回新鲜选择，三轮真实实时预览（低CPU确认／取消、正常确认）验证目标、两帧、取消恢复和一次撤销。256层／200多选只读测试确认旧请求取消后新请求完成（选层6060ms），低CPU／正常的真实原生接收均接受约99KB包。资源均恢复。这些是接口／窗口测试，不能替代实体Caps或故障机验收，也不宣称多选读取已经足够快。

这版需要实际加载UXP0.3.45：其他电脑保存文档并正常关闭PS，在206后台安装／更新内置插件，再手动启动PS核对版本。仅更新EXE无法获得读取及清理修正。当前公开Release仍205，206统一包为本地测试交付；两台Win11／i5-12400／UHD730的持续退化仍待原机验收，UU远程Caps双按未在本轮修复。

用户新增线索：故障时任务管理器CPU速度约1.25GHz，利用率和单核负载尚未提供。仅此不能确认限频或Win11根因；低负载／等待数据也会降频。应同时记录总利用率、逻辑处理器曲线、PS进程占用和频率，并对照卡顿前后。依据：[Intel低于基频的正常情况](https://www.intel.com/content/www/us/en/support/articles/000089082/processors.html)、[Intel建议结合单核与总负载判断](https://www.intel.com/content/www/us/en/support/articles/000090791/processors.html)。

205／UXP44为本机修正：修复合法的大图案目录会使菜单更新包超过旧64KB边界、导致已读到图层却仍保持禁用的问题。原生接收边界调整到256KB，覆盖当前受校验的编辑器目录；可选编辑数据超界时先保留新鲜的基本图层能力。会话、菜单轮次、选择身份、新鲜度、输入／焦点及运行中拒绝继续校验，确认命中和取消行为保持。 本轮未新增公开Release。

204／UXP44：修复PS24.0.0被实时预览版本条件排除的问题。该版本已可安装，但旧插件仅对24.0.1及之后的24.0.x报告独立预览能力，后台也有相同门槛，导致颜色／羽化不能实时生效。现将独立预览路径扩展到24.0.0，必须实际加载UXP44并报告对应能力；旧UXP43在24.0.0仍不会被强行启用。23.x仍保持兼容草稿，24.1+仍须实际提供官方重绘API，不在未知结果后改走另一通道。 本轮仅本机更新，不新增公开Release。

203／UXP43：打开后台及安装／更新插件后均不再自动启动 Photoshop，旧版自动启动设置不再生效。请自行打开 PS，或点击后台“启动 Photoshop”；手动启动的阶段反馈、忙碌拒绝与原未知请求只读核对保留。 本轮不新增公开Release。

203本机已构建并切换实际入口，469项Python、40项前端及冻结EXE启动／重启检查通过；双逻辑处理器／Below Normal下33项启动和插件管理回归通过，覆盖旧auto_start=true仍不自动启动、安装／更新不启动、手动启动及未知请求不重发。实际EXE、Windows版本、原生组件及嵌入资源一致；手动启动在已运行PS上返回“已运行”且会话保持。PS／UXP未重启，原稿、配置及旧未知记录保留；PS完全关闭后的冷启动场景尚未实机复测。本轮无新增公开Release。


202／UXP43为本机修正：保留延时切换中的配色tip锚点，分开色相／明度提示并移除空白误报；无新增公开Release。

201／UXP43为本机修正：悬停原按钮即可收起，无需点击；去掉虚线，保留说明文字与实线框。无新增公开Release。

200／UXP43为本机UI更新：展开／收起按钮增加说明文字、圆角虚线外框及同步命中；无新增公开Release。

199／UXP43为本机更新：面板改为点击原图标收起，取消移出确认导致的取色后误关闭；无新增公开Release。

v0.4.198本机版本（未新增公开Release）：按Adobe官方Manifest v5及实际API审计，最低安装／运行声明降为PS23.3.0（UXP6.0），清单／安装／启动／心跳／自检统一；实时预览能力范围保持独立。468回归、元数据迁移及本机24.0.1只读连接核验通过，新最低版本实机未验。依据与限制见[UXP加载说明](docs/UXP-LOADING.md)。

195／UXP43：修复切换填充／描边后调色面板突然收起。此前面板按当前内容高度重新贴底，切回较短的填充界面时顶部下移，将未移动的鼠标误判为离开；现在按可切换内容的最大高度确定顶部位置，切换通道及纯色／渐变／图案时顶部保持稳定，实际内容仍紧凑显示。切换通道不写PS、不确认；只有真正移出面板区域才按194规则返回普通菜单。

v0.4.195已构建并切换本机实际入口，Windows文件版本、服务版本及原生组件一致；沿用UXP43，无需重启已有PS。

旧布局已用原生输入回归复现：描边切回填充触发错误收起。修复后双逻辑处理器／Below Normal原生完整矩阵通过，新增22次连续通道／类型点击检查：顶部稳定、无隐式确认，真正离开仍只确认一次。仅核对当前浅灰主题的8类面板导出，未重跑四主题全套。后端执行／UXP／JSX未改，459项Python及三轮真实PS事务沿用194证据，不记成本次实测；实体键鼠手感及其他设备待确认。

194／UXP43：单图标hover展开调色，图标到面板的连接区域保持展开，移出整块区域返回普通菜单；普通HSV色条、统一取色器、全宽羽化／密度滑条。实时预览确认后再恢复普通菜单，Esc恢复／一次撤销保留；撤销改色后移动衔接，原四排序按钮保留。已有UXP43无需重启PS。

194验证：459项Python回归、双逻辑处理器／Below Normal原生输入／焦点／取消矩阵通过；悬停测试覆盖图标到面板的逐点移动、面板停留、移入羽化、离开返回、单次确认及旧会话拒绝。四主题32份面板渲染、12份进入／离开／预览中切换图、104份tooltip纹理核对通过，另核对标准HSV色条像素。前端40项沿用未改基线。

PS24.0.1三轮真实接口事务通过：低CPU及正常配置各一轮“确认并返回菜单”，核验最新值、一次确认、同一目标和一次撤销；低CPU渐变取消核验原内容／选层／历史恢复。另一次正常配置渐变检查因前台变化安全取消，未计通过；原终态保留，临时文档已备份后正常关闭。CPU资源恢复，1.psd保留，无新待核对请求。实体鼠标／Caps／Esc到画布目视及其他PS、真实办公低配仍待验收；双核限制不等同低内存或集显。

193／UXP43：实时改色后可直接点四个图层移动按钮，先确认颜色再移动，各自撤销；运行提示统一为同节奏转圈和真实阶段／计数。重复、异常及未知结果保护保持，无需重启已有PS／UXP43。

192／UXP43：色相条与饱和度／明度方块分开，四枚配色标记移到色条外，去掉星形强调色，tip靠近标记且只说明配色含义。沿用实时预览、Esc恢复、一次撤销与UXP43，无需重启已有PS。

191／UXP43：配色轨道简化为五点（主色、两枚邻近色、互补色、强调色），移除分裂互补／三色配色和对应命中；强调色提示说明互补色相与明暗反差。沿用190的实时预览中悬停提示；已有UXP43无需重载PS。 详情见[感知配色](docs/PERCEPTUAL-COLOR.md)。

## v0.4.190

修复颜色／羽化实时预览开始后悬停tip消失：只读提示按当前编辑面板是否仍可用显示，不再被“其他图层操作禁用”的条件一并关闭。其他操作、目标、输入与未知结果保护保持。

190／UXP43已切换实际入口，EXE及原生组件匹配；无需重启已有UXP43／PS。双逻辑处理器／Below Normal原生完整输入／焦点／取消矩阵及144个编辑中悬停场景通过，四主题32份普通菜单导出保持。172张悬停图逐张核对底板、文字像素及纹理边界，覆盖单层与批量蒙版、九个配色标记和编辑控件、两种字号、500／620逻辑单位高度及760／920宽度。

两轮PS24.0.1事务通过（低CPU取消恢复、正常确认一次撤销），核对内容／路径／顺序、原选层和资源恢复；无新未知请求，原稿、配置和历史未知记录保持。本次Python／前端／UXP执行逻辑未改，除应用版本外与189一致；Python452项及前端40项沿用已有未改基线，不冒称本次重新运行。实体鼠标／Caps／Esc到画布目视、其他PS和真实办公低配仍待对应验收。

## v0.4.189

用形状识别配色关系：主色大圆、邻近色小圆、互补色菱形、分裂互补色上／下三角、三色配色方形、强调／明暗对比色星形。九个标记仍同时显示，内部显示真实颜色，选中用蓝色轮廓强调。

189／UXP43已切换本机实际入口，EXE、原生组件与源资源匹配。452项Python回归、双逻辑处理器／Below Normal原生完整矩阵和四主题32份导出通过；原生检查包含九点独立命中、尖角可点、逐点拾取不跳色、拖动联动、静止不重复预览及既有输入／焦点／取消行为。PS24.0.1两轮接口事务核对渐变填充与描边、羽化／密度、取消恢复、一次撤销、原内容／路径／顺序与资源恢复，其中一轮双逻辑处理器／Below Normal、一轮正常配置。

本次执行端、UXP和前端未改，沿用UXP0.3.43，无需重启PS。原稿、设置及历史未知记录保持。实体鼠标／Caps／Esc到画布目视、其他PS与真实办公低配硬件仍待对应验收；原生模拟与PS接口测试不能替代这些结果。

## v0.4.188

预览脚本退出后恢复PS原生操作；未完全结束时继续保留图层列表点击保护和小运行提示。颜色编辑改为中央方块＋外围圆角色相轨道，九种配色点同显、主色点更大。

v0.4.188／UXP0.3.43已构建并切换本机实际入口，EXE及原生组件匹配。452项Python回归、40项前端、脚本模拟、双逻辑处理器／Below Normal原生完整矩阵及四主题32份原生导出通过。PS24.0.1六轮真实事务（低CPU四轮、正常两轮）核对确认一次撤销、取消恢复、选层／内容／路径／顺序及资源还原；包括128层确认及两次调用端暂失确认的故障注入。故障注入不改原收据、不重发；宿主退出后原生配置确认解除保护，插件新写入继续被拒绝，再仅读取原收据完成核对。原稿已备份并正常重载，历史未知记录及配置保持。

原生模拟输入和PS接口测试分别记录，未代替实体鼠标／Caps／Esc到画布目视与提示音验收；现代PS、真实办公i5／集显／低内存及Win10仍待对应设备验证。双核限制仅模拟CPU并发。128层收尾本轮约12.4秒，仍有等待，本次不宣称其首次读取已提速。

## v0.4.187

去掉配色模式按钮与独立配色色块，所有配色圆点同时显示在感知色环里。主色点直径18逻辑单位、辅助点9单位；主色、两枚邻近色、互补色、两枚分裂互补色、两枚三色配色及强调色共九点联动。 沿用UXP0.3.42，无需重启PS。436回归、40前端、双核原生交互、四主题32份导出及四轮PS事务通过；实体键鼠、其他PS与真实办公低配仍待验收。

## v0.4.186

新增OKLCH／Oklab感知配色色轮，拖动主色或配色圆点联动，提供邻近、互补、分裂互补、三色和强调色；右侧调整感知明度，下方色块点击应用。渐变条及PS实际渐变支持感知插值，保留实时预览、Esc取消恢复和一次撤销。 合并185的同排RGB／可输入Hex与自动#，内置插件更新为0.3.42，需要正常重载PS。186／UXP0.3.42。已在PS24.0.1完成双逻辑处理器／Below Normal的填充＋描边感知渐变确认、取消、仅改蒙版，以及正常配置对照；核对原生插值读回、目标／路径／顺序、恢复和一次撤销，资源已还原。436项回归、40项前端、双核原生交互与四主题24份导出通过。原生键鼠模拟与PS接口事务分开记录；实体Caps／鼠标到画布目视、其他PS版本、真实办公i5／集显仍待对应实机验收。

## v0.4.185

R／G／B使用共用外框的三段输入栏，Hex作为独立整体控件与RGB同排，复制图标内嵌在Hex右侧。保持原字体，按最长数值和Hex实际文字宽度测量面板；仅极窄工作区无法容纳时换行。Hex可直接编辑，固定显示#前缀，输入／粘贴带#或不带#的六位颜色均转为大写，复制按钮输出#RRGGBB。 保留184的图标分组；UXP仍为0.3.41，无需重启PS。验证范围见TODO。

## v0.4.184

按用户选择保留全图标并整理布局：顶部左侧为填充／描边，右侧为无、纯色、渐变、图案；用“无”替代孤立的启用勾选框。底部黑白、交换、形状外观复制／粘贴同排分组，交换只占一个图标按钮，不再独占整行。RGB、Hex及Hex复制仍相邻；颜色与羽化面板保持分开、无标题。 UXP仍为0.3.41，无需重启PS。原实时预览、Esc恢复和一次撤销保持；验证范围见TODO。

## v0.4.183

禁用图标使用更淡的主题灰色，与可点击图标拉开明暗差别；形状编辑器的禁用分段、复制／粘贴和Hex复制采用统一禁用前景色，禁用项不保留蓝色选中底。正常／hover颜色、布局和命中保持。 UXP仍为0.3.41，未改PS读写或实时预览事务。本机实际入口及验证记录见TODO。

## v0.4.182／UXP0.3.41 · 形状外观复制与图标面板

182／UXP41新增形状填充／描边完整外观复制、单层或1–128层批量粘贴，整批一次撤销；保留目标路径、羽化／密度、像素蒙版、效果和顺序。颜色与羽化面板取消常驻标题，操作改用同家族图标与悬停tip；羽化／密度支持双击数值输入，输入期间Tab不切填充类型。原有实时预览、Esc恢复和一次撤销保持。 434项后台／原生回归、20套脚本、四主题16渲染、9组真实PS复制／粘贴（低CPU6／正常3）、2项整批拒绝和2组实时预览确认／取消通过；128层低CPU渐变粘贴约7.67秒。已实际运行182／UXP41，原稿、配置、资源及历史未知记录保留。实体鼠标／Caps／画布视觉、真实办公低配和现代PS仍待对应验收。 [操作与范围](docs/SHAPE-PAINT-CLIPBOARD.md)。其他电脑须正常关闭PS后更新内置插件并重新启动，确认实际UXP41。

## v0.4.181／UXP0.3.40 · 128层首次预览读取加速

181／UXP40优化旧版独立预览的图层读取：8–128层在每次同步校验内使用新鲜原生图层树、描述符及祖先锁定读取，减少重复DOM访问；小批和超出原生树范围的文档保留原路径。PS24.0.1双逻辑处理器／Below Normal同会话样本，128层首次预览完成读回及重绘12.13→6.02秒，后续帧10.77→6.20秒。保持完整新鲜校验、实时预览、Esc取消恢复、一次撤销及收尾点击保护。428回归、19脚本套件、7项真实PS事务（低CPU6／正常1）、4项外部修改和4项选择保护通过。已加载UXP40时只更新主程序，无需重装插件或重启PS；初次菜单完整取样和跨硬件／现代PS视觉仍待优化及对应验收。 [操作与验证](docs/BATCH-MASKS.md)。

## v0.4.180／UXP0.3.40 · 收尾点击保护与持续运行状态

180／UXP40：预览关闭后，原确认／恢复仍在运行时暂时拦住本次图层列表点击，小转圈和真实阶段持续到确定终态、原生保护解除；结束立即放行新点击，不排队、不补点。保持实时预览、取消恢复和一次撤销。428回归、四主题16渲染、两个低CPU原生组件事务及一个正常执行端对照通过。用户本机原场景确认“不再响，提示结束后消失，选层正常”；该反馈不代表所有PS版本和硬件。已加载UXP40时只更新主程序，本轮未重启PS。[操作及验证范围](docs/PREVIEW-PROGRESS.md)。

## v0.4.177／UXP0.3.40 · 预览收尾的小转圈与阶段

177／UXP40：颜色／羽化／密度菜单关闭后，原确认或恢复仍在运行时立即显示小转圈和真实阶段，点击穿透、不抢焦点，原事务结束隐藏，完整菜单不弹回。保留实时预览、取消恢复和一次撤销。414回归、四主题16渲染及3次真实PS组件联合事务通过；未验收实体点击或声音，不能声称消除PS忙碌时的提示音。已加载UXP40时只需更新主程序，无需为本次修改重启PS。低CPU确认关闭后约172ms、取消恢复约1359ms；这些时间内PS仍可能拒绝原生选层。[操作与完整验证边界](docs/PREVIEW-PROGRESS.md)。

## v0.4.176／UXP0.3.40 · 选层专用路径与菜单唤出优先

176／UXP40：新增选层专用路径和批量选择ID读取，菜单原生查询移出窗口锁；同连接查询／关闭及时分发，忙碌重复操作明确拒绝、不积压。保持实时预览、取消恢复、一次撤销和关闭后不重弹。409回归、18脚本、108真实PS事务通过。双CPU16层单选174–232ms，128层多选转单选223–1023ms；128层首次预览13.66秒、完整编辑数据20.59秒，仍需等待。实体按键画布、真实低配及现代PS待验收。

Caps+W／S单选上下图层，Shift组合追加多选；目标、完整顺序、原内容及写后选择核验保持，不新增按键延迟。低CPU短批次、混合类型、样式／移动、8／128层蒙版及颜色确认／取消通过；最终服务同连接重复请求只执行一次。需要正常关闭PS后更新内置插件并重启确认UXP40。[操作、计时口径与完整限制](docs/CAPS-EXECUTION.md)。

## v0.4.175／UXP0.3.39 · 选层读取让行与关闭不重弹

上下选层到达时，菜单与后台图层读取在小批次之间让行；关闭菜单立即隐藏，后续运行／完成提示不重弹。保留准确目标、实时预览、取消恢复及一次撤销。大菜单基础操作先可用，已接受的完整只读取样可在有界窗口内继续完成；不延长修改请求有效期。

低CPU16层单选169–238ms，128层多选转单选678–1440ms；仍非所有场景即时。401回归、18脚本、105真实PS事务、4保护、过期回执与128层完整菜单检查通过。实体键鼠／真实低配／现代PS待验收。[操作、计时和限制](docs/CAPS-EXECUTION.md)。需要主程序175与实际加载UXP39；保存文档，正常关闭PS后在后台更新内置插件并重启确认。174未公开草稿由本版取代，标签及源码历史保留。

## v0.4.174未公开候选／UXP0.3.38 · 选层读取让行与关闭不重弹

菜单及后台图层读取在小批次之间为上下选层让行；过期未执行请求明确返回失败，保留目标新鲜校验和未知保护。关闭菜单立即隐藏，后续运行／完成提示不重弹；保留实时预览、取消恢复和一次撤销。包含173的细进度线及精简状态文字。

PS24.0.1双CPU测试：16层单选161–215ms；128层多选转单选656–1410ms，仍非即时。109项真实事务（83低CPU／26正常）、4保护检查、真实过期回执、400回归、18脚本套件及最终EXE通过。实体键鼠、真实低配与现代PS待验收；[操作、计时口径与限制](docs/CAPS-EXECUTION.md)。需要主程序174和实际加载UXP38；保存文档、正常关闭PS后更新内置插件并重启确认。

## v0.4.172／UXP0.3.37 · 缩短首次批量预览等待

旧版独立通道减少一次重复完整读取，写入前仍完整核对新鲜目标与内容。128层同会话双CPU短测首次预览22.22→12.59秒，等待减少约43%；后续约10.98秒，仍非即时响应。保留实时预览、取消恢复、一次撤销和阶段进度。

需要主程序172及实际加载UXP37；保存文档、正常关闭PS后更新内置插件，再启动确认版本。398回归、18脚本套件、8项真实PS事务、128层旧准备对照、64层写入中取消及8项保护检查通过。真实低配／现代PS和实体键鼠视觉待验收。[操作、计时口径及完整限制](docs/BATCH-MASKS.md)。

## v0.4.171／UXP0.3.36 · 原生批次加速多图层预览

旧版独立执行端8–128层使用每批最多16层的原生动作，缩短重复写入等待。128层双CPU短测后续两项调整18.52→10.69秒；首次准备仍慢。完整核验、实时预览、批次间取消恢复、一次撤销及阶段进度保持，临时动作按批清理。

实际入口171；398回归、18脚本套件、8项真实PS事务、另1项64层写入中取消及4项保护检查通过。UXP36无需重装。真实低配／现代PS和实体键鼠视觉待验收。[使用、数据及限制](docs/BATCH-MASKS.md)。

## v0.4.170／UXP0.3.36 · 低配批量预览读取优化

旧版独立执行端在每次新鲜读取后精确比较原生快照，减少路径／样式重复拆解和同一次读取内的重复DOM访问；选择、内容、顺序、锁定及写后核验保留。128层双核同会话短测首次27.38→24.25秒，下一次两项调整21.33→18.70秒，仍非即时响应。实时预览、取消恢复、一次撤销与真实进度保持；UXP36无需重装。

实际入口170；398回归、17脚本套件、最终EXE检查、8项真实PS事务及另1项刷新期间取消、4项保护检查通过。资源／文档／配置和历史记录保留；故障办公电脑、现代PS及实体键鼠视觉仍待验收。详见[批量蒙版](docs/BATCH-MASKS.md)。

## v0.4.169／UXP0.3.36 · 预览阶段进度

颜色、羽化与密度预览显示真实阶段、完成数和顺滑进度条；无法计量的原生批量／刷新／恢复使用往返动画。取消先等待当前步骤返回，再显示恢复和核验；再次关闭或外部焦点收起，不抢焦点、不重发。进度不参与操作成功判断，不增加PS读取，保留实时预览、取消恢复和一次撤销。

实际入口169／UXP36；398回归、16插件JS套件、四主题及生产显示路径通过，12项真实PS事务（低CPU10、正常2）和4项保护检查通过。原稿／配置／资源及历史记录保留。旧版PS128层首帧约30秒，仍非即时；现代宿主、故障办公电脑与实体Caps／鼠标视觉待验收。详见[预览进度](docs/PREVIEW-PROGRESS.md)。


v0.4.165／UXP0.3.32启用旧版独立预览；165发布时本机入口与该版本一致；当前本机入口为169。PS24.0.1完整通道15项真实事务通过（双逻辑处理器13项、正常资源2项），覆盖确认一次撤销、取消恢复、失联、1000px、蒙版单独修改、像素蒙版、已有描边、渐变、20秒连续更新与35秒保持。实体Caps／鼠标下的画布显示仍未验收：自动界面工具仍在MXC启动时失败；不据API回执宣称屏幕效果已通过；本轮按用户要求发布，保留此验收限制。现代宿主及故障办公电脑仍待对应实机验证。仅保留最新版公开Release，旧标签、源码历史及本地回退保留。

## v0.4.168（2026-10-18）

增加 2–128 层矢量蒙版批量羽化／密度；混合原值、只改实际调整项、单请求实时预览、取消恢复各层原值／选择、确认一次撤销。修复旧版历史回滚丢失多选；单帧内复用父组顺序读取，避免逐层重复扫描整批锁定。实际入口 168／UXP35；394 回归、16 份插件脚本、11 项真实 PS 事务（9 低 CPU、2 正常）及 4 项保护检查通过。大批量旧 PS 仍明显较慢，现代宿主／故障机及实体键鼠未验收；详见[批量蒙版](docs/BATCH-MASKS.md)。

## v0.4.167（2026-10-17）

167／UXP34已切换本机入口：直接Caps选层／Shift追加／样式复制粘贴合并一次请求，保留新鲜捕获、事务内校验和持久化收据；慢管理连接不再阻塞操作。5层同会话中位耗时低CPU182→159ms、正常177→143ms；120／200／300ms连续提交接受率本轮新旧相同，不宣称漏执行根治。137项真实PS事务通过（低CPU111、正常26），389后台／原生、15份脚本和最终EXE检查通过。实体键鼠与故障办公电脑仍待验收，详见[组合键执行](docs/CAPS-EXECUTION.md)。

## v0.4.166（本机验证版，未发布）

166／UXP33本机验证版已启用组合键请求优先与大列表Caps事务批量结构读取；当时正式Release为165。75项真实PS事务通过，其中CPU受限59项、正常16项；小文档耗时基本持平，实体连续按键和故障办公电脑仍待验收。 保留忙碌拒绝、目标／顺序／数量／结果校验和未知结果保护。381后台、15份插件脚本、最终EXE启动／重启通过；Wiki说明见[组合键执行](https://github.com/mianxiu/151500px-menu/wiki/Caps-execution)。

## v0.4.165（2026-10-17）

旧PS24.0.1的预览改为独立执行，UXP不进入嵌套模态；保留最新值合并、租约取消、目标／样式及路径／像素蒙版／父组顺序核验、一次撤销和未知结果不重发。修正旧脚本单位、蒙版属性分开写入和嵌套三元类型误判。健康发布者持续续约，不额外设置两分钟截止。

381后台、40前端、15份脚本、55组预览模拟、最终EXE及实际原生四主题通过；实际入口165／内置安装加载UXP32及资源匹配。完整通道15项真实事务（CPU受限13、正常2）、独立引擎8项通过，含20秒连续变化及35秒保持。屏幕工具仍报MXC0x80070020，实体画布／鼠标验收及现代／故障机待完成；按用户本轮要求发布165，限制保留。见[旧版预览](docs/LEGACY-PREVIEW.md)。

## v0.4.164（本机候选，未发布）

增加版本变化后的自动只读自检、异常脱敏留证与后台提示／导出／已读，复用已有状态，稳定6秒后检查、忙碌推迟，不额外查询或写入PS。报告异步保存，保留20份，原未知请求保护保持；未知格式与写盘失败不阻断正常状态推送。修正交互结果读取顺序：先核验匹配请求的已持久化终态，再判断宿主是否退出，缺终态仍未知且不重发。

373后台、40前端、13份插件脚本、四主题／英文界面及最终EXE启动／重启通过。最终实际入口／dist／原生及前端资源匹配、UXP31正常加载，实际报告导出与已读跨重启保持；低CPU／正常各6项真实草稿提交、一次撤销和过期目标拒绝通过，资源、前台与用户文档恢复。这不替代实时预览验收。MXC故障在无本项目插件时仍复现，已准备同权限elevated替代配置，桌面界面工具待重启Codex验证。旧版实时预览未完成、现代路径无对应本机宿主，不发布；正式Release仍159。详见[自检说明](docs/VERSION-HEALTH.md)。

## v0.4.163（本机候选，未发布）

按PS版本和实际接口能力选择预览通道：24.1+官方重绘API路径，旧版暂时使用确认后单次提交的兼容草稿；移除UXP事务内嵌套JSX刷新的危险路径。旧PS仍有脚本重绘能力，旧版实时预览另需独立执行方案，草稿只是保护措施，不算实现用户要求。保留目标核验、未知结果不重发与原历史记录。

351后台、37未变前端、13份插件脚本（51组事务）、原生四主题和EXE检查通过；已核验实际入口／组件并正常加载UXP31，尚无本候选调色与蒙版实机验收。原请求未核对，经用户本次明确许可结束旧空PS进程，保留记录，新会话正常退出通过；界面工具独立故障仍待定位，当前PS／服务关闭；不宣布全版本稳定，不发布。详见[验证状态](docs/MASK-PREVIEW.md)。

## v0.4.162（本机候选，未发布）

减少预览中的无关同级／预设读取，控制文件读取有界并复用在途请求，保留目标与原内容核验。修复真实PS模态异常重建丢失未知回滚标记、重复提交／回滚历史及旧误分类失败记录解除保护的问题；独立执行阶段仅记本地I/O，不冒充新鲜选择或终态。

347后台、37前端、13份插件脚本含49组预览模拟，以及最终EXE启动／重启、实际原生四主题通过。真实PS24.0.1低CPU已有11项事务及连续改色短项通过，但后续带阶段记录的连续预览明确停在旧版app.refresh等待，官方取消后仍无终态，资源已恢复、原记录保留。官方重绘API最低24.1，本机无对应宿主，完整稳定性与本修订实体画布验收未完成。详细状态见[Wiki实时预览](https://github.com/mianxiu/151500px-menu/wiki/Mask-preview)，不能以模拟测试替代交付。

## v0.4.160（本机候选，未正式发布）

## 160：预览刷新修正，画布目视待验收

用户反馈159调整参数时画布没有实时变化。此前事务测试证明了预览参数已写入，不能证明画布已经刷新。160／UXP27在每批实际变化的颜色与蒙版写入后，等待一次 `batchPlay` 的 `immediateRedraw:true` 刷新，再发布预览回执；数值不变不重复刷新。刷新仅读取当前层ID并核对目标，不切换焦点／选择，不拆分历史；取消回滚后也刷新恢复画面。仍共用一个事务、取消恢复与一次撤销。颜色写入采用silent错误模式，失败返回插件处理，避免原生错误提示阻塞。

Adobe接口说明：[batchPlay刷新选项](https://developer.adobe.com/photoshop/uxp/2022/ps-reference/media/batchplay)。未使用只在PS26新增、主要针对图层等面板的 `app.updateUI`，保持PS24.0.1最低范围。

340后台、37前端、13份插件脚本（36组预览事务）、原生自测与最终EXE启动／重启通过。真实PS低CPU和正常对照分别记录刷新回执、取消恢复与一次撤销；回执只证明刷新API完成，不冒充屏幕截图或实体鼠标验收。Windows界面工具仍在初始化时报0x80070020，画布随拖动变化须目视确认；确认前不标记此故障已实机解决，不发布160正式Release。

## v0.4.159（2026-10-17）

颜色在上、羽化／密度在下拆成两个独立面板，同宽、6单位间隔，各自命中；中间空隙松键取消。共享实时预览、取消恢复与一次撤销，普通填充不显示蒙版面板，圆环和基本操作锚点保持。UXP26统一使用shapeStyle修改矢量目标颜色，修复158填充Set不可用；旧请求只据匹配终态结束，没有重发。未保存文档先另存恢复副本后正常重载。

340后台、37前端、13份插件脚本（30组预览事务）、实际组件四主题与32份两字号／四内容预览、最终EXE启动／重启通过。真实PS24.0.1颜色低CPU31项／正常8项、蒙版低CPU10项／正常6项，再加实际恢复文档独立副本低CPU2项，共57项事务通过；取消恢复、末值、路径／独立像素蒙版和一次撤销分别核验。 本机159实际入口、dist及菜单／热键资源与源码一致，内置／安装／加载UXP26已匹配；原文档与配置保留。仅限制PS为两个逻辑处理器／Below Normal，不模拟低内存或集显。实体Caps／鼠标到屏幕流畅度、跨DPI及故障电脑仍待验收；原生模拟输入与真实文档事务不代替实体视觉验收。

正式ZIP／SHA256与最新备用清单匿名下载校验、最终冻结更新器强制API403实网回退、Wiki八页及首页／图片匿名核验通过。GitHub发行页仅保留159；旧158 Release／附件已清理，全部标签及本地旧EXE／配置／发行包保留。

## v0.4.158（2026-10-17）

填充／描边、渐变色标与羽化／密度共用实时预览：拖动时更新PS，取消恢复全部原值，确认一次撤销。选择通道／色标、复制Hex不写PS；普通填充保留原类型，其他任务不排队。单请求最新值合并、变化通道写入、原始属性保留、写前签名／身份校验与终态持久化保持；旧插件在提交前拒绝，需正常重载UXP0.3.25。详见[操作](docs/MASK-PREVIEW.md)。

340后台、37前端、13份插件脚本（含30组实时预览事务）、原生四主题生产显示／命中／输入／取消与最终EXE启动／重启通过。最终UXP25在真实PS24.0.1通过颜色低CPU27项／正常8项及蒙版低CPU10项／正常6项，共51项事务；取消恢复、一次撤销、末值、交叉编辑、普通纯色／渐变、路径／像素蒙版和未编辑属性保留分别核验。 本机实际入口／dist及原生组件、内置／安装／加载UXP25匹配，PS原文档和配置保留。CPU限制为两个逻辑处理器与Below Normal，分批操作并恢复原资源；不是低内存或集显模拟。实体Caps／鼠标到画布流畅度、跨DPI和故障i5／PS24.2／Win10 PS2024仍待对应环境验收；无合成键鼠，不把属性读回或原生自测当作实体视觉结果。

正式ZIP／SHA256与最新备用清单匿名下载校验、最终冻结更新器强制API403实网回退、Wiki八页及首页／图片匿名核验通过。GitHub发行页仅保留158；旧157 Release／附件已清理，全部标签及本地旧EXE／配置／发行包保留。

## v0.4.157（2026-10-17）

形状羽化／密度拖动实时预览，取消恢复原值，确认后一次撤销；可与本地填充／描边草稿在同一历史事务确认。一个持久化UXP请求，最新值合并、不排队；焦点离开／关闭菜单／租约失效取消，未知结果只核对原请求。RGB8／16位单选未锁定矢量形状，普通填充、像素蒙版与路径范围保持。需安装并正常重启加载UXP0.3.24，详见[说明](docs/MASK-PREVIEW.md)。 预览与普通草稿确认共用原生菜单的既有前台授权，确认后正常返回PS；该授权仅给自己的后台，不放宽其他应用焦点。

340后台、37前端、13份插件脚本（含15组预览事务）、原生生产显示／命中自测通过；最终UXP24在受限CPU真实PS24.0.1的10项及正常资源6项对照通过，包括持续拖动、取消、合并改色、末值、6秒停留、通信租约失效、1000px／0%边界与一次撤销。原文档、主屏前台与资源恢复已核验；这些是协议／渲染自测和真实文档事务，实体Caps／鼠标、跨DPI、真实低内存／集显及故障电脑仍未验收，不据此承诺所有配置流畅度。

157本机实际入口及dist EXE已匹配，UXP24内置／安装／加载一致；另有同一UXP24的19项既有调色受限CPU回归和实际打包菜单组件四主题自测通过。只读界面工具初始化仍为0x80070020，实体键鼠与画布流畅度未标验收。

公开ZIP／SHA256／最新备用清单匿名下载、最终冻结更新器API403回退实网下载与校验、Wiki公开正文已核验。发行页仅157；155旧Release与156未公开草稿已清理，Git标签／源码及155稳定回退和156候选回退均保留。

## v0.4.155（2026-10-17）

后台“菜单设置 → 快捷键”采用组合键／触发键两个下拉，保留现有绑定和后台校验。未绑定可停用图层操作，唤出／收起必填，未完成或重复组合不能保存；支持保存立即生效、重载保留与放弃修改。沿用四主题、字体和控件，窄窗口单列；没有恢复上下移动键，也不更改Tab默认绑定。UXP23及原生菜单／热键代码不变，无需重启PS。

333后台、37前端、1664种前后端解析对照通过；双逻辑处理器、较低优先级的隔离无窗口浏览器验证选择／冲突／未完成／保存重载／放弃／未绑定／四主题／窄窗口，最终EXE烟雾和重启通过。实际155入口、HTTP／内置前端和14项原绑定匹配，PS进程／文档／配置及主屏焦点保持。实体Windows下拉、Caps键鼠和故障低配电脑仍未验收，浏览器软件渲染不当作PS集显实测。[使用说明](docs/SHORTCUTS.md)，Wiki已同步并匿名核验。公开ZIP／SHA256／备用清单匿名下载和最终冻结更新器API403回退实网通过，发行页仅155；旧标签、源码历史及154本地回退保留。

## v0.4.154（2026-10-17）

已打开的图层菜单确认成功后勾号显示约450ms，使用新的选择请求恢复完整菜单并固定，轮换会话和清空旧命中；关闭／外部应用不弹出，忙碌／失败／未知结果／输入及按住键鼠不恢复。原按下展开、布局和执行校验保持，UXP23无需重载。另提供源码副屏低干扰测试工具，支持临时双逻辑处理器、较低优先级及有界资源恢复；不是后台新按钮。

实际154入口／dist／原生组件已核验；333后台、33前端、12份插件、最终EXE烟雾／重启及副屏原生API自测通过。真实PS受限CPU的153九项、154三项通过，154后续因前台变化安全停止并恢复资源，未报完整三批通过。PS进程、文档、配置及Chrome焦点保持；视频掉帧、实体键鼠及故障机仍未验收。Codex窗口工具本身0x80070020未修复，项目Win32定位工具可用。说明见[完成恢复](docs/MENU-RECOVERY.md)及[低干扰测试](docs/QUIET-TESTING.md)。公开ZIP／SHA256／备用清单匿名下载、最终冻结更新器API403实网回退和Wiki正文核验通过，发行页仅154；全部旧Git标签和153本地回退保留。

## v0.4.153（2026-10-17）

创建前整树按大小分流：32节点内保留DOM，大树在同一modal中有界multiGet，原生完整性／前缀校验，失败或超范围回退。写后新鲜DOM核验、原生位置、一次撤销、未知结果保护及菜单实时刷新保留。实际153／UXP23及组件已匹配，真实PS多类型／大文档事务与完整连续创建基准通过；范围与数据见[创建树优化](docs/CREATION-TREES.md)，Wiki同步更新，实体键鼠及故障机仍待实测。

153已完成公开统一ZIP／SHA256／备用清单匿名下载、最终EXE内更新器API403备用路径实网校验及Wiki正文核验。发行页仅153；152 Git标签、源码历史和本地回退保留。

## v0.4.152（2026-10-17）

152／UXP22继续优化首次未命中的中部定位：大列表先用有上限的原生ID批量查询建立候选位置，再由新鲜DOM集合核对精确ID并重读能力；小列表、端点和已有提示不增加原生查询。异常或超出范围时回退原查找，保持目标、实时性与单次执行保护。更新后需正常重启加载UXP22，详见[Wiki](https://github.com/mianxiu/151500px-menu/wiki/Layer-performance)。

同机冷样本100／300层中部单选中位168.5→97／414.5→120ms；300层中部多选433.5→197ms。暖读取基本持平，首次样本与151暖路径数据不混用。330后台、33前端、12份插件、最终EXE烟雾／重启与原生自测通过；实际152／UXP22的生产读取、自然刷新、标签／选层／排序／创建／形状编辑及一次撤销回归通过。实体键鼠、故障机与超范围文档仍单列。

152统一包／SHA256／备用清单匿名下载及最终EXE更新器API403备用路径实网校验通过；Wiki公开正文已核验，发行页仅152，151源码标签与本地回退保留。

## v0.4.151（2026-10-17）

151／UXP21优化大文档中部的重复图层读取：位置提示必须在本次新鲜同级集合中核对精确ID，失效立即回退原扫描；不复用旧图层状态、不放慢刷新。原目标／锁定／事务读回、一次撤销及未知结果不重发保持。需更新主程序并正常重启加载UXP21；详见[图层读取与执行优化](https://github.com/mianxiu/151500px-menu/wiki/Layer-performance)。

同会话成对100／300层中部重复读取中位175.5→56／418→58.5ms；首次未命中仍原扫描。修复提交前心跳短暂空JSON，正常零等待、只读有界重读，不重发操作。330后台、26前端、12份插件脚本、最终EXE与原生自测通过；最终151／21真实PS读取／自然刷新、标签／选择／排序／创建／调色及一次撤销回归通过。实体键鼠与故障机未验收。

151统一包／SHA256／备用清单匿名下载及最终EXE更新器API403备用路径实网校验通过；Wiki公开正文已核验，发行页仅151，150源码标签与本地回退保留。

## v0.4.150（2026-10-17）

形状颜色面板底部新增矢量蒙版「羽化」0–1000px与「密度」0–100%滑条，本地草稿、松Caps单次提交；与改色可共用一次撤销，仅改蒙版不写颜色／描边，独立像素蒙版与路径保持。仅对合格形状补充读取，普通填充不显示，旧蒙版状态／旧目标／旧插件拒绝。149立即展开保留。

327后台、21前端、实际原生组件命中／取消／生产显示自测、最终EXE烟雾／重启及16主题／类型导出通过；实际150／UXP20，本机真实PS24.0.1数值独立读回、边界、合并改色、一次撤销及旧revision拒绝通过。UXP20已正常重启加载、已保存文档重开。实体键鼠滑条与故障机仍待验收。其他电脑需更新并正常重启加载UXP20。

150统一包及备用清单匿名下载、最终EXE内更新器强制API403后的真实下载／校验通过；发行页仅150，Git标签与149本地回退保留。

## v0.4.149（2026-10-17）

恢复Caps按下立即展开，移除为组合键防闪现引入的220ms等待；仅合并已入队事件，第二键稍晚到达时可能闪现。短按固定／长按松键判定保留。图层文件发布交由已有图层线程、窗口锁外单次执行，菜单显示后等待新鲜能力；关闭／重开／到期保护与目标校验保持。

325后台、21前端、原生与最终EXE烟雾／重启通过。生产输出线程各20次队列到管道中位229.29→0.67ms，不等于屏幕延迟；实际149和原生组件匹配，PS进程／文档／配置保持。最终EXE代码与真实UXP只读基础／完整响应联通，GUI／范围为夹具；实体工具0x80070020不可用，真实按键与屏幕显示未验收。UXP仍19，已有19无需重启PS；148图层读取优化保留。

149统一包及备用清单匿名下载、最终EXE内更新器强制API403后的真实下载／校验通过；发行页仅149，Git标签与148本地回退保留。

## v0.4.148（2026-10-16）

图层快照使用新鲜同级集合并按需构造DOM对象，单次快照复用，保留全部目标／能力校验；小列表／多数选择沿用原路径。100／300层中部同宿主成对中位286→168／772.5→415.5ms，顶部／底部大幅减少无关对象构造；510次真实字段一致。UXP0.3.19，轮询／刷新／新鲜度和capture后事务保持；Windows读取请求共享冲突有界重试同一未接受发布，不重发任务或延长到期。

322后台、21前端、最终EXE烟雾／重启通过，实际148／UXP19与组件匹配；正式生产读取、25次自然刷新、类型／标签／排序／选择、10次连续创建、调色读回／一次撤销和旧目标拒绝通过。故障i5／PS24.2与实体键鼠未验收；另一台Win10／PS25.5加载复测仍待完成。主程序更新后需加载UXP19并正常重启PS，才能获得读取优化。

148统一包及备用清单匿名下载、最终EXE内更新器强制API403后的真实下载／校验通过；发行页仅148，Git标签与147本地回退保留。

## v0.4.147（2026-10-16）

修复已有用户PluginsInfo索引遗漏本插件时PS不扫描用户External的问题，Windows加载路径使用反斜杠；安装、名称语言、卸载和回退只维护本插件条目，保留其他插件。没有索引时保留目录扫描，损坏／重复／冲突不覆盖。后台显示登记状态并提供主动修复，默认跟随更新支持同版本补登记，尊重禁用与操作保护。UXP执行代码保持0.3.18。320后台、14前端、最终EXE烟雾／重启通过；实际入口／dist147、组件一致；真实PS24.0.1复现失败、两个插件并存加载、生产自动／手动修复、重启恢复及标签写入读回／一次撤销通过。故障Win10／PS25.5和实体后台按钮／四主题尚需验收。

147统一包及备用清单匿名下载、最终EXE内更新器强制API403后的真实下载／校验通过；发行页仅147，Git标签及146本地回退保留。

## v0.4.146（2026-10-16）

后台统一综合／菜单与快捷键／UXP安装加载／运行与图层读取检测，一份JSON导出进度、组件结果、当前宿主加载日志、已有读取／任务耗时、更新状态及实际GPU／CPU模式；单项失败保留其余结果。两份PowerShell工具内置EXE及统一ZIP，加载线索不冒充根因，运行部分排除文档名／凭据／原始错误，不向PS提交请求。305后台、14前端、最终EXE烟雾和实际146四范围API采集／导出通过；实际入口／dist及组件哈希一致，PS进程、文档和配置保持；UXP仍18，无需重启PS。实体后台界面及故障机验收未完成，读取算法未替换。

146正式包及备用清单匿名下载、最终EXE内更新器强制API403后的真实下载／校验通过，发行页仅146，Git标签和145本地回退保留。

## v0.4.145（2026-10-16）

快速Caps组合键跳过菜单，单独短按松开固定、长按220ms／鼠标手势展开；组合键执行不等待意图阈值。F5转换当前选择为智能对象，已是单个智能对象时保持不变；固定目标、原生转换、类型／选择／其他图层顺序读回和一次撤销保护。内置UXP0.3.18。300后台、13前端、生产热键事件管道、最终EXE及真实PS24.0.1转换验收通过，实体键鼠与闪现视觉单列待确认。

145公开ZIP、SHA256和备用清单匿名下载核验通过，最终EXE内更新器强制API403后真实下载／校验通过；仅保留145，远程Git标签核对不变，144本地回退保留。

## v0.4.144（2026-10-16）

图层基础操作与颜色读取分阶段返回，移除空闲矢量／图案读取并按耗时限频；只读菜单请求延长到10秒，执行前目标、选择和样式校验保留。GitHub API受限时使用同仓库Release更新清单，提供可理解的网络失败信息。内置UXP0.3.17。297后台、13前端、原生和EXE验收通过，本机真实PS24.0.1连续选层、35秒颜色草稿应用与一次撤销通过；i5集显／PS24.2与实体长按松键待验收。发行页后续只保留最新版，保留Git标签和本地回退。

## v0.4.143（2026-10-16，历史已发布）

UXP0.3.16：Caps+W／S从冻结活动层单选上下图层，Shift组合保留选区并向边缘追加；完成前同步选择。291后台、13前端、原生及最终EXE检查，真实PS普通／组内／多选和生产API读回通过。Tab拦截仅做隔离测试，用户要求保持当前绑定；完整实体组合键矩阵待验收。

## v0.4.142（2026-10-16，历史已发布）

图层菜单上方统一置顶／置底／上移／下移四段图文，底部c/v/f/w/s；移除Ctrl+Caps+W／S及菜单内Ctrl+W／S移动绑定，旧配置归零。宽调色菜单非对称空间分配，使中心尽量靠近触发鼠标。289后台、13前端、原生／四主题／EXE检查通过；实体布局、鼠标锚点和完整取消矩阵待确认。内置UXP0.3.14。

## v0.4.141（2026-10-15）

内置诊断增加后台及PS前方不抢焦点的倒计时，真实采样进度与完成后导出提示。提示点击穿透，仅主动诊断时运行，不发送PS操作。287项后台、13项前端、EXE启动／重启及实际后台诊断导出通过；实际入口141，UXP保持0.3.14，无需重装。PS25／RDP实体显示待确认。

## v0.4.139（2026-10-15已发布）

公开Latest139，附件匿名下载及138更新器检查／下载／校验通过；实际入口139，282项后台与最终EXE烟雾通过，PS／配置保持。诊断期间记录自定义菜单触发键（含Shift+Z）的原生决定及摘要，固定队列、限时35秒并在采集后关闭；正常按键路由／激活保护保持。左右Shift、松键顺序／重复／范围保护自测及真实热键进程采集通过，测试配置与自建窗口自动清理。PS25机器未直接控制，实际触发原因仍待该机事件；屏幕捕获不完整，不作为实体视觉通过。UXP保持14，无需重新安装。


## v0.4.138（2026-10-15已发布）

公开Latest138，ZIP及SHA256匿名下载核验通过；137生产更新器隔离检查／下载／校验138通过。实际入口138与组件哈希一致，PS进程／文档／配置保持，280项回归与最终EXE烟雾通过。依据PS25.5.1实际诊断补齐空标签图层面板的独立完整控件ID签名，保留PS24、输入保护、画布及弹窗限制。此修复针对面板分流；Shift+Z完全不唤出的独立问题仍待同机原生按键日志核对。UXP保持0.3.14，无需重装插件。


## v0.4.137（2026-10-15已发布）

[历史源码标签](https://github.com/mianxiu/151500px-menu/tree/v0.4.137)已设为Latest，统一包及SHA256已匿名下载核验。旧版136生产更新器隔离检查／下载／校验137通过，未重复安装。后台内置只读菜单诊断与报告导出，随EXE更新；UXP安装默认跟随较新内置版，在PS正常关闭并通过busy／未知结果等保护后自动安装，复用备份、归属及凭据校验。主动回退／卸载停止跟随，不自动降级，不自动关闭PS；失败限制重试。279项后台、12项前端、最终EXE烟雾以及实际后台诊断／导出／设置保存通过；临时真实插件目录13→14与回退、凭据保持通过。实际入口137，UXP14，PS进程和文档保持。PS25实机故障仍待该机报告定位；完整实体输入／主题矩阵未验收。


## v0.4.136（2026-10-15已发布）

[历史源码标签](https://github.com/mianxiu/151500px-menu/tree/v0.4.136)：Windows x64统一离线包，内置UXP0.3.14，最低PS24.0.1；源码及标签已推送。已设为Latest，ZIP及SHA256公开附件匿名下载核验通过。生产更新器以隔离133状态检查／下载／校验136通过，未安装或修改运行服务。

继承135通用菜单移除排序／逐层移动及空标签原生ID识别补强；修正收紧c/v/f/w/s分段后tooltip的分组边界，不引用被移除的Ctrl+w/s按钮。272项后台（包含原生完整自测）与四主题通用栏／提示预览通过；新电脑PS25.5.1控件ID及实体效果仍待确认。发行后本机实际入口已切换136：原F通过原生Cancel按钮取消并核对同一请求终态，未重发；配置与组件哈希核验通过。PS正常重启、UXP14重连、两份已保存文档重开通过；真实样式窗口等待50秒、重复拒绝、取消及随后标签操作通过，六种Caps命令／一次撤销／旧目标拒绝复测通过。完整实体Caps手势及新机矩阵仍待完成。134／135为此前中间草稿。

## v0.4.135（候选，未切换运行／发布）

通用菜单移除全部移动图层入口及其隐藏命中／菜单按键触发，底部保留c/v/f/w/s并收紧分段组；图层菜单的排序和逐层移动保留，独立PS组合键保持。新增无文字标签时的完整原生控件ID签名，既不只凭窗口类／数量识别，也不增加PS查询／输入法切换；新电脑PS25.5.1控件ID及实体效果待确认。272项后台、原生生产显示／取消矩阵及通用／图层四主题预览通过；原F请求仍待最终记录，实际后台未切换，公开Latest133及134草稿保持，134草稿不包含135新增内容。

## v0.4.134（发行准备，未发布）

源码、标签及当时的Release草稿（后已清理）已推送；统一包与SHA256远端校验通过。草稿需仓库写入权限查看，尚未替换公开Latest133；原F请求结果待确认，实际运行入口未切换。

参考Caps快捷键与底部字母分段操作栏：C/V复制粘贴图层样式、F原生图层样式、W/S上下选层、Ctrl+W/S上下移动一层。支持菜单内直接字母及Caps组合，颜色标签保留色块；后台默认冲突迁移，自定义保留。图层菜单每次单独只读确认当前选择与形状颜色，避免快速切层漏掉调色面板；旧代次／身份响应不能改目标，修改前校验、一次撤销及未知结果不重发保持。269项后台、12项前端／脚本与原生自测、真实PS六种命令／一次撤销／旧目标拒绝及24次交替选择通过；F窗口与完整实体矩阵单独核验。UXP0.3.14，最低PS24.0.1。自动ENG仍未开启，先完成评估与只读观察。

中文面板补强：规范化全角标点、助记键及不可见字符，识别同一PS工作区拥有的浮动OWL.Dock，使用最近Palette签名；输入与未知面板仍保守保护。PS25.5.1中文新机反馈“通用操作”，具体控件签名与修复效果待该机确认；未把回归自测作为跨机实机通过。统一包附tools/inspect-panels.ps1，无需Python的只读诊断，仅输出白名单控件标签和版本。候选EXE已通过烟雾，但实际运行切换及正式公开发布仍等待原F任务终态。

## v0.4.133（2026-10-15已发布）

[历史源码标签](https://github.com/mianxiu/151500px-menu/tree/v0.4.133)已设为Latest，统一包及SHA256已匿名下载核验，生产更新器在隔离120版本状态下检查／下载／校验133通过；未再次安装。

后台跟随PS四主题，与原生菜单统一中性色、蓝色hover／选中、文字层级、4px圆角、输入及按钮留白；页签使用分段外框。主题复用状态心跳，断线保留，不增加PS查询。六页导航、草稿和中英文保持。260项后台／8项前端及72个隔离渲染页面检查通过，实际入口及资源核对，PS文档与配置保留；用户确认“配色与排版正常”，完整实体主题／窄窗口矩阵仍待核验。渐变条样式继续等待用户方案，UXP保持0.3.13。

## v0.4.132（本地构建，未公开发布）

渐变节点下拉／百分比输入替换为连续渐变条和可拖动色标。点选节点后调整其RGB／Hex，拖动色标限制在相邻节点之间；本地草稿、实时目标校验、一次撤销和未知结果不重发保持。共享131控件主题／字体／留白。260项回归、原生控件拖动及四主题／三字号通过，实体渐变交互待确认；UXP仍0.3.13，更新后端与菜单、不重启PS。

## v0.4.131（本地构建，未公开发布）

调色面板复用菜单面板正文字体，统一24行高、6面板留白／行距、9输入文字内边距和4圆角，按内容收紧高度。形状／填充支持与GPU／CPU选择保持130逻辑；更新后台与原生组件，不重启PS；用户实机确认“样式与操作都正常”，调色留白／字体、复制、应用与取消通过。

## v0.4.130（本地构建，未公开发布）

调色面板支持图层面板内单选形状／填充层，文字与基本操作统一PS字号95%。普通填充层编辑已有纯色／渐变／图案内容，保留原生类型，不提供描边／交换；写后核对身份与蒙版／顺序并保留一次撤销。后端菜单范围及失效目标保护保持，未知请求只核对原记录。

后台加入自动／GPU优先／CPU WARP渲染选择和实际设备信息，默认自动硬件优先；菜单隐藏时切换，不重启PS。260项后台／6项前端、四主题／三字号原生矩阵及13项真实PS写入／保护通过；实际入口130／UXP0.3.13。新字号／普通填充交互的实体确认待完成，短期性能与设备重建对照不代表长期兼容性。

- 新增docs/UI-GUIDE.md并由AGENTS默认引用；颜色控件统一行高／内距／间距／圆角／边框，缩小勾选标记。
- Hex一键复制当前纯色／渐变节点，标准大写#RRGGBB、固定宽度反馈、剪贴板读回核对；不修改草稿或PS，不增加撤销。颜色面板只在图层面板，后端提交同步范围保护。
- 257项回归、四主题渲染、9项真实PS颜色事务／一次撤销／目标保护通过，用户确认“样式、复制和分流都正常”。只更新后台，PS进程／文档与配置保留，UXP0.3.12保持。
- 性能分开测量缓存校验、原生CPU绘制、强制读取及完整提交，记录于PERFORMANCE.md；完整实体焦点／输入矩阵仍待验收，公开Latest仍120。

# v0.4.127（本地构建，未发布）

- 应用品牌采用用户提供EXE的手写PS／MENU风格：PS轮廓矢量化，AHK换同笔触MENU，角标A换M，保留深蓝和蓝紫配色；提供可编辑几何／SVG及来源，统一PNG／9尺寸ICO。
- 更新后台Logo、浏览器图标、EXE、窗口和托盘；资源标记更新，旧后台页面需刷新。保留126形状颜色面板、UXP0.3.12、菜单及状态查询逻辑；无需重启PS。
- 前端6项、图标／服务7项、最终EXE烟雾与资源哈希验证；任务栏实体外观未截图验收。当前为本地统一包，公开Latest仍120。

# v0.4.126（本地构建，未发布）

- UXP0.3.12矢量颜色面板：单选未锁定RGB 8／16位形状，纯色／渐变／本机图案，填充／描边、RGB／Hex、现有渐变节点及位置、黑白、描边宽度和交换。Tab切换类型；保留原环绕控件位置、主题和125无JSX状态查询。
- 编辑仅为本地草稿，长按后在颜色面板松键／固定后二次Caps提交一次；取消不修改。应用前核验身份和样式版本，修改后核验颜色、矢量身份、顺序，一次撤销；失败回滚、未知结果不重发。
- 255项回归、四主题原生预览、颜色事务／热键／生产窗口显示自测，以及真实PS纯色、渐变、图案、一次撤销和失效目标拒绝通过。用户实机确认颜色面板显示、应用和取消正常；完整输入／焦点矩阵仍待验收，公开Latest仍120。

# v0.4.125（本地构建，未发布）

- UXP0.3.11心跳只读传递主题／字号／文档，取消状态路径定时JSX，未就绪回退也不执行脚本。124指针策略保留，124后续症状复测失败由本版继续修复。
- 实际125与插件0.3.11已加载，文档恢复副本保存重开、配置保留；250项回归、四主题／三字号测试、EXE烟雾、十次真实连续创建通过。用户最新确认“不再闪动”。状态读取中位156.649→2.173ms；创建单轮合计2522.19ms，无配对旧版创建比例。
- 矢量颜色面板正在实施，未包含已交付功能；公开Latest仍120。

# v0.4.124（本地构建，未发布，指针症状被后续更正）

- 菜单渲染器生产模式也启用NoMouseCursorChange，避免帧更新全局覆盖Photoshop工具指针；原生窗口类仅在自身client消息中显示箭头。保持PS工具、偏好、主题读取、UXP刷新、热键和操作规则。
- 用户对照：只有指针变化，实际工具未切换；退出后台后不出现，UXP仍驻留。124已实际加载，248项回归、原生自测、最终EXE烟雾／重启及实际入口／组件／配置文档核验通过，未重启PS。用户实机确认“闪动消失，操作正常”：静置／固定菜单及点击／中心取消／重开验收通过。完整输入／焦点矩阵仍另行验收；公开Latest仍120。

# v0.4.123（本地构建，未发布）

- 后台应用图标更换为Ps＋蓝色菜单徽标；PNG／SVG／9尺寸ICO共用几何，SVG字样为矢量路径。同步后台Logo、浏览器页签、EXE／窗口／托盘，保留配色和下方122排版。
- 实际运行入口已切换123，PS文档／配置凭据保留，未重启PS；前端6项、图标与服务7项、最终EXE烟雾／重启通过，HTTP／EXE图标资源哈希一致。任务栏／窗口实体外观尚未验收，公开Latest仍120。

# v0.4.122（本地构建，未发布）

Windows x64统一后台包，内置UXP0.3.10，最低PS24.0.1。

- 后台六页导航：运行状态、菜单设置、插件管理、应用更新、最近任务、日志。常用操作优先，启动／连接／插件维护说明折叠；快捷键集中管理。
- 统一正文与行距、按钮／输入高度、卡片及表单内边距和对齐，限制宽屏内容宽度；保留主题、4px圆角和原生环绕菜单。
- 全局修改保存栏仅在有草稿时出现，跨页不丢草稿；成功通知5秒收起、错误保留。
- 248项后台、6项前端测试／构建、最终EXE烟雾／重启及原生自测通过，实际入口已切换122，HTTP前端资源及原生组件哈希一致，PS文档／配置保留、未重启PS。
- 121中浏览器保存／跨页草稿／键盘切换通过；最终122视觉核验因浏览器工具两次初始化失败未完成，实体PS完整焦点／输入／取消矩阵仍未验收。公开Latest仍120。

# v0.4.120

Windows x64统一后台包，内置UXP0.3.10，最低PS24.0.1。

- 独立“应用更新”页：GitHub正式Release每日检查可关闭，下载／安装需点击，不静默重启。
- 线程下载、进度和发行附件／ZIP／EXE SHA256及PE版本校验；忙碌／未知结果／启动中拒绝安装，不排队、不重发。
- EXE助手正常等待旧服务及父进程退出、备份／替换原入口、重启并重连，保留配置凭据和PS文档。已加载UXP仍由插件管理正常重载。
- 已发布为Latest；公开ZIP与SHA256匿名下载核验。实际119→120助手更新和配置／文档保留通过；隔离私有较低版本引导构建经真实界面完成检查／下载／安装／自动重连，旧EXE／配置／偏好／安装归属记录保留。该引导构建不分发。248项后台回归、6项前端测试／构建、最终EXE烟雾／重启、真实PS十次连续创建通过；完整实体焦点／输入、新账号和更高PS版本仍未验收。包含下方119优化。

# v0.4.119（功能随v0.4.120发布）

内置UXP0.3.10，最低PS24.0.1。实际入口已更新。

- 单次快照复用属性／父组／兄弟列表；排序从两端提早确定，378种原算法对照一致；慢读取从结束时节流，不让重复刷新挤占请求。
- 创建中准备完整新选择，结束时检查文档／选择身份后复用；变化则完整重读，失败不回用旧目标、不重发。目标校验、原生位置／命名、一次撤销、空白保护及结果持久化保留。
- 同机同口径测量空白286→201ms／曲线411→306ms，约30%／26%，不等于实体按键延迟或全部场景保证。阶段和原始证据见PERFORMANCE.md。
- 236项回归、最终EXE烟雾／重启、原生自测、十次真实连续创建含组、39项真实状态／操作、8项空白撤销及三项未知结果核对通过。正常PS重载，组件／配置哈希核验通过。
- 较早119候选用户确认操作正常、体感差别不大；最终复用方案用户实机确认“更顺畅，操作正常”，连续创建／立即重开／组内新建验收通过。完整输入／焦点、新账号和更高PS实测尚未完成。

# v0.4.118

Windows x64统一离线包，内置UXP0.3.9，最低PS24.0.1。本机实测PS24.0.1／UXP6.3.3。

- 空白／纯色／调整层只核验原生位置、不事后搬动；40项填充／调整及8项空白真实场景均0次移动，默认命名、原层和一次撤销保持。选中组时空白层按用户最新选择在组内顶部直接创建。
- 创建速度优化：复用冻结单选身份并在PS修改前重查；减少无关能力和重复DOM读取，缓存刷新让位于请求，修改后不再额外等待80ms。有内容层省去临时层，未知／空白像素保留保护。上一项确认完成后才可接受下一项，不排队、不提前解除忙碌。
- 修复连续创建时立即重开仍冻结旧层ID：修改成功后先准备当前选择，随最终结果直接同步菜单缓存；八次真实连续创建无需等待轮询，无自动排队／重发。最终计时包含状态准备，不能沿用修复前的提速百分比。用户实机确认连续创建正常、没有无效点击。
- 包含未单独发布的v0.4.116结果核对：超时／断线和后台重启后仅读取原请求最终记录，不自动重发、不COM回退；没有可信结果继续阻止修改。
- 包含v0.4.117 ZIP导入键盘访问、主题蓝色选中／按下态及通知文字颜色。实际后台Tab／Enter／Space／重复选择同一ZIP与校验预览通过。
- 236项后台回归、5项前端测试、原生自测、最终EXE烟雾／重启、真实PS未知结果恢复通过；组件哈希一致，配置凭据保留。完整安装生命周期在v0.4.117实测，本轮正常回退／更新UXP及重载通过。
- 包内docs/CONTEXT-COVERAGE.md说明识别范围；属性、历史、工具等未独立分类。完整实体键鼠／焦点矩阵、新Windows账号和更高PS版本尚未验收。

解压PhotoshopMenu-Backend-0.4.118.zip启动PhotoshopMenu.exe；UXP由后台统一管理，更新前正常关闭PS，重开加载新版。插件部署不需要Python、Adobe安装工具或账号登录；PS授权由宿主负责。校验随附ZIP SHA256。基准范围见PERFORMANCE.md，不等于实体按键到屏幕延迟。

# v0.4.117（包含于v0.4.118）

Windows x64统一离线包，内置UXP0.3.8。最低Photoshop24.0.1；实际验证为Windows当前用户、PS24.0.1／UXP6.3.3。

- 包含v0.4.116的UXP结果核对：请求身份和最终结果持久记录，超时／断线及后台重启后只核对原结果，不自动重发、不COM回退。没有可信结果继续阻止修改。
- UXP与旧JSX ZIP导入使用可Tab聚焦的标准按钮，Enter／Space打开文件选择器，重复选择同一包正常。
- 搜索选中、文字选中和按下态使用主题蓝色；通知正文跟随主题，四主题对比度检查通过，现有环绕布局保持。
- 安装／更新／禁用启用／卸载回退和PS重载、生产标色／清除、35项填充／调整及8项空白层原生命名／位置／一次撤销实测通过。232项后台回归、5项前端测试、原生自测和最终EXE烟雾／重启通过。

解压统一ZIP后启动PhotoshopMenu.exe；UXP由后台插件管理安装或更新，更新插件前正常关闭PS，重开后自动加载。部署本插件不需要Python、Adobe安装工具或Adobe账号登录，宿主本身的授权由Photoshop负责。

完整实体按键／焦点矩阵、全新Windows用户和更高PS版本仍未验收；隔离文件环境的无网络测试不替代这些实机验证。校验ZIP随附SHA256，最低版本限制不等于所有较新版本已通过。

# v0.4.116（包含于v0.4.118）

内置 UXP 0.3.8，最低 Photoshop 24.0.1。安装／更新内置插件后正常重启 PS；后台的插件名称显示实际版本。

- UXP修改提交前持久保存请求身份，插件按请求ID保存接受及最终记录；写盘失败只重写结果，不再次执行。
- 超时／断线后自动或通过后台“核对 UXP 任务结果”只读取原结果。明确匹配后更新同一任务、解除忙碌；后台重启后仍可核对。
- 缺少可靠结果、会话不符或回滚未确认时保留“结果未知”和修改保护，不自动重发、不COM回退、不用重启清空。
- 保持既有菜单布局、热键、焦点／输入保护及取消行为。232项后台回归、前端5项测试、插件去重测试通过；真实PS模拟结果读取中断后标色／新建恢复通过，修改各提交一次。

# v0.4.115

Windows x64 统一离线分发包，内置 UXP 0.3.7。最低 Photoshop 24.0.1；实机验证版本为 Photoshop 24.0.1 / UXP 6.3.3。

## 下载与安装

下载 `PhotoshopMenu-Backend-0.4.115.zip`，解压后启动 `PhotoshopMenu.exe`。包内统一提供后台、菜单、热键和 UXP 资源，以及安装说明、MIT 与第三方许可；不需要单独安装 Python 或 AHK。

首次安装 UXP：在后台“插件管理”中操作，先保存并正常关闭 Photoshop，再安装内置插件并重新启动 PS。安装、禁用、更新、回退均由后台管理。插件部署和执行使用本地资源与文件通信，无须 Adobe 安装工具或账号登录来部署本插件；Photoshop 本身的安装与授权仍由宿主负责。

从旧版本更新：等待任务结束并正常退出旧后台，替换主程序；通过插件管理更新内置 UXP，正常重启 PS 以加载 0.3.7。用户配置和凭据保留。

## 更新

- 纯色填充及曲线、色相饱和度、色彩平衡、黑白调整层按 PS 原生规则插入，保留原层、默认名称和一次撤销；普通层同父组上方，选中组时在组内顶部。
- 统一 Figma 风格图标与图文比例，首页预设保持两列四行，卡片按内容确定宽度、剪贴板独立收窄。
- tip 改为上方黑色半透明提示，修复横向分隔处闪烁；宽度随文字平滑变化，内边距均匀，提示不参与执行命中。
- 公开仓库采用 MIT，第三方库和 OFL 字体许可保留；原始 Figma 导出、测试 PSD 与本机配置不进入发行包。

## 验证

222 项后台回归、原生菜单自测与最终 EXE 烟雾／重启持久化通过。真实 Photoshop 中 35 项填充／调整位置与原生命令对照、8 项空白层回归通过；横向 tip、动态宽度及取消行为由用户实机确认。安装要求不表示其他 Photoshop 版本已完成实机兼容验证。

下载后使用随附 `.zip.sha256` 校验 ZIP；Windows PowerShell 可运行 `Get-FileHash .\PhotoshopMenu-Backend-0.4.115.zip -Algorithm SHA256` 并比对文件中的哈希。

## 目录整理补充（2026-10-12）

目录整理未改变程序版本或二进制。旧独立实验集中到`legacy/`，本地设计原稿、旧发行包与恢复资料放在忽略提交的`.local/`；`dist/`仅保留当前版本。目录规范见`docs/DIRECTORY.md`，图标生成器支持整理后的本地原稿路径。222项源码回归通过，图标生成输出、运行组件和原发行ZIP哈希不变。

整理后的源码另行提供`PhotoshopMenu-Source-0.4.115-organized.zip`及其SHA256，源码包不包含完整设计导出、PSD、用户配置、构建缓存或本地归档。原v0.4.115标签及已有程序附件保持不变；GitHub默认的Source code附件仍对应原发布标签，整理后的目录请使用补充源码ZIP。

160本轮55项真实PS24.0.1事务通过：颜色低CPU31／正常8，蒙版低CPU10／正常6；均在确认前等待刷新API完成，取消和一次撤销另核验。低CPU仅两个逻辑处理器／Below Normal，资源均已恢复。颜色低CPU组在原159服务＋新UXP27加载后运行，其余组在实际160／UXP27运行；冻结后台源码一致性已核对。屏幕目视仍待确认。证据.runtime/preview160-candidate.json及所列四份报告。


正常配置对照完成40步和18次菜单循环，随后前台应用变化按保护规则停止；已有步骤通过，但未记为正常配置三轮全套通过。后台一键启动、运行中禁用及中止后实际报告下载／解析已核验，报告保留，无未知请求。
