# Windows 离线隔离测试虚拟机（PS-QA-22）

本项目使用独立的 Hyper-V 虚拟机 **`PS-QA-22`**（Windows 11 Pro 22H2，4 核 / 12 GB 静态内存 / 无网卡完全断网 / `Single 1920×1080` @ 100% 基本会话 / RTX 4080 GPU-P）在完全隔离的 1080p 桌面上验证 **Photoshop 2022（`23.3.1`）、2023（`24.0.1`）、2024（`25.5.1`）、2025（`26.0`）与 Illustrator 2023（`27.3.1`）**，不影响主机鼠标、键盘与原稿。

## 磁盘结构与 1 秒重置

虚拟磁盘位于 `F:\PS-QA\VM\`（总占用约 39 GB，来宾 C 盘剩余约 113.5 GB）：

```text
QA-Windows-CleanBase.vhdx (干净 Win11 底盘)
  └─ PS-QA-Combined.vhdx (只读基线盘：PS 2022/2023/2024/2025 + Illustrator 2023 + GPU-P 驱动 + 自动登录)
       └─ PS-QA-Active.vhdx (日常工作差异盘，随时可 1 秒重建)
```

因挂载 GPU-P 不使用原生 `Checkpoint-VM`，需要恢复干净环境时执行 `-Action Reset` 即可 1 秒重建 `PS-QA-Active.vhdx`，不要直接修改只读基线盘。

## 常用操作命令

在项目根目录的 PowerShell 中执行（本机用户加入 `Hyper-V Administrators` 并重新登录 Windows 后免 UAC；未重新登录前请用管理员 PowerShell）：

```powershell
# 查看状态、GPU-P、PowerShell Direct 与 Session 1 桌面
.\tools\test-vm.ps1 -Action Status

# 开机并弹出 Hyper-V 原生 vmconnect 实时监看窗口（1920x1080 @ 100% 基本会话）
.\tools\test-vm.ps1 -Action Start -Watch

# 仅打开实时监看窗口（也可以直接双击 F:\PS-QA\Open-PS-QA.cmd）
.\tools\test-vm.ps1 -Action Connect

# 离线推送当前 dist/ 最新构建到来宾 C:\PS-QA\app（不写死版本号或哈希）
.\tools\test-vm.ps1 -Action Deploy

# PS 2022 至 2025 四版基础验收，先双核低优先级，再四核正常（默认弹出监看，测完自动关机）
.\tools\vm-acceptance.ps1

# 真实 311 层 PSD，依次测 PS 2022、2023、2024、2025
.\tools\vm-real-psd-bench.ps1

# 只测一个版本，每项 5 次，后台运行，不打开监看窗口
.\tools\vm-real-psd-bench.ps1 -Versions 2023 -Repeats 5 -NoWatch

# 每档先静置 60 秒，再采集 Tab 菜单和 Caps 的响应
.\tools\vm-real-psd-bench.ps1 -Versions 2023 -IdleSeconds 60 -MeasureMenu -Repeats 3 -NoWatch

# 切换 2 核 / 4 核对照
.\tools\test-vm.ps1 -Action SetCores -Cores 2
.\tools\test-vm.ps1 -Action SetCores -Cores 4

# 在来宾内执行只读命令 / 在 Session 1（Medium 完整性 8192）执行交互脚本
.\tools\test-vm.ps1 -Action Exec -Command "Get-CimInstance Win32_VideoController | Select Name,Status"
.\tools\test-vm.ps1 -Action Exec -Interactive -Command "Get-Process Photoshop"

# 1 秒重置干净工作盘
.\tools\test-vm.ps1 -Action Reset

# 宿主升级 NVIDIA 驱动后一键同步来宾 GPU-P 驱动
.\tools\test-vm.ps1 -Action SyncGpuDriver

