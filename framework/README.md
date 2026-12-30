# TypePHP GUI 开发手册

从[项目首页](../README.md)了解工具链和安装方式。下文以源码仓库和 Composer 应用为例。

## 创建项目

需要 Python 3.9+、TypePHP 编译器、配套 PHPX 和 Embed PHP。Linux x86-64 验证使用 TypePHP 264a4bc1、PHPX fc40463、ZTS PHP 8.5.14 和 GTK3（含 X11 后端）、libX11、WebKitGTK 4.1 开发包。请根据本机安装位置配置 `PHP_HOME`、`PHPX_HOME`，并设置 `TPC` 为编译器入口的绝对路径。`PHP_BIN` 默认为 PATH 中的 php。构建时请遵守本机的资源限制。

~~~sh
export TPC=/path/to/compiler/bin/tpc.php
export PHP_BIN="$PHP_HOME/bin/php"
bin/tpg init ../hello --id com.example.hello
cd ../hello
../typephp-gui/bin/tpg dev
~~~

默认模板演示由 PHP 处理问候并累计次数。输入名字并发送，再编辑 `ui/style.css` 保存，页面刷新后再次发送可看到计数继续累加。传入 `--template dual-window` 创建带日志子窗口的项目。目标目录必须尚不存在。应用名默认取目录名，可用 `--name` 指定小写字母开头、最长 32 位的小写字母、数字与连字符组合。应用通过 Composer 引用框架。

在安装了依赖的应用目录中使用下列命令。本地开发时可把 `vendor/bin/tpg` 替换为 `../typephp-gui/bin/tpg`。也可使用 `python3 /path/to/typephp-gui/desktop.py --project .` 加上对应子命令。

| 命令 | 用途 |
| --- | --- |
| `vendor/bin/tpg dev` | 编译、生成声明、启动窗口并监听前端改动。加 `--no-build` 复用开发版 |
| `vendor/bin/tpg build --dev` | 只构建开发版并生成声明 |
| `vendor/bin/tpg build` | 构建内嵌资源的普通版本并生成声明 |
| `vendor/bin/tpg run` | 构建并启动普通版本。加 `--no-build` 复用已有程序 |
| `vendor/bin/tpg types` | 从普通版导出声明。加 `--dev` 读取开发版，加 `--check` 只检查差异 |

输出目录为 `.build/desktop/<应用名>/dev` 和 `.build/desktop/<应用名>/app`。`build --output-dir DIR` 可为打包指定独立输出目录，`--php-version` 向编译器传递目标 PHP 版本。默认以单任务构建，专用 CI 运行器设置 `TYPEPHP_DEDICATED_CI=1` 后按逻辑 CPU 数配置。Windows 请在构建前将匹配的运行库放在相应输出目录或加入 PATH，生成声明时工具也需要执行程序。

## 预览和调试

`dev` 通过临时文件通知本地窗口，无需网络端口。只有带 `TYPEPHP_DESKTOP_DEV` 编译选项的程序能读取工作目录的 UI 或加载调试面板。每个窗口独立刷新，PHP 请求、窗口和后台任务继续运行，页面内的表单、JavaScript 变量和未完成的 Promise 会随文档一起销毁。

工具监听 `ui` 下的 HTML、CSS 和 JS。页面渲染函数 `desktop_page($label)` 通过 `desktop_ui_read` 读取的文件会使用磁盘新内容。新增文件也需要在渲染函数中引用。修改 PHP、原生代码、通过资源协议读取的内嵌文件或项目配置后，请退出并重新执行 `dev`。修改调试面板后重启预览即可。

点击窗口右下角的 **IPC** 查看最近 80 条记录，包括命令名、耗时、成功或失败、事件名和 JavaScript 错误位置。面板不记录参数、响应正文或异常文本。业务返回带有 error 字段的正常响应仍显示为调用成功。

## 运行双窗口示例

在 SDK 根目录执行 `bin/tpg --dual dev`。也可直接编译示例。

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
| plugins | 对话框、剪贴板、通知和桌面交互的可选 PHP 与原生绑定 |

