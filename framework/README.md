# TypePHP Desktop SDK

这是可单独构建应用的源码 SDK。解压后在包含 project.dual.linux.yml 的根目录操作。自建项目时可直接复制 framework 目录，再参考 examples/dual-window 的 PHP 入口和三份工程配置。示例仅使用两个窗口和内存日志。

## 运行示例

需要 TypePHP 编译器、配套 PHPX 和 Embed PHP。Linux 验证使用 TypePHP 264a4bc1、PHPX fc40463、ZTS PHP 8.5.14 和 GTK3、WebKitGTK 4.1 开发包。TPC 指向编译器的 bin/tpc.php。请按本机资源约束在受限构建环境运行。

~~~sh
php -n "$TPC" project.dual.linux.yml --job 1 --build-dir .build/dual -o dual-window
./dual-window
TYPEPHP_DUAL_SELFTEST=1 timeout 25s ./dual-window
~~~

macOS 使用 project.dual.macos.yml 和 Xcode 命令行工具。Windows 使用 project.dual.windows.yml、VS x64、WebView2 Runtime 和脚本 scripts/fetch-webview2-sdk.ps1 准备的 SDK。把 sdk/windows/WebView2Loader.dll 与匹配的 PHPX、PHP、mpdecimal 运行库放在 exe 同目录。配置文件分别只选择当前系统的后端。

## 组成与线程边界

| 目录 | 用途 |
| --- | --- |
| webview | 窗口生命周期、系统 WebView 后端、JS 桥、定向事件和系统能力 C ABI |
| core | PHP 命令注册、按原生来源授权、JSON 请求分派、插件与宿主之间的窗口查找接口 |
| host | 可复用的多窗口 PHP 绑定，管理唯一主事件循环与窗口销毁 |
| plugins | 对话框、剪贴板和通知三个可选的 PHP 与原生绑定目录 |

调用 desktop_run(appId, title, html, dispatcher) 创建 main。appId 使用 1 至 48 个 ASCII 字母、数字、点、下划线或连字符，不可仅为 . 或 ..。不同应用应使用不同 ID，以区分 Windows 的浏览器数据目录和窗口类。desktop_open(label, title, html) 新建或聚焦窗口。desktop_close(label) 通过系统发起关闭，子窗口实际销毁后 main 收到 window_closed。desktop_emit(label, event, payload_json) 只向指定窗口投递事件。

同一应用的窗口共享 UI 线程和 PHP 请求。宿主把来源标签和请求 JSON 分开传给分派函数。权限绑定标签，重开同名窗口会沿用该标签的权限。只加载应用信任的内嵌文档。请求中的 source、label 和 origin 不能证明页面身份。耗时任务通过 TypePHP 的 std::thread() 调度，工作线程使用独立的请求状态。请在 UI 线程调用窗口和系统插件，避免将窗口指针传入工作线程。

## 注册命令与授权

插件描述符包含名称、处理函数、命令列表和宿主选项。先注册，再列出每个窗口可用的命令。重复插件、重名命令、不存在的处理函数、未注册的授权项均会报错。未授权的命令在执行处理函数前返回错误。处理函数按顺序接收原生来源、命令、参数、宿主选项，返回数组。抛出异常会拒绝调用，返回含 error 字段的数组仍属于正常业务响应。

~~~php
function hello_handler(string $window, string $cmd, array $payload, array $options): array
{
    return ['window' => $window, 'greeting' => $options['text']];
}

function app_dispatch(string $source, string $json): string
{
    static $routes = [];
    if (count($routes) === 0) {
        $routes = desktop_registry([
            desktop_plugin('example', 'hello_handler', ['hello'], ['text' => '你好']),
            desktop_clipboard_plugin(),
        ], [
            'main' => ['hello', 'clipboard_write'],
            'log' => ['hello'],
        ]);
    }
    return desktop_dispatch($routes, $source, $json);
}
~~~

上例需要在工程的 sources 列表加上 framework/plugins/clipboard，并把 app_dispatch 作为 desktop_run 的第四个参数。页面可使用 await window.typephp.invoke('hello')。日志窗口请求 clipboard_write 会被拒绝，两个窗口均无 clipboard_read 权限。调用返回的 Promise 由当前页面自己的请求 ID 关联。

| 工程中添加的目录 | 注册函数 | 可授权命令 |
| --- | --- | --- |
| framework/plugins/clipboard | desktop_clipboard_plugin() | clipboard_read、clipboard_write |
| framework/plugins/notification | desktop_notification_plugin(title) | notify |
| framework/plugins/dialog | desktop_dialog_plugin(title) | dialog_open、dialog_select_dir、dialog_save、dialog_message、dialog_confirm |

对话框结果经 dialog_result 事件发回来源窗口。用 const stop = window.typephp.on('dialog_result', callback) 订阅，调用 stop() 取消。插件按构建目标选择，基础平台后端仍提供完整的 C ABI。没有运行时加载第三方动态库的入口。

## 离线验证

~~~sh
php -n -d disable_functions=shell_exec tests/phase3.php
node tests/phase3.js
php -n -d disable_functions=shell_exec tests/phase5.php
~~~

普通 PHP 测试使用记录调用的模拟绑定，不会改写真实剪贴板或打开对话框。图形自检通过时输出 DUAL_SELFTEST=PASS。
