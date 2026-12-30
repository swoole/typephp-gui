<?php

/** UI-thread API. The dispatcher receives the native window label and the raw request. */
function desktop_run(string $appId, string $title, string $html, string $dispatcher): int {}
function desktop_open(string $label, string $title, string $html): int {}
function desktop_close(string $label): int {}
function desktop_emit(string $label, string $event, string $payload_json): int {}

/** Optional main-window callbacks. Configure before desktop_run. */
function desktop_configure(string $assets, string $cleanup, int $single, int $selftest): void {}
function webview_emit(string $event, string $payload_json): void {}
function webview_on_event(string $handler): void {}
function webview_close(int $force): void {}
function webview_hide(): void {}
function webview_quit(): void {}
function webview_navigate(string $url): void {}
function webview_set_csp(string $csp): void {}
function webview_focus(): void {}
function webview_tray_set_icon(string $icon_data): void {}
function webview_tray_set_tooltip(string $tooltip): void {}
function webview_tray_set_menu(string $items_json): void {}
function webview_tray_show(): void {}
function webview_tray_hide(): void {}
function webview_set_initial_geometry(int $x, int $y, int $width, int $height, int $maximized): void {}