# 正常关机释放 12 GB 宿主内存
.\tools\test-vm.ps1 -Action Stop
```

## 在大 PSD 上检查选层和样式粘贴

可选的 `-IdleSeconds` 默认关闭。开启后，每档选中同一来源图层，预热 10 秒再开始计时。每 5 秒以及窗口末尾记录 Photoshop、后台、菜单和热键进程的累计 CPU 时间、私有提交、工作集、句柄和线程。用 `profiles[].idle.samples` 中相邻的 `cpu_ms` 与 `tick` 差值计算消耗。插件计数来自同一会话前后的心跳，使用心跳自己的时间差。测量期间不调用 Photoshop 接口，不清理工作集。四核档在双核档操作和撤销之后，内存对比要按相同版本、档位、文件和操作顺序分别进行。

1. 在 `dist` 中准备对应的后台 ZIP 和同名 `.sha256` 文件。确认来宾里没有运行中的 Photoshop 和菜单后台。脚本会检查虚拟机、网络、磁盘链与基线只读属性，发现不符时停止。
2. 运行 `.\tools\vm-real-psd-bench.ps1`。脚本只读取主机的 `测试文件\多图层日常修图例子.psd`，按 SHA-256 命名副本并单向传入来宾的 `C:\PS-QA\work`。相同副本校验一致后可复用。旧命令中的 `-SkipGoldenSeal` 仍可保留，省略它也不会挂载或改动基线盘。
3. 每个版本先限制 Photoshop、后台、菜单与热键进程使用双核和低于正常的优先级，再用四核正常优先级对照。每档默认重复 3 次，覆盖同组、跨组和单层粘贴及一次撤销，以及相邻选层和 Shift 扩选。脚本还用 Photoshop 的 Action Manager 在同一批目标上做粘贴和撤销对照。
4. 所选版本均完成后查看 `.runtime\vm-real-psd-report.json`。每次运行的分版本报告和日志保存在单独的 `.runtime\real-…\` 目录。报告中的 `native_ms` 取自原生执行回执，`wall_ms` 从开始模拟组合键算到读到回执，含按键间隔和日志轮询，`ps_am_ms` 是经 COM 调用 Photoshop 粘贴的耗时。这些值都不能代表按键到显示器出现画面的延迟。

若快捷键回执缺失、会话或图层不匹配、撤销检查失败，脚本会停止后续操作并保留来宾现场。先按日志中的运行目录和请求编号核对原任务，再决定如何收尾。结果未确认时不要重跑或重置工作盘。成功时默认正常退出并关机，可加 `-LeaveRunning` 保留开机。

## 连续验收与复用已部署版本

基础验收和真实 PSD 脚本默认覆盖 Photoshop 2022 至 2025。用 `-Versions` 选择部分版本可单独排查问题。推送前须按[项目规则](../AGENTS.md)核对四版真实文件结果，并补齐 PSB 和本次改动的专项场景。

切换 Photoshop 版本后重新确认图层面板和鼠标悬停区域。各版本会保留各自的面板布局，上一个版本的图层列表位置可能落在下一个版本的下拉框。若打开排版工具时提示正在编辑，检查 `/api/status` 的 `menu.panel_context`，同时核对 `source`、`kind` 和 `input_focused`。先确认任务没有派发，再用对应版本的专用脚本核实图层列表位置。勿关闭输入保护或重发结果未知的写入。

第一次验收加 `-LeaveRunning`，后续验收加 `-SkipDeploy`。脚本先核对安装包摘要、已展开的文件和来宾加载的 UXP。默认按版本切换 Photoshop，保留虚拟机当前工作盘。自动构建部署与验收互斥，忙时保留正在测试的版本。单独部署且不立即启动后台时，用 `test-vm.ps1 -Action Deploy -NoLaunch`。

```powershell
.\tools\vm-acceptance.ps1 -Versions 2022,2023,2024,2025 -LeaveRunning
.\tools\vm-real-psd-bench.ps1 -SkipDeploy -MeasureMenu -LeaveRunning
.\tools\vm-real-psd-bench.ps1 -Synthetic -SkipDeploy -MeasureMenu -SoakMinutes 5 -ReportPath .runtime\vm-bench256-report.json
```

- `-MeasureMenu` 切回 Photoshop 后在图层面板发送 Tab，核对菜单窗口、文档和选中图层，关闭菜单。脚本按同一次触发配对原生首帧提交耗时 `present_ms` 和图层数据就绪耗时 `data_ms`。这些是程序内计时，不能代表实体按键到显示器的延迟。
- `-SoakMinutes` 在双核档加入额外负载，反复切窗、开关菜单和验证相邻选层。每次有独立的请求和回执，禁止重发未确认的操作。
- 如果切换版本后只剩退出中的 MenuHost，脚本会核对后台退出回执、父子进程、路径、会话、窗口、线程和日志。只有已确认后台退出、MenuHost 空闲并断开通道、没有 Photoshop 或待处理写入时才单独清理它。身份不符时保留现场。不要用 Reset 处理未确认写入。

在项目根目录运行 `.\tools\test-vm-real-psd.ps1` 可离线检查脚本的拒绝条件、并发保护和统计方法。

## 2026-12-27 验收记录

本次使用 0.4.786 后台压缩包和 UXP 0.3.284，工作区为 1920 × 1032，缩放 100%。Photoshop、后台、菜单和热键进程均为 Medium（8192）。正常档为四核，受限档为双核低优先级。每个用例每档各一次，不能据此估算长期延迟。

| Photoshop | 311 层副本 | 256 个形状 | 基础快捷键 | 拼音数值框 |
| --- | --- | --- | --- | --- |
| 23.3.1 | 14 次通过 | 14 次通过 | 6 次通过 | 恢复输入 |
| 24.0.1 | 14 次通过 | 14 次通过 | 6 次通过 | 恢复输入 |
| 25.5.1 | 未测 | 未测 | 6 次通过 | 恢复输入 |
| 26.0.0 | 未测 | 未测 | 首轮失败，独立会话 6 次通过 | 未命中 |

基础用例核对单层样式粘贴、一次撤销和上下选层。大图与形状用例另含同组、跨组和双方向扩选。使用真实 Tab 和 Esc 切换菜单，并用 Caps 组合键执行操作。26.0.0 首轮复制样式时无法发现 UXP，错误发生在请求发布前。加入连续空闲检查后用新文档复验。未在其他电脑复现冷启动问题。

311 层副本的双核档出现两次较慢回执，23.3.1 向上选层 437 ms，其中开始执行前 393 ms。24.0.1 单层粘贴 515 ms，其中开始执行前 486 ms。另在 25.5.1 双核档加负载 63.2 秒，完成 19 轮切窗、菜单唤出、关闭与选层，画面变化中位数 87.8 ms，最大值 118 ms。未覆盖 30 分钟长测或实体键鼠。

前三个版本进入数值框时读到 `NotDisabled`，返回后保持微软拼音布局。浏览区返回 `NoTsfContext`，无法据此确认实际的 TSF 禁用值。26.0.0 未找到满足窗口及命中校验的可用输入控件。以上均不计为完整的拼音保护验收。

## 注意事项

- **监看窗口**：主机已关闭 Hyper-V 增强会话模式（`Set-VMHost -EnableEnhancedSessionMode $false`），`vmconnect` 打开后直接进入 `1920×1080 @ 100%` 基本会话，不弹 4K 登录框；只要不点击进入窗口就不会干扰自动化键鼠。
- **离线通信与权限**：`PS-QA-22` 无网卡、不挂载主机盘、不登录个人账号；所有文件传输与命令执行均通过 Hyper-V 原生 **PowerShell Direct**（来宾账户 `PSQA`）完成。来宾基线盘已配置 `EnableLUA=1` + `ConsentPromptBehaviorAdmin=0` + `PromptOnSecureDesktop=0`，普通桌面程序维持真实 Medium（`8192`）完整性，显式 `runas` 提权（如自动安装滤镜/Generator）零弹窗静默通过。
- **中文拼音 IME**。只读基线不含简体中文基础语言包。可在空闲的工作盘中运行 `.\tools\vm-install-pinyin.ps1 -CabPath <匹配的简体中文基础语言包.cab>`，从离线介质补装并核对微软拼音。Reset 后需重新安装。基础验收会记录非输入区、数值框和离开数值框后的布局与 TSF 状态。查看各档的 `pinyin.verified`，缺少 TSF 上下文或未命中输入框时不能据此宣称保护已生效。
