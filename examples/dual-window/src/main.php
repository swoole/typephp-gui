<?php

function dual_page(string $name): string
{
    $html = (string)file_get_contents(__DIR__ . '/../ui/' . $name . '.html');
    $style = (string)file_get_contents(__DIR__ . '/../ui/style.css');
    $test = getenv('TYPEPHP_DUAL_SELFTEST') === '1'
        ? (string)file_get_contents(__DIR__ . '/../ui/selftest.js') : '';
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

function dual_dispatch(string $source, string $request): string
{
    static $history = [];
    static $sequence = 0;
    $req = json_decode($request, true);
    $id = is_array($req) && isset($req['id']) && is_int($req['id']) ? (int)$req['id'] : 0;
    $cmd = is_array($req) && isset($req['cmd']) && is_string($req['cmd']) ? (string)$req['cmd'] : '';
    $payload = is_array($req) && isset($req['payload']) && is_array($req['payload']) ? $req['payload'] : [];
    $result = [];
    $error = '';
    // Only the host-supplied label selects the command set.
    if ($id <= 0) {
        $error = 'invalid request';
    } elseif ($source === 'main' && $cmd === 'open_log') {
        if (desktop_open('log', 'TypePHP · 日志', dual_page('log')) !== 1) {
            $error = '无法打开日志窗口';
        }
    } elseif ($source === 'main' && $cmd === 'append') {
        $text = isset($payload['text']) && is_string($payload['text']) ? trim((string)$payload['text']) : '';
        if ($text === '' || strlen($text) > 1024) {
            $error = '日志不能为空或超过 1024 字节';
        } else {
            $sequence++;
            $entry = ['seq' => $sequence, 'text' => $text];
            $history[] = $entry;
            if (count($history) > 100) {
                $history = array_slice($history, -100);
            }
            desktop_emit('log', 'log_entry', (string)json_encode($entry));
            $result = ['seq' => $sequence];
        }
    } elseif ($source === 'log' && $cmd === 'snapshot') {
        $result = ['entries' => $history];
    } elseif ($source === 'log' && $cmd === 'ready') {
        desktop_emit('main', 'log_ready', '{}');
    } elseif ($source === 'log' && $cmd === 'close') {
        desktop_close('log');
    } elseif (getenv('TYPEPHP_DUAL_SELFTEST') === '1' && dual_test_command($source, $cmd)) {
        $result = [];
    } else {
        $error = 'command not allowed';
    }
    return (string)json_encode(['id' => $id, 'ok' => $error === '', 'result' => $result, 'error' => $error]);
}

function dual_test_command(string $source, string $cmd): bool
{
    if ($source === 'log' && ($cmd === 'test_paused' || $cmd === 'test_done')) {
        desktop_emit('main', $cmd, '{}');
    } elseif ($source === 'main' && $cmd === 'test_resume') {
        desktop_emit('log', 'test_resume', '{}');
    } elseif (($source === 'main' && $cmd === 'test_pass') || $cmd === 'test_fail') {
        dual_result($cmd);
        desktop_close('main');
    } else {
        return false;
    }
    return true;
}

function main(): void
{
    $status = desktop_run('TypePHP · 窗口示例', dual_page('main'), 'dual_dispatch');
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
