# Luma · 显示器亮度控制

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/nekolovebed/adjustMonitorTool)](https://github.com/nekolovebed/adjustMonitorTool/releases)

一个 **约 556 KB 的单文件原生小工具**，用来调节 Windows「设置 → 系统 → 显示」里调不到的**外接显示器**亮度，同时也支持笔记本内屏。

笔记本内屏 Windows 自带的滑块可以调，外接屏不行 —— 因为那个滑块只走 ACPI/WMI 的内屏通道。外接屏必须走 **DDC/CI**，这个工具就是把这条通道做成一个直接可用的小窗。

![screenshot](docs/screenshot.png)

## 功能

- 自动列出所有显示器（标注主屏、接口类型如 HDMI / DisplayPort / 内置屏幕、通道与分辨率），一块屏一个 Fluent 2 卡片滑杆，实时读写硬件背光
- 多屏时自动出现「全部显示器同步」总控卡，单屏提供「快速预设（夜间/柔和/舒适/明亮）」与 `−` / `+` 微调按钮
- 全局快捷键：`Ctrl + Alt + ↑ / ↓` 调亮度并**自动呼出 Win11 样式亮度浮层**（支持长按连续平滑调光），`Ctrl + Alt + B` 手动切换浮层；三个热键都能**单独开关、自定义按键**，步进幅度支持 `2% / 5% / 10%`
- 迷你调节浮层：**Win11 原生 Acrylic 磨砂浮层**（圆角 + 系统投影 + `Segoe Fluent Icons` 图标 + 平滑 60fps 补间动画），默认位于屏幕**下中**（与 Win11 原生音量条一致，6 个位置可选），悬停自动暂停隐藏并显出双环滑块，支持拖动与滚轮调节
- 浮层右侧箭头可智能方向展开显示器列表（底部向上展开、顶部向下展开），实时切换「全部显示器 / 单块屏」调节目标，并显示各屏当前亮度百分比
- **异步合并写内核**：DDC/CI 与 WMI 硬件 I/O 全部移至独立后台线程，拖动滑杆与连按热键 60fps 零卡顿，自动合并中间写入并缓存 WMI 方法对象，每 5 秒后台同步实体按键改动
- 托盘图标：单击显示/隐藏；右键为 **Win11 Acrylic 圆角菜单**，顶部显示当前亮度与目标屏，支持快速增减、重新扫描、进设置与退出；点右上角 `×` 默认最小化到托盘（可在设置中关闭）
- 支持**跟随系统 / 深色 / 浅色**三态主题，实时响应系统深浅色与强调色变化，原生 Mica 材质 + 适配深浅标题栏（不再被系统强调色染蓝），窗口可自由缩放与滚动

## 静默后台模式

在「设置 → 静默启动（仅托盘）」打开后，下次启动只**常驻托盘 + 全局热键 + 快捷浮层**，不弹出主界面；点托盘图标可随时唤出完整窗口。也可用命令行 `Luma.exe --background` 临时以静默模式启动。

**无需安装、无需运行库、不联网**，单文件解压即用。

![osd](docs/osd.png)

## 使用

双击 `Luma.exe` 即可；想开机后台静默，打开设置里的「开机自动启动」与「静默启动（仅托盘）」（或用 `--background`）。

| 操作 | 效果 |
| --- | --- |
| 拖动 / 点击滑块 | 调节对应显示器亮度 |
| 在滑块上滚轮 / 点 `−` `+` | 每次增减步进幅度（默认 ±5%，支持 2% / 5% / 10%） |
| `Ctrl + Alt + ↑ / ↓` | 全局增减亮度并自动弹出 Win11 样式亮度浮层（支持长按连调） |
| `Ctrl + Alt + B` | 手动显示 / 隐藏亮度浮层（可在设置中自定义） |
| 浮层右侧箭头 | 展开显示器列表，切换「全部显示器 / 单块屏」调光目标 |
| 左侧导航「设置」 | 快捷键开关/自定义、步进幅度、浮层位置、深浅主题、开机自启 |
| 标题栏 `—` `✕` | 最小化 / 默认最小化到托盘（右键托盘「退出 Luma」彻底退出） |
| 托盘图标 | 单击显示/隐藏；右键打开 Win11 Acrylic 菜单 |
| `F5` /「重新扫描」 | 重新扫描显示器 |
| `Esc` | 隐藏窗口（托盘图标可唤回） |

## 它是怎么做到的

| 目标 | 通道 |
| --- | --- |
| 外接显示器 | DDC/CI（`dxva2.dll`：`GetPhysicalMonitorsFromHMONITOR` + `GetVCPFeatureAndVCPFeatureReply` / `SetVCPFeature`，VCP 指令 `0x10`） |
| 笔记本内屏 | WMI（`root\WMI` : `WmiMonitorBrightnessMethods.WmiSetBrightness`） |

几个实现上的坑，都踩过并修好了，写在代码注释里：

- `GetPhysicalMonitorsFromHMONITOR` 在某些机器上**第一次调用返回空句柄、第二次才给有效句柄**，且中途不能 `DestroyPhysicalMonitors`，否则会一直拿不到。
- 内屏即使也能开出 DDC 句柄，写入通常也无效，所以内屏一律强制走 WMI。
- WMI 的 `WmiSetBrightness` 里 `Timeout` 参数必须用 `VT_I4`，用 `VT_UI4` 会返回 `0x80041005` 类型不匹配。

## 显示器调不动？

1. 显示器 OSD 菜单里的 **DDC/CI 选项可能被关掉了**（多数品牌默认开启，部分国产屏默认关闭）。
2. 中间经过 **KVM 切换器、HDMI 分配器、部分扩展坞**，它们不透传 DDC。
3. 用了 **HDMI 转 VGA / DP 转 HDMI 的被动转接头**。
4. 显示器刚从睡眠唤醒时头一两次读取会失败，按 `F5` 重新扫描即可。

排除以上情况后仍不行，说明这台显示器没有实现 DDC 背光寄存器，软件层面无解。

## 编译

需要 MSYS2 的 `ucrt64` 工具链（`g++` + `windres`）：

```bash
bash build.sh
```

产物在 `dist/Luma.exe`（单文件）。

依赖 `dwmapi d2d1 dwrite d3d11 dxgi dcomp dxva2 shell32 ole32 oleaut32 wbemuuid advapi32 gdi32 user32` —— 全部是 Windows 自带组件，静态链接 MinGW 运行库，发布时不需要带任何 DLL。

## 项目结构

```
src/main.cpp        应用入口、Win11 设置式主窗口与热键调度
src/brightness.*    异步合并写 DDC/CI + WMI 调光引擎（后台线程、WMI 缓存、接口/分辨率识别）
src/osd.*           Win11 Acrylic 快捷调节浮层（60fps 动画、智能方向展开显示器切换列表）
src/tray.*          托盘图标与 Win11 Acrylic 右键菜单
src/gfx.*           Direct3D11 / Direct2D / DirectComposition / Fluent 2 深浅主题与控件绘制
src/settings.*      配置持久化（%APPDATA%\Luma\settings.ini）、快捷键格式化与开机自启
src/app.rc|manifest 图标、版本信息（v2.0.0）、Per-Monitor V2 DPI 清单
tools/mkicon.cpp    图标生成器（多尺寸 32bpp ICO，构建时调用）
```

零第三方库依赖，静态链接单文件输出。

## 设置

点左侧导航栏的「设置」进入设置页：

![settings](docs/settings.png)

| 选项 | 说明 |
| --- | --- |
| 全局快捷键开关与录制 | 「提高亮度 / 降低亮度 / 显示隐藏浮层」可分别开关与自定义组合键（`Esc` 取消，必须带修饰键）；被占用时标红提示 |
| 调节步进幅度 | `2%` / `5%` / `10%`，同时作用于全局快捷键与滚轮 |
| 浮层弹出位置 | 左上 / 上中 / 右上 / 左下 / 下中（默认）/ 右下，点击即预览 |
| 应用主题 | 跟随系统 / 深色 / 浅色，主界面 Mica、浮层与托盘 Acrylic 同步切换 |
| 开机自动启动 | 在当前用户 `Run` 键写入一项，关掉立即删除，不写服务、不写计划任务 |
| 静默启动 / 关闭到托盘 | 控制启动后是否仅驻留托盘、点击 `✕` 时隐藏到托盘还是直接退出 |

设置即时生效并自动保存。

## 兼容性

- Windows 11（Mica 材质）；Windows 10 1809+ 可运行，但材质会退化为纯色深底。
- 仅 x64，用 MinGW-w64 编译，不依赖 .NET / WinUI / VC 运行库。

## 免责声明

**使用前请阅读 [DISCLAIMER.md](DISCLAIMER.md)。** 简要说明：

本软件按「现状」提供，不附带任何担保。它通过厂商公开的 DDC/CI 接口直接写入显示器背光寄存器，属于受支持的正常操作，但不同显示器实现差异很大，可能出现黑屏、闪烁、设置不生效等情况，**风险由使用者自行承担**。请确保你能用显示器实体按键恢复亮度后再使用。作者不对因使用本软件造成的任何直接或间接损失负责。

本软件不联网、不收集任何数据。调光操作直接作用于你本机的显示硬件；设置保存在 `%APPDATA%\Luma\settings.ini`，只有你手动打开「开机自启」时才会在 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 写入一项（关掉即删除）。

## 许可与来源

本项目使用 [MIT License](LICENSE)。你可以自由使用、修改、再分发，**只需保留版权声明与本许可声明**（即「注明来源」）。

- 本项目为**独立实现**，未使用、未复制任何第三方开源项目的代码。
- 界面遵循 Windows 11 Fluent 设计语言（Fluent 卡片、Mica 材质、Segoe UI Variable），全部由本项目用 Direct2D 自行绘制。
- 与任何第三方软件**无任何关联、无隶属关系**，不包含其任何代码、图标或资源。
- 全部功能基于 Windows 公开 API（`dxva2.dll`、WMI、Direct2D、DirectComposition、DWM）。
- 「Windows」是 Microsoft Corporation 的商标；文中提及的其他软件与硬件名称归各自所有者所有。本项目与 Microsoft 及各显示器厂商无隶属关系，也未获其背书。
