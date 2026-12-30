<?php

function desktop_native_menu(string $label, string $title, string $items): int {}
function desktop_native_drop(string $label, int $enabled): int {}
function desktop_native_shortcut(string $label, string $key): int {}
function desktop_native_monitors(string $label): string {}
function desktop_native_center(string $label, int $index): int {}
function desktop_native_protocol(string $scheme): void {}
function desktop_native_link(string $label): string {}
