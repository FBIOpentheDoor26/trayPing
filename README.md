# TrayPing

Windows 10/11 x64 任务栏延迟监测工具。最多显示三个目标，支持 ICMP Ping、HTTPing 和逐目标代理。

## 使用

从 **Releases** 下载 Windows x64 压缩包，解压后运行 `TrayPing.exe`。单击任务栏数字或托盘图标打开设置，勾选要显示的目标。悬停可查看最近一段时间的平均延迟和丢包率。

设置还可调整字体、字号、粗细、颜色、探测间隔、超时和失败告警。登录自启动仅作用于当前用户，无需管理员权限。

## 截图

![TrayPing 在任务栏纵向显示三个目标](docs/screenshots/taskbar.png)

![TrayPing 设置窗口](docs/screenshots/settings.png)

## 构建

安装 MSVC、Zig 或 MinGW-w64，在 PowerShell 运行 `.\build.ps1`。输出为 `build\TrayPing.exe`。

## 参考项目

任务栏挂接方式参考 TrafficMonitor，发布包使用 Zig 和 MinGW-w64 构建。[TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) · [第三方声明](THIRD_PARTY_NOTICES.md)
