<?php
require __DIR__ . '/../framework/core/Registry.php';
require __DIR__ . '/../framework/plugins/interaction/Interaction.php';
require __DIR__ . '/../examples/dual-window/src/main.php';
require __DIR__ . '/../framework/plugins/clipboard/Clipboard.php';
require __DIR__ . '/../framework/plugins/notification/Notification.php';
require __DIR__ . '/../framework/plugins/dialog/Dialog.php';

function desktop_dev_build(): int { return 0; }
function desktop_dev_root(): string { return ''; }
function check(bool $condition, string $why): void {
    if (!$condition) throw new RuntimeException($why);
}

putenv('TYPEPHP_DUAL_SELFTEST=1');
putenv('TYPEPHP_DESKTOP_SCHEMA=1');
ob_start();
main();
$schema = json_decode(ob_get_clean(), true, 512, JSON_THROW_ON_ERROR);
check($schema['development'] === false, 'unexpected development mode');
check($schema['windows'] === ['main', 'log'], 'window list');
check(count($schema['commands']) === 11, 'test commands leaked');
check($schema['commands']['append']['windows'] === ['main'], 'append grant');
check($schema['commands']['snapshot']['windows'] === ['log'], 'snapshot grant');
check($schema['commands']['append']['types']['payload'] === '{ text: string }', 'missing signature');

$registry = desktop_registry([
    desktop_clipboard_plugin(), desktop_notification_plugin('private title'), desktop_dialog_plugin('private title'),
], ['main' => ['notify', 'dialog_confirm'], 'worker' => ['clipboard_read']]);
$schema = desktop_schema($registry, ['main']);
check(array_keys($schema['commands']) === ['notify', 'dialog_confirm'], 'ungranted or internal command exposed');
check(!str_contains(json_encode($schema), 'private title'), 'configuration leaked');
check(!str_contains(json_encode($schema), 'desktop_notification_command'), 'handler leaked');
try {
    desktop_registry([desktop_plugin('app', 'dual_log_command', ['open'], [], ['other' => []])], []);
    throw new RuntimeException('accepted misspelled signature');
} catch (InvalidArgumentException $expected) {
    check(str_contains($expected->getMessage(), 'signature'), 'wrong error');
}
foreach ([['payload' => 42], ['result' => ' '], ['typo' => 'string']] as $signature) {
    try {
        desktop_registry([desktop_plugin('logs', 'dual_log_command', ['append'], [], ['append' => $signature])], []);
        throw new RuntimeException('accepted malformed signature');
    } catch (InvalidArgumentException $expected) {
        check(str_contains($expected->getMessage(), 'invalid type'), 'wrong type error');
    }
}
echo "Phase 6 schema checks passed\n";
