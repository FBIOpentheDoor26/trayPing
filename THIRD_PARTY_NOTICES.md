# 项目参考和第三方声明

| 项目 | 在 TrayPing 中的用途 | 上游许可或声明 |
| --- | --- | --- |
| [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) | 参考 `CTaskBarDlg` 通过 Win32 `SetParent` 挂接 Explorer 任务栏的做法。TrayPing 自行实现窗口、探测和设置逻辑。发布包未包含 TrafficMonitor 源文件或二进制。 | [上游 LICENSE](https://github.com/zhongyang219/TrafficMonitor/blob/master/LICENSE)，上游文件标为 **“Anti 996” License Version 1.0 (Draft)**。 |
| [Zig](https://github.com/ziglang/zig) | Windows x64 发布包使用 Zig 0.15.2 的 C 工具链构建，也可能链接工具链提供的编译器运行时代码。 | [上游 LICENSE](https://github.com/ziglang/zig/blob/0.15.2/LICENSE) · [随附许可文本](docs/licenses/zig.txt) |
| [MinGW-w64](https://github.com/mingw-w64/mingw-w64) | Zig 的 Windows GNU 目标使用随附的 MinGW-w64 启动和运行时代码。 | [上游 COPYING](https://github.com/mingw-w64/mingw-w64/blob/master/COPYING) · [随附许可文本](docs/licenses/mingw-w64.txt) |

Windows 系统组件通过 Win32 API 调用，由操作系统提供。表中的许可适用于相应的上游项目或组件。
