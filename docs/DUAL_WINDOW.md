# 第三期 · 主窗口与只读日志

[示例源码](../examples/dual-window/)演示一个独立的 TypePHP 桌面应用。启动后在主窗口写入一条消息，再点“打开日志窗口”。试着暂停接收、连续写入、恢复接收、关闭子窗口并再次打开。主窗口保持可用，重新打开只显示内存中最近 100 条消息。退出应用后清空记录。

## 构建与运行

在 typephp-flyenv 根目录使用已配置的 TypePHP 和匹配的 PHPX 工具链。可沿用 [FlyEnv 构建环境](THREADS.md)。Linux 需要 GTK3、libX11 和 WebKitGTK 4.1 开发包。下面的构建命令应在本机的单任务构建保护范围内运行。

~~~sh
php "$TPC" project.dual.linux.yml --job 1 --build-dir .build/dual-linux -o .build/dual-window
.build/dual-window
~~~

将 TPC 设为编译器的 bin/tpc.php 路径。macOS 使用 project.dual.macos.yml 和 AppKit、WebKit、Carbon。Windows 使用 project.dual.windows.yml，按 [Windows 构建说明](WINDOWS_BUILD.md) 准备 WebView2 SDK 和配套的 DLL，输出文件名使用 dual-window.exe。

三份配置只收集示例源码、SDK 的 core、host、plugins/interaction、webview_common.cc 和当前平台后端。没有链接 flyenv_bridge.cc、FlyEnv 的路由、包管理、服务或数据库代码。两个应用共享 [IPC 脚本](../framework/webview/webview_ipc.h)。

## 窗口和事件约定

[PHP 接口](../framework/host/desktop.stub.php)仅供宿主在 UI 线程调用。示例把输入保存到内存，两个窗口共用一个 GUI 事件循环。FlyEnv 的慢任务继续走 [std::thread()](THREADS.md)。工作线程不持有窗口指针。

| 接口 | 行为 |
| --- | --- |
| desktop_run | 传入应用 ID、标题、HTML 和分派函数名，创建 main 并进入事件循环。PHP 回调接收原生窗口标签和请求 JSON。正常退出返回 0。 |
| desktop_open | 创建子窗口，已有同名窗口时聚焦。返回 1 表示已受理，页面用 ready 通知加载完成。 |
| desktop_emit | 将 JSON 事件投给指定窗口。窗口不存在或正在销毁时返回 0。投递成功不保证页面已经消费。 |
| desktop_close | 请求系统关闭窗口。子窗口销毁后，主窗口收到携带 label 的 window_closed 事件。关闭主窗口时一并释放子窗口。 |

子窗口标签长度为 1 至 64 个 ASCII 字母、数字、下划线或连字符，main 为保留名。原生绑定提供请求来源，页面传入的 label 和 source 不参与分派。示例的 main 支持 open_log、append 和[桌面交互命令](../framework/README.md)，log 只允许 snapshot、ready 和 close。日志正文按文本渲染，每条最多 1024 字节。这里验证的是内嵌页面之间的命令和事件隔离，窗口仍共享进程与 PHP 状态。

每个页面独立维护请求序号、Promise 和监听器。首次订阅前每种事件最多缓存 32 条，取消最后一个监听器后丢弃新事件。日志页先订阅再读取快照，读取期间暂存实时事件，按递增序号去重。恢复接收和重开窗口均以快照为准，超过保留上限的历史不会补回。

## 第七期交互示例

主窗口提供“日志”菜单。拖入文件只填充文件名，勾选全局快捷键后可用 Ctrl + Alt + L 打开日志窗口。切换显示器按钮逐次移动主窗口，只有一个显示器时将窗口居中。以 `typephp-log://open` 为首个参数启动会打开日志窗口。快捷键默认关闭。

## 验证

~~~sh
php -n -d disable_functions=shell_exec tests/phase3.php
node tests/phase3.js
php -n tests/phase7.php
TYPEPHP_DUAL_SELFTEST=1 TYPEPHP_DUAL_EXPECT_LINK=1 timeout 25s .build/dual-window typephp-log://check
~~~

前两项分别验证真实 PHP 分派函数和两种平台注入脚本。最后一项需要 Linux 图形会话。自检用两个真实页面检查伪造来源写入、定向事件、重复打开、暂停与恢复、关闭后写入、重开和带子窗口退出。应输出 DUAL_SELFTEST=PASS 并以 0 退出。手动关闭、超时或异常退出均不算通过。普通启动不加载自检脚本，也不接受测试命令。

## 框架边界与插件取舍

保留在核心的能力包括窗口标识、原生生命周期、请求与响应、定向事件、订阅清理和内嵌资源加载。两类应用都需要这些能力。日志保留、窗口可用命令、服务管理和数据库操作由应用决定。

第五期已把通知、剪贴板和对话框拆成[可选插件](../framework/README.md)。示例使用 logs 和 interaction 插件，在自检模式下额外注册 test 插件。示例没有编入三个系统插件的 PHP 绑定。FlyEnv 使用同一注册表，托盘配置和退出策略仍由 FlyEnv 管理。基础平台 C ABI 仍在各自的后端源文件内。

## 2026-12-30 验证记录

Linux x86-64 使用 TypePHP 264a4bc1、PHPX fc40463 和 ZTS PHP 8.5.14 串行构建两个程序。检查示例的构建日志与可执行文件符号，存在 php_desktop_run，未链接 FlyEnv 路由和 php_webview_open。

- 修复关闭请求发出后仍向即将销毁的页面回送响应的问题。调试模式下，修复前连续 3 次出现 WebKit 的 Unsupported result type，修复后连续 3 次双窗口自检均通过且未再出现该错误。
- FlyEnv 的 54 项 IPC 检查、导航、容器、线程及连续 3 轮 WebView 自检通过。第一至三期 PHP 和 Node 测试通过。
- 构建仍有 GTK3 托盘 API 弃用告警和 FlyEnv 原有的类型转换提示。WebKit 启动仍提示 JavaScriptCore 接管信号 10。macOS 和 Windows 尚未构建和实测。
