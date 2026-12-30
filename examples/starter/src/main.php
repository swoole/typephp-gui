<?php

function desktop_page(string $window): string
{
    $ui = __DIR__ . '/../ui';
    $html = desktop_ui_read($ui, 'index.html');
    $html = (string)str_replace('/*STYLE*/', desktop_ui_read($ui, 'style.css'), $html);
    return (string)str_replace('/*SCRIPT*/', desktop_ui_read($ui, 'app.js'), $html);
}

function starter_registry(): array
{
    static $routes = [];
    if (count($routes) === 0) {
        $plugin = desktop_plugin('app', 'starter_command', ['greet', 'quit'], [], [
            'greet' => ['payload' => '{ name: string }', 'result' => '{ message: string; count: number }'],
            'quit' => ['payload' => 'void', 'result' => '[]'],
        ]);
        $routes = desktop_registry([$plugin], ['main' => ['greet', 'quit']]);
    }
    return $routes;
}

function starter_command(string $window, string $cmd, array $payload, array $options): array
{
    static $count = 0;
    if ($cmd === 'quit') {
        desktop_close($window);
        return [];
    }
    $name = trim((string)($payload['name'] ?? ''));
    if ($name === '') {
        throw new InvalidArgumentException('请输入名字');
    }
    $count++;
    return ['message' => '你好，' . $name, 'count' => $count];
}

function starter_dispatch(string $window, string $request): string
{
    return desktop_dispatch(starter_registry(), $window, $request);
}

function main(): void
{
    if (getenv('TYPEPHP_DESKTOP_SCHEMA') === '1') {
        desktop_print_schema(starter_registry(), ['main']);
        return;
    }
    if (desktop_run('__APP_ID__', '__APP_NAME__', desktop_page('main'), 'starter_dispatch') !== 0) {
        exit(1);
    }
}
