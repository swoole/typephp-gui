<?php

function webview_dialog_open(string $window, string $title, string $default_dir, string $filters_json, int $multiple): void {}
function webview_dialog_select_dir(string $window, string $title, string $default_dir): void {}
function webview_dialog_save(string $window, string $title, string $default_path, string $filters_json): void {}
function webview_dialog_message(string $window, string $title, string $message, int $kind): void {}
function webview_dialog_confirm(string $window, string $title, string $message): void {}