调用 desktop_run(appId, title, html, dispatcher) 创建 main。appId 使用 1 至 48 个 ASCII 字母、数字、点、下划线或连字符，不可仅为 . 或 ..。不同应用应使用不同 ID，以区分 Windows 的浏览器数据目录和窗口类。desktop_open(label, title, html) 新建或聚焦窗口。desktop_close(label) 通过系统发起关闭，子窗口实际销毁后 main 收到 window_closed。desktop_emit(label, event, payload_json) 只向指定窗口投递事件。

需要接管主窗口生命周期时，在 `desktop_run` 前调用 `desktop_configure($assets, $cleanup, $single, $selftest)`。前两个参数是 PHP 函数名，可用空字符串禁用。资源回调接收路径，校验后返回内嵌资源字节。清理回调在事件循环退出、窗口释放前执行，必须先停止并回收所有向窗口发送事件的线程。启用单实例时，已有实例会收到激活请求，新进程的 `desktop_run` 返回 2。正常退出返回 0，初始化或自检失败返回 1。普通运行将自检参数传 0。

`webview_on_event` 注册主窗口事件回调。收到 `close_requested` 时返回 0 可取消关闭。初始位置、CSP 和托盘接口见[宿主声明](host/desktop.stub.php)。工作线程仅可使用 `webview_emit` 向主窗口发送 JSON 事件。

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

下表中的路径相对于 GUI 包根目录。上例需要在应用工程的 sources 列表加上 `vendor/swoole/typephp-gui/framework/plugins/clipboard`，并把 app_dispatch 作为 desktop_run 的第四个参数。页面可使用 await window.typephp.invoke('hello')。日志窗口请求 clipboard_write 会被拒绝，两个窗口均无 clipboard_read 权限。调用返回的 Promise 由当前页面自己的请求 ID 关联。

| 工程中添加的目录 | 注册函数 | 可授权命令 |
| --- | --- | --- |
| framework/plugins/clipboard | desktop_clipboard_plugin() | clipboard_read、clipboard_write |
| framework/plugins/notification | desktop_notification_plugin(title) | notify |
| framework/plugins/interaction | desktop_interaction_plugin(menus, shortcut) | menu_set、shortcut_set、file_drop_set、monitors、monitor_center、deep_link_take |
| framework/plugins/dialog | desktop_dialog_plugin(title) | dialog_open、dialog_select_dir、dialog_save、dialog_message、dialog_confirm |

对话框结果经 dialog_result 事件发回来源窗口。用 const stop = window.typephp.on('dialog_result', callback) 订阅，调用 stop() 取消。插件按构建目标选择，基础平台后端仍提供完整的 C ABI。没有运行时加载第三方动态库的入口。

## 原生桌面交互

双窗口工程已包含 `framework/plugins/interaction`。单窗口工程可把该目录加入三份配置的 sources。宿主定义菜单和快捷键，再按窗口逐项授予命令。

~~~php
$plugin = desktop_interaction_plugin([
    'logs' => ['title' => '日志', 'items' => ['open' => '打开日志窗口', 'clear' => '清空输入框']],
], 'L');
$routes = desktop_registry([$plugin], [
    'main' => ['menu_set', 'shortcut_set', 'file_drop_set', 'monitors', 'monitor_center', 'deep_link_take'],
]);
~~~

~~~js
const bridge = window.typephp;
bridge.on('menu_item', ({id}) => console.log(id));
bridge.on('file_drop', ({paths}) => console.log(paths.length));
bridge.on('global_shortcut', () => console.log('快捷键已触发'));
await bridge.invoke('menu_set', {preset: 'logs'});
await bridge.invoke('file_drop_set', {enabled: true});
const {displays} = await bridge.invoke('monitors');
if (displays.length) await bridge.invoke('monitor_center', {index: 0});
~~~

