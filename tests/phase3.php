<?php
// Exercise the example's real PHP dispatcher with a recording window host.
require __DIR__ . '/../framework/core/Registry.php';
require __DIR__ . '/../framework/plugins/interaction/Interaction.php';
require __DIR__ . '/../examples/dual-window/src/main.php';
function desktop_dev_root(): string { return ''; }
putenv('TYPEPHP_DUAL_SELFTEST');
$events = [];
$open = false;
function desktop_open(string $label, string $title, string $html): int
{
    global $open;
    check($label === 'log' && str_contains($html, 'id="pause"'), 'wrong page');
    check(!str_contains($html, 'test_pass'), 'test in normal page');
    $open = true;
    return 1;
}
function desktop_close(string $label): int
{
    global $open;
    check($label === 'log', 'child closed main');
    $open = false;
    return 1;
}
function desktop_emit(string $label, string $event, string $payload): int
{
    global $events, $open;
    if ($label === 'log' && !$open) return 0;
    $events[] = [$label, $event, json_decode($payload, true)];
    return 1;
}
function check(bool $ok, string $why): void
{
    if (!$ok) throw new RuntimeException($why);
}
function request(string $source, string $cmd, mixed $text = '', bool $ok = true): array
{
    $json = json_encode(['id' => 1, 'cmd' => $cmd, 'source' => 'main',
        'payload' => ['label' => 'main', 'text' => $text]]);
    $reply = json_decode(dual_dispatch($source, $json), true);
    check($reply['id'] === 1 && $reply['ok'] === $ok, $source . ' ' . $cmd);
    if (!$ok) check(isset($reply["error"]) && !isset($reply["result"]), "invalid rejection");
    return $reply["result"] ?? [];
}

check(json_decode(dual_dispatch('main', '{'), true)['ok'] === false, 'invalid JSON');
foreach (['append', 'open_log', 'test_done', 'test_pass', 'db_sql_query'] as $cmd) {
    request('log', $cmd, 'forbidden', false);
}
foreach (['snapshot', 'close', 'ready', 'test_pass', 'test_fail'] as $cmd) {
    request('main', $cmd, '', false);
}
request('unknown', 'append', 'forbidden', false);
foreach ([' ', [], str_repeat('a', 1025)] as $bad) request('main', 'append', $bad, false);
check(!$events && !$open, 'unexpected side effects');
request('main', 'open_log');
request('log', 'ready');
request('main', 'append', '第一条');
request('log', 'close');
for ($i = 2; $i <= 105; $i++) request('main', 'append', (string)$i);
check($events === [['main', 'log_ready', []], ['log', 'log_entry', ['seq' => 1, 'text' => '第一条']]], 'routing');
request('main', 'open_log');
$history = request('log', 'snapshot')['entries'];
check(array_column($history, 'seq') === range(6, 105), 'bounded history after reopen');
echo "phase3 PHP OK\n";
