<?php

function desktop_notification_plugin(string $title): array
{
    return desktop_plugin('notification', 'desktop_notification_command', ['notify'], ['title' => $title]);
}

function desktop_notification_command(string $window, string $cmd, array $payload, array $options): array
{
    $title = (string)($payload['title'] ?? $options['title']);
    webview_notify($window, $title, (string)($payload['message'] ?? ''));
    return ['shown' => true];
}
