# 151500px-menu

为 Windows Photoshop 提供随鼠标唤出的快捷菜单。按 **CapsLock**，就近完成选层、排序、标色、新建、调色、智能对象转换和文字拆分；按 **Ctrl+F** 搜索图层，按 **F** 聚焦所选内容。

**[下载最新版](https://github.com/mianxiu/151500px-menu/releases/latest) · [快速开始](https://github.com/mianxiu/151500px-menu/wiki/Quick-start) · [完整文档](https://github.com/mianxiu/151500px-menu/wiki) · [反馈问题](https://github.com/mianxiu/151500px-menu/issues)**

## 主要功能

| 功能 | 使用方式 |
| --- | --- |
| 就近操作图层 | Caps 菜单提供选择、组内／文档排序、颜色标签与创建按钮 |
| 图层搜索与聚焦 | Ctrl+F 搜索并定位，F 聚焦所选内容；候选版还支持[隔离图层并继续编辑](docs/LAYER-FOCUS.md) |
| 智能对象 | 上“单层智能对象”合成一个；下“多层智能对象”各自转换，单选仅上项 |
| 外观复制粘贴 | Caps+C 选择填充、描边或图层样式，Caps+V 直接粘贴上一次成功复制的项目 |
| 文字排版 | 编辑文字、制作列表和独立表格，或拆成多个可编辑文字层。本机候选还可在原画布上[从零新建文字](docs/TEXT-TOOLS.md#从画布新建文字) |
| 颜色、渐变与蒙版 | 编辑填充、描边和羽化／密度。渐变可选经典模式或画布叠加模式，支持节点多选、取色和保存草稿 |
| 后台管理 | 配置快捷键、管理执行插件、选择 Photoshop COM 默认版本、更新和诊断 |

菜单根据鼠标区域、图层类型和选择数量显示可用操作。**短按 CapsLock 固定后点击；长按划向按钮后松开执行，回中心或空白处松开取消。**

## 菜单示例

<img src="docs/images/layer-menu-0.4.322.png" width="620" alt="Caps菜单示例：上下智能对象按钮与紧凑快捷键栏">

图为0.4.322历史原生渲染示例，用于说明环绕菜单形态，不是PS实屏截图。当前智能对象位于颜色标签左侧，底部c/v/f/w/s留白进一步收紧；按钮随目标变化。

## 安装使用

需要 **Windows 10／11 x64**。Photoshop 声明最低版本为 **23.3.0**，目前较完整的本机功能验证在 **PS 24.0.1**；其他版本和硬件的边界见[安装与兼容性](https://github.com/mianxiu/151500px-menu/wiki/Installation)。

1. 下载 `151500px-menu-Backend-<版本>.zip`，完整解压并运行 `151500px-menu.exe`。
2. 双击托盘图标打开后台，保存文档并正常关闭 PS，在“插件管理”安装内置执行插件。
3. 手动启动 PS，确认实际加载插件已连接且版本一致。
4. 在 PS 中按 CapsLock，按[快速开始](https://github.com/mianxiu/151500px-menu/wiki/Quick-start)完成第一次操作。

双击托盘图标打开 Windows 原生后台。发行包包含执行插件，可在未安装 WebView2 Runtime 的电脑上运行。需要从浏览器管理时，在运行后台的电脑上访问本机地址。 [打开本机后台](http://127.0.0.1:15151/)

## 查找说明

[菜单与默认按键](https://github.com/mianxiu/151500px-menu/wiki/Menu-guide) · [文字排版与表格](docs/TEXT-TOOLS.md) · [外观复制粘贴](docs/SHAPE-PAINT-CLIPBOARD.md) · [颜色与蒙版](https://github.com/mianxiu/151500px-menu/wiki/Mask-preview) · [画布渐变编辑](https://github.com/mianxiu/151500px-menu/wiki/Gradient-editor) · [更新方法](https://github.com/mianxiu/151500px-menu/wiki/Updates) · [故障排查](https://github.com/mianxiu/151500px-menu/wiki/Troubleshooting)

正式下载与开发候选分开说明，见[版本状态](https://github.com/mianxiu/151500px-menu/wiki/Versions)。源码中可能包含尚未发布的改动。

开发者从[开发与构建](https://github.com/mianxiu/151500px-menu/wiki/Development)进入；后续 UI 遵循[共享规范](docs/UI-GUIDE.md)，文档遵循[写作规范](docs/DOCUMENTATION.md)。开发待办和历史变更分别记录在 [TODO](TODO.md) 与 [RELEASES](RELEASES.md)。

## 许可

[MIT](LICENSE)。第三方库、字体和运行时适用各自许可，见[第三方声明](THIRD_PARTY_NOTICES.md)。
