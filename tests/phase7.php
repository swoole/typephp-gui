<?php
require __DIR__ . '/../framework/core/Registry.php';
require __DIR__ . '/../framework/plugins/interaction/Interaction.php';
require __DIR__ . '/../examples/dual-window/src/main.php';

$calls = [];
function desktop_native_menu(string $label, string $title, string $items): int
{
    $GLOBALS['calls'][] = [$label, $title, json_decode($items, true)];
    return 1;
}
function desktop_native_shortcut(string $label, string $key): int
{
    $GLOBALS['calls'][] = [$label, $key];
    return $key === '' ? 1 : 0; // Simulate another app owning Ctrl+Alt+L.
}
function desktop_native_drop(string $label, int $enabled): int
{
    $GLOBALS['calls'][] = [$label, $enabled];
    return 1;
}
function desktop_native_monitors(string $label): string
{
    $GLOBALS['calls'][] = [$label];
    return '[{"x":-1024,"y":0,"width":1024,"height":768,"primary":false,"current":true}]';
}
function desktop_native_center(string $label, int $index): int
{
    $GLOBALS['calls'][] = [$label, $index];
    return $index === 0 ? 1 : 0;
}
function desktop_native_protocol(string $scheme): void { $GLOBALS['calls'][] = [$scheme]; }
function desktop_native_link(string $label): string
{
    $GLOBALS['calls'][] = [$label];
    return 'typephp-log://open';
}
function check(bool $ok): void
{
    if (!$ok) throw new RuntimeException('Unexpected interaction behavior');
}
function invoke(string $window, string $cmd, array $payload = [], bool $allowed = true): array
{
    $payload['label'] = 'main';
    $request = json_encode(['id' => 7, 'cmd' => $cmd, 'payload' => $payload, 'source' => 'main']);
    $response = json_decode(dual_dispatch($window, $request), true, 512, JSON_THROW_ON_ERROR);
    check($response['id'] === 7 && $response['ok'] === $allowed);
    return $response['result'] ?? [];
}

foreach (['log', 'worker', 'unknown'] as $source) {
    foreach (['menu_set', 'file_drop_set', 'shortcut_set', 'monitors', 'monitor_center', 'deep_link_take'] as $cmd) {
        invoke($source, $cmd, ['enabled' => true, 'preset' => 'logs', 'index' => 0], false);
    }
}
foreach ([-1, 0.5, '0', true, 65536, null] as $invalid) {
    invoke('main', 'monitor_center', ['index' => $invalid], false);
}
invoke('main', 'shortcut_set', ['enabled' => 1], false);
invoke('main', 'file_drop_set', ['enabled' => 'false'], false);
invoke('main', 'menu_set', ['preset' => 'unregistered'], false);
foreach (['http', 'https', 'file', 'typephp', 'javascript', 'a b', 'my://url'] as $scheme) {
    try {
        desktop_prepare_links($scheme);
        throw new RuntimeException('invalid scheme accepted');
    } catch (InvalidArgumentException $expected) {}
}
check(!$calls);
desktop_prepare_links('typephp-log');
check(array_pop($calls) === ['typephp-log']);
check(invoke('main', 'menu_set', ['preset' => 'logs', 'items' => [['id' => 'custom']]])['ok']);
check(array_pop($calls)[2][0] === ['id' => 'open', 'label' => '打开日志窗口']);
check(invoke('main', 'menu_set', ['preset' => ''])['ok']);
check(array_pop($calls) === ['main', '', []]);
check(!invoke('main', 'shortcut_set', ['enabled' => true, 'key' => 'X'])['ok']);
check(array_pop($calls) === ['main', 'L']);
check(invoke('main', 'shortcut_set', ['enabled' => false])['ok']);
check(array_pop($calls) === ['main', '']);
check(invoke('main', 'file_drop_set', ['enabled' => true])['ok']);
check(array_pop($calls) === ['main', 1]);
check(invoke('main', 'monitors')['displays'][0]['x'] === -1024);
check(invoke('main', 'monitor_center', ['index' => 0])['ok']);
check(!invoke('main', 'monitor_center', ['index' => 1])['ok']);
check(invoke('main', 'deep_link_take')['url'] === 'typephp-log://open');
echo "Phase 7 desktop integration checks passed\n";
