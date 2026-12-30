<?php

/** Configure once before desktop_run. This does not change OS associations. */
function desktop_prepare_links(string $scheme): void
{
    if (!preg_match('/^[a-z][a-z0-9+.-]{1,31}$/D', $scheme)
        || in_array($scheme, ['http', 'https', 'file', 'data', 'javascript', 'typephp'], true)) {
        throw new InvalidArgumentException('expected an application URL scheme');
    }
    desktop_native_protocol($scheme);
}

/** Native menu text and the global shortcut are always selected by the PHP host. */
function desktop_interaction_plugin(array $menus, string $shortcut = ''): array
{
    if ($shortcut !== '' && !preg_match('/^[A-Z]$/D', $shortcut)) {
        throw new InvalidArgumentException('expected an uppercase shortcut key');
    }
    $presets = [];
    foreach ($menus as $name => $menu) {
        $title = $menu['title'] ?? '';
        $items = $menu['items'] ?? [];
        if (!is_string($name) || $name === '' || !is_string($title) || trim($title) === ''
            || str_contains($title, "\0") || !is_array($items) || count($items) < 1 || count($items) > 16) {
            throw new InvalidArgumentException('invalid menu preset');
        }
        $entries = [];
        foreach ($items as $id => $text) {
            if (!is_string($id) || !preg_match('/^[a-z][a-z0-9_.-]{0,63}$/D', $id)
                || !is_string($text) || trim($text) === '' || strlen($text) > 256
                || str_contains($text, "\0")) {
                throw new InvalidArgumentException('invalid menu item');
            }
            $entries[] = ['id' => $id, 'label' => $text];
        }
        $presets[$name] = ['title' => $title, 'entries' => $entries];
    }
    return desktop_plugin('interaction', 'desktop_interaction_command', [
        'menu_set', 'file_drop_set', 'shortcut_set', 'monitors', 'monitor_center', 'deep_link_take',
    ], ['menus' => $presets, 'shortcut' => $shortcut], [
        'menu_set' => ['payload' => '{ preset: string }', 'result' => '{ ok: boolean }'],
        'file_drop_set' => ['payload' => '{ enabled: boolean }', 'result' => '{ ok: boolean }'],
        'shortcut_set' => ['payload' => '{ enabled: boolean }', 'result' => '{ ok: boolean }'],
        'monitors' => ['payload' => 'void', 'result' => '{ displays: { x: number; y: number; width: number; height: number; primary: boolean; current: boolean }[] }'],
        'monitor_center' => ['payload' => '{ index: number }', 'result' => '{ ok: boolean }'],
        'deep_link_take' => ['payload' => 'void', 'result' => '{ url: string }'],
    ]);
}

function desktop_interaction_command(string $window, string $cmd, array $payload, array $options): array
{
    if ($cmd === 'monitors') {
        return ['displays' => json_decode(desktop_native_monitors($window), true, 512, JSON_THROW_ON_ERROR)];
    }
    if ($cmd === 'monitor_center') {
        $index = $payload['index'] ?? null;
        if (!is_int($index) || $index < 0 || $index > 65535) {
            throw new InvalidArgumentException('invalid monitor index');
        }
        return ['ok' => desktop_native_center($window, (int)$index) === 1];
    }
    if ($cmd === 'file_drop_set' || $cmd === 'shortcut_set') {
        if (!is_bool($payload['enabled'] ?? null)) {
            throw new InvalidArgumentException('expected boolean enabled');
        }
        $enabled = $payload['enabled'] === true;
        if ($cmd === 'file_drop_set') {
            return ['ok' => desktop_native_drop($window, $enabled ? 1 : 0) === 1];
        }
    }
    if ($window !== 'main') {
        throw new RuntimeException('application action requires main');
    }
    if ($cmd === 'deep_link_take') {
        return ['url' => desktop_native_link($window)];
    }
    if ($cmd === 'shortcut_set') {
        $key = (string)$options['shortcut'];
        if ($key === '') throw new RuntimeException('no shortcut configured');
        return ['ok' => desktop_native_shortcut($window, $payload['enabled'] === true ? $key : '') === 1];
    }
    $name = $payload['preset'] ?? null;
    if ($cmd !== 'menu_set' || !is_string($name)) {
        throw new InvalidArgumentException('expected a menu preset');
    }
    if ($name === '') return ['ok' => desktop_native_menu($window, '', '[]') === 1];
    if (!isset($options['menus'][$name])) throw new InvalidArgumentException('unknown menu preset');
    $preset = $options['menus'][$name];
    $json = (string)json_encode($preset['entries'], JSON_THROW_ON_ERROR);
    return ['ok' => desktop_native_menu($window, (string)$preset['title'], $json) === 1];
}
