<?php

/** UI-thread API. The dispatcher receives the native window label and the raw request. */
function desktop_run(string $appId, string $title, string $html, string $dispatcher): int {}
function desktop_open(string $label, string $title, string $html): int {}
function desktop_close(string $label): int {}
function desktop_emit(string $label, string $event, string $payload_json): int {}
