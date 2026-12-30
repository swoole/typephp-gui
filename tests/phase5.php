<?php
// Plain PHP tests use the same SDK commands as the native hosts, with recording bindings.
require __DIR__ . '/../framework/core/Registry.php';
require __DIR__ . '/../framework/plugins/clipboard/Clipboard.php';
require __DIR__ . '/../framework/plugins/dialog/Dialog.php';
require __DIR__ . '/../framework/plugins/notification/Notification.php';

$calls = [];
function webview_clipboard_read(string $label): string
{
    $GLOBALS['calls'][] = ['read', $label];
    return '你好';
}
function webview_clipboard_write(string $label, string $value): void
{
    $GLOBALS['calls'][] = ['write', $label, $value];
}
function webview_notify(string $label, string $title, string $message): void
{
    $GLOBALS['calls'][] = ['notify', $label, $title, $message];
}
function webview_dialog_open(string $label, string $title, string $dir, string $filters, int $multiple): void
{
    $GLOBALS['calls'][] = ['dialog', $label, $title, $dir, json_decode($filters, true), $multiple];
}
function fixture_command(string $label, string $cmd, array $payload, array $options): array
{
    if ($cmd === 'fail') throw new RuntimeException('fixture failure');
    return ['label' => $label, 'text' => "\xff"];
}
function check(bool $condition, string $message): void
{
    if (!$condition) throw new RuntimeException($message);
}
function rejected(array $plugins, array $permissions = []): void
{
    try {
        desktop_registry($plugins, $permissions);
    } catch (InvalidArgumentException $e) {
        return;
    }
    throw new RuntimeException('accepted invalid registration');
}
function invoke(array $routes, string $window, string $cmd, array $payload = [], string $origin = ''): array
{
    $request = json_encode(['id' => 8, 'cmd' => $cmd, 'source' => 'main', 'handler' => 'fixture_command',
        'origin' => $origin, 'payload' => $payload]);
    $reply = json_decode(desktop_dispatch($routes, $window, $request), true, 512, JSON_THROW_ON_ERROR);
    check($reply['id'] === 8, 'request ID changed');
    return $reply;
}

$clipboard = desktop_clipboard_plugin();
$fixture = desktop_plugin('fixture', 'fixture_command', ['status', 'fail']);
rejected([$fixture, $fixture]);
rejected([$fixture, desktop_plugin('other', 'fixture_command', ['status'])]);
rejected([desktop_plugin('x', 'unregistered_handler', ['status'])]);
rejected([desktop_plugin('x', 'fixture_command', [''])]);
rejected([$fixture], ['main' => ['notify']]);
rejected([$fixture], ['*' => ['status']]);
$routes = desktop_registry([$clipboard, $fixture, desktop_dialog_plugin('App'), desktop_notification_plugin('App')], [
    'main' => ['clipboard_write', 'notify', 'dialog_open', 'fail'],
    'log' => ['clipboard_read', 'status'],
]);
foreach ([['main', 'clipboard_read'], ['log', 'clipboard_write'], ['log', 'notify'],
          ['other', 'clipboard_read'], ['main', 'dialog_confirm'], ['main', 'unknown']] as [$label, $command]) {
    $reply = invoke($routes, $label, $command, ['label' => 'main', 'source' => 'main']);
    check(!$reply['ok'] && $reply['error'] === 'command not allowed', 'denied command ' . $command);
}
check(!invoke($routes, 'main', 'notify', [], 'https://example.invalid')['ok'], 'invalid origin');
check(!invoke(desktop_registry([$clipboard], []), 'log', 'clipboard_read')['ok'], 'leaked grant');
foreach (['{', '{}', '{"cmd":"notify","id":0}', '{"cmd":"notify","id":1,"payload":7}'] as $invalid) {
    $reply = json_decode(desktop_dispatch($routes, 'main', $invalid), true);
    check($reply['ok'] === false, 'malformed request');
}
check(!$calls, 'native call before authorization');
check(invoke($routes, 'main', 'clipboard_write', ['text' => '你好'])['result']['bytes'] === 6, 'UTF-8 bytes');
check(invoke($routes, 'log', 'clipboard_read')['result']['text'] === '你好', 'clipboard read');
check(invoke($routes, 'main', 'notify', ['message' => 'ok'])['result']['shown'], 'notification');
$filters = [['Images', '*.png']];
check(invoke($routes, 'main', 'dialog_open', ['multiple' => true, 'filters' => $filters])['result']['opened'], 'dialog');
check($calls === [['write', 'main', '你好'], ['read', 'log'], ['notify', 'main', 'App', 'ok'],
    ['dialog', 'main', 'Select file', '', $filters, 1]], 'incorrect target or parameters');
check(invoke($routes, 'log', 'status')['result'] === ['label' => 'log', 'text' => "\u{fffd}"], 'result encoding');
check(invoke($routes, 'main', 'fail')['error'] === 'fixture failure', 'handler exception');
echo "Phase 5 SDK checks passed\n";
