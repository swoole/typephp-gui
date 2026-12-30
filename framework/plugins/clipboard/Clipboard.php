<?php

function desktop_clipboard_plugin(): array
{
    return desktop_plugin('clipboard', 'desktop_clipboard_command', ['clipboard_read', 'clipboard_write']);
}

function desktop_clipboard_command(string $window, string $cmd, array $payload, array $options): array
{
    if ($cmd === 'clipboard_read') {
        return ['text' => webview_clipboard_read($window)];
    }
    $text = (string)($payload['text'] ?? '');
    webview_clipboard_write($window, $text);
    return ['ok' => true, 'bytes' => strlen($text)];
}
