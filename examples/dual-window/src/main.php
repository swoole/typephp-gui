<?php

function desktop_page(string $name): string
{
    $html = desktop_ui_read(__DIR__ . '/../ui', $name . '.html');
    $style = desktop_ui_read(__DIR__ . '/../ui', 'style.css');
    $test = getenv('TYPEPHP_DUAL_SELFTEST') === '1'
        ? (string)file_get_contents(__DIR__ . '/../ui/selftest.js') : '';
    if ($test !== '' && getenv('TYPEPHP_DUAL_EXPECT_LINK') === '1') {
        $test = 'window.checkLink = true;' . $test;
    }
    $html = (string)str_replace('<!--style-->', '<style>' . $style . '</style>', $html);
    return (string)str_replace('<!--test-->', '<script>' . $test . '</script>', $html);
}

function dual_result(string $value): string
{
    static $status = '';
    if ($value !== '') {
        $status = $value;
    }
    return $status;
}

function dual_registry(): array
{
    static $routes = [];
    if (count($routes) === 0) {
        $plugins = [desktop_plugin('logs', 'dual_log_command', [
            'append', 'open_log', 'snapshot', 'ready', 'close',
        ], [], [
            'append' => ['payload' => '{ text: string }', 'result' => '{ seq: number }'],
            'open_log' => ['payload' => 'void', 'result' => '[]'],
            'snapshot' => ['payload' => 'void', 'result' => '{ entries: { seq: number; text: string }[] }'],
            'ready' => ['payload' => 'void', 'result' => '[]'],
            'close' => ['payload' => 'void', 'result' => '[]'],
        ])];
        $plugins[] = desktop_interaction_plugin([
            'logs' => ['title' => '日志', 'items' => ['open' => '打开日志窗口', 'clear' => '清空输入框']],
        ], 'L');
        $permissions = [
            'main' => ['append', 'open_log', 'menu_set', 'file_drop_set', 'shortcut_set',
                'monitors', 'monitor_center', 'deep_link_take'],
            'log' => ['snapshot', 'ready', 'close'],
        ];
        if (getenv('TYPEPHP_DUAL_SELFTEST') === '1' && getenv('TYPEPHP_DESKTOP_SCHEMA') !== '1') {
            $plugins[] = desktop_plugin('test', 'dual_test_command', [
                'test_paused', 'test_done', 'test_resume', 'test_pass', 'test_fail',
            ]);
            $permissions['main'] = array_merge($permissions['main'], ['test_resume', 'test_pass', 'test_fail']);
            $permissions['log'] = array_merge($permissions['log'], ['test_paused', 'test_done', 'test_fail']);
        }
        $routes = desktop_registry($plugins, $permissions);
    }
    return $routes;
}

function dual_dispatch(string $source, string $request): string
{
    return desktop_dispatch(dual_registry(), $source, $request);
}

function dual_log_command(string $source, string $cmd, array $payload, array $options): array
{
    static $history = [];
    static $sequence = 0;
    if ($cmd === 'open_log') {
        if (desktop_open('log', 'TypePHP · 日志', desktop_page('log')) !== 1) {
            throw new RuntimeException('无法打开日志窗口');
        }
    } elseif ($cmd === 'append') {
        $text = isset($payload['text']) && is_string($payload['text']) ? trim((string)$payload['text']) : '';
        if ($text === '' || strlen($text) > 1024) {
            throw new InvalidArgumentException('日志不能为空或超过 1024 字节');
        }
        $sequence++;
        $entry = ['seq' => $sequence, 'text' => $text];
        $history[] = $entry;
        if (count($history) > 100) {
            $history = array_slice($history, -100);
        }
        desktop_emit('log', 'log_entry', (string)json_encode($entry));
        return ['seq' => $sequence];
    } elseif ($cmd === 'snapshot') {
        return ['entries' => $history];
    } elseif ($cmd === 'ready') {
        desktop_emit('main', 'log_ready', '{}');
    } elseif ($cmd === 'close') {
        desktop_close($source);
    }
    return [];
}

function dual_test_command(string $source, string $cmd, array $payload, array $options): array
{
    if ($cmd === 'test_paused' || $cmd === 'test_done') {
        desktop_emit('main', $cmd, '{}');
    } elseif ($cmd === 'test_resume') {
        desktop_emit('log', 'test_resume', '{}');
    } else {
        dual_result($cmd);
        desktop_close('main');
    }
    return [];
}

function main(): void
{
    if (getenv('TYPEPHP_DESKTOP_SCHEMA') === '1') {
        desktop_print_schema(dual_registry(), ['main', 'log']);
        return;
    }
    desktop_prepare_links('typephp-log');
    $status = desktop_run('com.typephp.dual-window', 'TypePHP · 窗口示例', desktop_page('main'), 'dual_dispatch');
    if (getenv('TYPEPHP_DUAL_SELFTEST') === '1') {
        if ($status !== 0 || dual_result('') !== 'test_pass') {
            echo "DUAL_SELFTEST=FAIL\n";
            exit(1);
        }
        echo "DUAL_SELFTEST=PASS\n";
    } elseif ($status !== 0) {
        exit(1);
    }
}
