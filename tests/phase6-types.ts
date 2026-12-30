/// <reference path="../examples/dual-window/types/desktop.d.ts" />

const logBridge: DesktopBridge<'log'> = window.typephp;
const mainBridge: DesktopBridge<'main'> = window.typephp;
const snapshot: Promise<{ entries: { seq: number; text: string }[] }> = logBridge.invoke('snapshot');
const appended: Promise<{ seq: number }> = mainBridge.invoke('append', { text: 'ok' }, { timeout: 800 });
window.typephp.invoke('open_log');
// @ts-expect-error Only the main window can append.
logBridge.invoke('append', { text: 'x' });
// @ts-expect-error Appending requires a payload.
mainBridge.invoke('append');
// @ts-expect-error Text must be a string.
mainBridge.invoke('append', { text: 1 });
// @ts-expect-error A snapshot takes no payload.
logBridge.invoke('snapshot', { text: 'x' });
// @ts-expect-error Private test commands are not exported.
window.typephp.invoke('test_pass');
const monitors: Promise<{ displays: { width: number }[] }> = mainBridge.invoke('monitors');
mainBridge.invoke('monitor_center', { index: 0 });
// @ts-expect-error Log windows cannot register global shortcuts.
logBridge.invoke('shortcut_set', { enabled: true });
// @ts-expect-error The host chooses the actual key.
mainBridge.invoke('shortcut_set', { enabled: true, key: 'P' });
