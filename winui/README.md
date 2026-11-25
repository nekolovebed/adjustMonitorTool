# Luma · WinUI 3 版（Windows App SDK）

这是同一款亮度工具的 **WinUI 3 官方框架实现**，用来看“真·Win11 应用框架”的外观与手感，和根目录的原生轻量版并存、互不影响。

- UI：`NavigationView` 两栏（显示器 / 设置 / 关于）+ `MicaBackdrop` + 卡片 + `Segoe UI Variable`，与系统设置应用一致。
- 调光：外接屏走 **DDC/CI**（`dxva2.dll`），内屏走 **WMI**（`System.Management`）。
- 主题：`ElementTheme.Dark`，跟随系统强调色。

## 构建

需要 **.NET 8 SDK**（首次构建会自动 NuGet 还原 Windows App SDK，需联网）：

```bash
cd winui/LumaWinUI
dotnet build -c Release -p:Platform=x64
```

运行：

```
bin/x64/Release/net8.0-windows10.0.19041.0/win-x64/LumaWinUI.exe
```

## 体积 / 依赖（为什么它“不轻量”）

已配置 **自包含**（`WindowsAppSDKSelfContained=true`、`SelfContained=true`），输出目录约 **160 MB**，好处是目标机**无需预装运行时**。

若改成框架依赖（移除这两个属性、`RuntimeIdentifier` 保留），应用本体只有几 MB，但目标机必须先装 **Windows App Runtime**。

对照：根目录原生轻量版 `../dist/Luma.exe` 约 **478 KB 单文件、零运行库依赖**。

## 功能范围

- 已实现：显示器枚举、DDC/CI + WMI 调光、设置应用式两栏界面。
- **设置页为界面示例**；托盘图标、全局热键、迷你调节条由原生轻量版（`Luma.exe` / `LumaTray.exe`）提供。
