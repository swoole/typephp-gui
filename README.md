# TypePHP GUI

TypePHP GUI 是面向 TypePHP 应用的桌面框架。PHP 负责应用逻辑，HTML、CSS 和 JavaScript 渲染界面。框架提供原生窗口、系统 WebView、按窗口授权的 IPC、桌面插件和 `tpg` 开发工具。

Composer 包名为 `swoole/typephp-gui`，采用 [MIT 许可证](LICENSE)。编译器单独安装。TypePHP Box 是使用这个包的独立应用。

## 从源码运行

准备 PHP 8.4+、Python 3.9+、TypePHP 编译器以及相互匹配的 PHPX 和 Embed PHP。将 `PHP_HOME` 和 `PHPX_HOME` 指向安装前缀。Linux 的示例配置使用 x86-64 的 GTK3、X11 和 WebKitGTK 4.1 开发包。macOS 需要 Xcode 命令行工具。Windows 需要 VS x64、WebView2 Runtime 和 [WebView2 SDK 下载脚本](scripts/fetch-webview2-sdk.ps1)，在应用根目录运行该脚本。

在框架根目录执行以下命令。第一条命令可按实际安装位置修改。未设置 `TPC` 时，工具会查找 Composer 安装的编译器和同级的 `typephp-compiler` 或 `compiler` 目录。

```sh
export TPC=/path/to/typephp-compiler/bin/tpc.php
export PHP_BIN="$PHP_HOME/bin/php"
bin/tpg --dual dev
```

退出双窗口示例后，可以在同级目录创建单窗口应用。

```sh
bin/tpg init ../hello --id com.example.hello
cd ../hello
../typephp-gui/bin/tpg dev
```

`init` 生成应用源码、界面、Composer 清单和三份平台配置。它不会复制框架。使用源码工具时，`tpg` 通过临时配置引用当前 SDK。关闭命令后项目配置保持原样。加上 `--template dual-window` 可创建双窗口应用。

## 使用 Composer

包发布到所用的 Composer 仓库后，可在生成的应用目录执行以下命令。现有 TypePHP 项目可先运行 `composer require "swoole/typephp-gui:^0.1 || dev-main"`，再参考模板配置工程的 `sources` 和 `embedded-files`。

```sh
composer install
vendor/bin/tpg build
vendor/bin/tpg run --no-build
vendor/bin/tpg types --check
```

SDK 作为源码参与 AOT 编译。Composer 提供依赖解析和命令入口，`*.stub.php` 是原生绑定声明。Windows 可通过 `php vendor/bin/tpg` 启动工具。用 `PYTHON` 指定 Python 可执行文件。

## 开发与验证

- [开发手册](framework/README.md) 介绍编译、预览、IPC、线程边界、插件授权、类型声明和离线测试。
- [双窗口示例](docs/DUAL_WINDOW.md) 展示定向事件与不同窗口的权限。
- [单窗口模板](examples/starter/src/main.php) 展示最小应用的注册表和入口。
- [宿主绑定](framework/host/desktop.stub.php) 定义应用能调用的窗口与托盘接口。

执行 `python3 -B scripts/export-sdk.py` 可生成独立源码包 `dist/typephp-gui-sdk.zip`。压缩包包含框架、模板、文档、CLI、测试和许可证。使用者仍需准备原生工具链。
