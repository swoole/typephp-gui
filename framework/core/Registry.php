<?php

/** A plugin declares the complete command set it implements. Only the host grants access. */
function desktop_plugin(string $name, string $handler, array $commands, array $options = []): array
{
    return ['name' => $name, 'handler' => $handler, 'commands' => $commands, 'options' => $options];
}

/** Build a request-local routing table. Reject ambiguous declarations before dispatch. */
function desktop_registry(array $plugins, array $permissions): array
{
    $names = [];
    $routes = [];
    foreach ($plugins as $plugin) {
        $name = (string)$plugin['name'];
        $handler = (string)$plugin['handler'];
        if ($name === '' || isset($names[$name]) || !function_exists($handler)
            || !is_array($plugin['commands']) || count($plugin['commands']) === 0) {
            throw new InvalidArgumentException('invalid or duplicate plugin: ' . $name);
        }
        $names[$name] = true;
        foreach ($plugin['commands'] as $command) {
            if (!is_string($command) || !preg_match('/^[a-z][a-z0-9_.-]*$/D', $command)
                || isset($routes[$command])) {
                throw new InvalidArgumentException('invalid or duplicate command in ' . $name);
            }
            $routes[$command] = ['plugin' => $name, 'handler' => $handler,
                'options' => $plugin['options'], 'windows' => []];
        }
    }
    foreach ($permissions as $label => $commands) {
        if (!is_string($label) || !preg_match('/^[a-zA-Z0-9_-]{1,64}$/D', $label) || !is_array($commands)) {
            throw new InvalidArgumentException('invalid window permissions');
        }
        foreach ($commands as $cmd) {
            if (!is_string($cmd) || !isset($routes[$cmd])) {
                throw new InvalidArgumentException('unregistered command for ' . $label);
            }
            $routes[$cmd]['windows'][$label] = true;
        }
    }
    return $routes;
}

function desktop_allowed(array $routes, string $source, string $cmd): bool
{
    return isset($routes[$cmd]['windows'][$source]) && $routes[$cmd]['windows'][$source] === true;
}

/** The native host supplies source separately. No request field selects a handler or window. */
function desktop_dispatch(array $routes, string $source, string $json): string
{
    $id = 0;
    try {
        $req = json_decode($json, true);
        if (!is_array($req) || !isset($req['id']) || !is_int($req['id']) || $req['id'] <= 0) {
            throw new InvalidArgumentException('invalid request');
        }
        $id = (int)$req['id'];
        $cmd = isset($req['cmd']) && is_string($req['cmd']) ? (string)$req['cmd'] : '';
        $origin = $req['origin'] ?? '';
        if (!is_string($origin) || ($origin !== '' && $origin !== 'about:blank'
            && strpos($origin, 'typephp://') !== 0) || !desktop_allowed($routes, $source, $cmd)) {
            throw new RuntimeException('command not allowed');
        }
        $payload = $req['payload'] ?? [];
        if (!is_array($payload)) {
            throw new InvalidArgumentException('invalid payload');
        }
        $route = $routes[$cmd];
        $result = call_user_func((string)$route['handler'], $source, $cmd, $payload, $route['options']);
        if (!is_array($result)) {
            throw new RuntimeException('invalid plugin result');
        }
        return (string)json_encode(['id' => $id, 'ok' => true, 'result' => $result],
            JSON_INVALID_UTF8_SUBSTITUTE | JSON_THROW_ON_ERROR);
    } catch (Throwable $error) {
        return (string)json_encode(['id' => $id, 'ok' => false, 'error' => $error->getMessage()],
            JSON_INVALID_UTF8_SUBSTITUTE);
    }
}