- `menu_set` 仅限 main。每次显示一个菜单组，最多 16 项。传空字符串移除菜单。macOS 使用系统菜单栏，保留应用退出项。
- `shortcut_set` 仅限 main。用户选择开启时传 `{enabled: true}`，关闭时传 `false` 作为 enabled 的值。每个应用支持一个 Ctrl + Alt + A 到 Z 快捷键，macOS 对应 Control + Option 和美式键位。窗口销毁时自动释放。检查返回的 `ok`，快捷键被占用时会失败。
- `file_drop_set` 按窗口启用或关闭。接收文件的窗口得到最多 32 个路径，每个最多 8192 字节。示例只把文件名填入输入框，不读取内容，不自动提交。Windows 需要支持 Controller4 的 WebView2。
- `monitors` 每次返回当前工作区坐标、尺寸、主显示器和当前显示器标记。坐标按系统窗口单位表示，可为负。用本次结果的数组下标调用 `monitor_center`。显示器热插拔后重新枚举。Linux 的全局快捷键和指定位置移动依赖 X11，原生 Wayland 会返回 `ok: false`。

### 接收应用链接

在 `desktop_run` 前调用 `desktop_prepare_links('typephp-log')`。主窗口完成初始化后调用 `deep_link_take`，返回值中的 url 为空字符串代表队列已空。macOS 还可监听 `deep_link_available` 后再取。每次取出一条，队列最多 16 条。仅接受指定小写协议、带 `://` 的 ASCII URL，最多 2048 字节，非 ASCII 字符需百分号编码。建议对应用支持的动作逐个匹配。双窗口示例只处理 `typephp-log://open`，可直接验证。

~~~sh
.build/desktop/dual-window/app/dual-window typephp-log://open
~~~

Linux 和 Windows 从进程第一个参数接收链接，每次激活会启动新实例。macOS 也接收系统发送的打开 URL 事件。安装包需另行配置协议关联，例如 Linux 的 x-scheme-handler 与 %u、Windows 的 URL Protocol 与带引号的 %1、macOS 的 CFBundleURLTypes。SDK 不修改用户系统的默认关联。应用应使用专属协议名。

## 生成 IPC 类型

在 `desktop_plugin` 的第五个参数为命令声明 TypeScript 类型，第四个参数仍是私有宿主选项。

~~~php
desktop_plugin('logs', 'dual_log_command', ['append', 'snapshot'], [], [
    'append' => ['payload' => '{ text: string }', 'result' => '{ seq: number }'],
    'snapshot' => ['payload' => 'void', 'result' => '{ entries: { seq: number; text: string }[] }'],
]);
~~~

模板在 `main()` 开头处理 `TYPEPHP_DESKTOP_SCHEMA=1`，通过 `desktop_print_schema($routes, ['main', 'log'])` 导出公开窗口的命令、授权和签名后退出。只列出应用实际公开的窗口。工具根据这个输出生成 `types/desktop.d.ts`。无参数用 `void`，省略签名时参数为可选的键值对象，结果为 `unknown`。类型用于编辑器和编译期检查，PHP 仍需验证实际输入和权限。

在每个应用的 TypeScript 工程中单独包含自己的声明文件。`window.typephp` 默认提供所有公开窗口的命令并集，可显式按窗口限制命令。

~~~ts
const logView: DesktopBridge<'log'> = window.typephp;
const data = await logView.invoke('snapshot');
// logView.invoke('append', { text: 'x' }) 将报类型错误
~~~

`types --check` 对比已编译程序和当前声明，发现差异时以非零状态退出，不会覆盖文件。修改 PHP 签名后需重新编译。`build` 会自动更新声明，在 CI 中可接着执行 `git diff --exit-code -- types/desktop.d.ts` 检查仓库中的声明是否同步。

## 离线验证

~~~sh
php -n -d disable_functions=shell_exec tests/phase3.php
node tests/phase3.js
php -n -d disable_functions=shell_exec tests/phase5.php
php -n tests/phase6.php
php -n tests/phase7.php
node tests/phase7.js
python3 -B tests/phase6.py
tsc --noEmit --strict --lib es2020,dom tests/phase6-types.ts
~~~

普通 PHP 测试使用记录调用的模拟绑定，不会改写真实剪贴板或打开对话框。图形自检通过时输出 DUAL_SELFTEST=PASS。

类型回归测试需要 TypeScript。Linux 图形环境下，可在 SDK 根目录运行 `python3 -B tests/phase6-preview.py /path/to/hello/.build/desktop/hello/dev/hello`。使用刚从默认模板编译出的开发版，测试仅修改临时项目中的页面并自动退出。
