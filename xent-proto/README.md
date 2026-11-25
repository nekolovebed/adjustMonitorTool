# Luma · Xent（Fluxent）原型

用轻量原生 C 框架 **Project Xent / Fluxent** 重做 Luma 的实验原型。保留“单文件、无重运行时”的轻量路线，同时用它的 XTK 控件省去手写 D2D 布局。

- 技术栈：Fluxent = Win32 + Direct2D + DirectWrite + DirectComposition（C23）。
- 体积：`luma_proto.exe` 约 **1.26 MB**（静态、无运行库）。
- 对比：原生自写 D2D 版 ~478 KB；WinUI3 自包含 ~161 MB。

## 已实现
- 设置式两栏：左侧导航（显示器 / 设置 / 关于）+ 内容卡片，Mica 背景，自绘深色标题栏（已避免系统强调色染蓝）。
- 显示器列表 + 滑杆，走 **DDC/CI** 真实读写亮度。
- 设置页：快捷键展示、开机自启（HKCU Run，值名 `LumaXent`）、轻量模式、调节条出现位置；持久化到 `%APPDATA%\Luma\settings.ini`。
- 托盘图标 + 右键菜单（显示 / 亮度 ±5% / 退出）。
- 全局热键：`Ctrl+Alt+↑/↓` 调亮度（并弹出调节条）、`Ctrl+Alt+B` 唤出调节条。
- **迷你调节条（OSD）**：无边框置顶小窗，太阳图标 + 细滑杆 + 数字 + 右侧箭头展开显示器列表；可拖动/滚轮、2.6 秒自动淡出、位置 6 选 1；GDI+ 绘制（`src/osd.c`）。
- 深色标题栏：`FLUX_THEME_DARK` + DWM `CAPTION/TEXT/BORDER_COLOR`，避免“强调色标题栏”。

## 正式化项
- 单实例互斥（`Local\LumaXent-Mutex`，二次启动会激活已有窗口）。
- 应用图标 + VERSIONINFO 资源（任务栏/托盘/文件属性）。
- 「重新扫描显示器」按钮（热插拔/唤醒后手动刷新）。
- 热键自定义：设置页点击组合按钮后按新组合（Esc 取消，需带修饰键），即时保存并重新注册；每个热键可单独开关，注册失败会提示。
- 设置从原生版 `[Luma]` 自动迁移（热键/位置/轻量模式）。

## 后续可选
- 多显示器并发读写压力测试；代码签名 / 安装包（当前为绿色单 exe）。

## 构建
依赖：`git`、[xmake](https://xmake.io)（3.1+）、C23 编译器（MSYS2 ucrt64 的 gcc 15 可用）。

```bash
# 默认会 clone Fluxent 到 ~/.cache/luma-xent/fluxent 并打好必要补丁
XSDK="C:\\msys64\\ucrt64" bash xent-proto/build.sh
# 产物: <WORK>/build/mingw/x86_64/release/luma_proto.exe
```

### 需要打的补丁（脚本已自动处理，说明备查）
1. 用 **v0.3.3** tag（`main` 分支超前，引用了未发布的 `xent_collapsed`）。
2. GCC 15 的 C23 默认把“不兼容指针/隐式声明”当错误 → 加 `-Wno-error=incompatible-pointer-types` 等。
3. GNU `ld` 不认 `-Wl,--icf=safe`（lld 参数）→ 去掉。

> 架构：`src/ddc.c` 是 DDC/CI 后端（P/Invoke 风格 C），`src/luma.c` 是 XTK 声明式界面 + 托盘/热键线程 + 设置持久化，`src/osd.c` 是 GDI+ 绘制的迷你调节条。
