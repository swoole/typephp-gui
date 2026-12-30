<?php

function desktop_dialog_plugin(string $title): array
{
    return desktop_plugin('dialog', 'desktop_dialog_command', [
        'dialog_open', 'dialog_select_dir', 'dialog_save', 'dialog_message', 'dialog_confirm',
    ], ['title' => $title], [
        'dialog_open' => ['payload' => '{ title?: string; default_dir?: string; filters?: string[][]; multiple?: boolean }', 'result' => '{ opened: boolean }'],
        'dialog_select_dir' => ['payload' => '{ title?: string; default_dir?: string }', 'result' => '{ opened: boolean }'],
        'dialog_save' => ['payload' => '{ title?: string; default_path?: string; filters?: string[][] }', 'result' => '{ opened: boolean }'],
        'dialog_message' => ['payload' => '{ title?: string; message: string; kind?: number }', 'result' => '{ shown: boolean }'],
        'dialog_confirm' => ['payload' => '{ title?: string; message: string }', 'result' => '{ opened: boolean }'],
    ]);
}

function desktop_dialog_command(string $window, string $cmd, array $payload, array $options): array
{
    $title = (string)($payload['title'] ?? $options['title']);
    $message = (string)($payload['message'] ?? '');
    $dir = (string)($payload['default_dir'] ?? '');
    $filters = isset($payload['filters']) && is_array($payload['filters'])
        ? (string)json_encode($payload['filters']) : '[]';
    if ($cmd === 'dialog_open') {
        $multiple = isset($payload['multiple']) && $payload['multiple'] === true ? 1 : 0;
        webview_dialog_open($window, (string)($payload['title'] ?? 'Select file'), $dir, $filters, $multiple);
    } elseif ($cmd === 'dialog_select_dir') {
        webview_dialog_select_dir($window, (string)($payload['title'] ?? 'Select folder'), $dir);
    } elseif ($cmd === 'dialog_save') {
        webview_dialog_save($window, (string)($payload['title'] ?? 'Save file'),
            (string)($payload['default_path'] ?? ''), $filters);
    } elseif ($cmd === 'dialog_message') {
        webview_dialog_message($window, $title, $message, (int)($payload['kind'] ?? 0));
        return ['shown' => true];
    } else {
        webview_dialog_confirm($window, $title, $message);
    }
    return ['opened' => true];
}
