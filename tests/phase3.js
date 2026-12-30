// Evaluate the shared JS macro with the two actual platform transports.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const header = fs.readFileSync(__dirname + '/../framework/webview/webview_ipc.h', 'utf8');
const macro = header.split('#define TYPEPHP_BRIDGE_JS_IMPL(POST)')[1].split('#if')[0];
const transports = [...header.matchAll(/TYPEPHP_BRIDGE_JS_IMPL\("([^"]+)"\)/g)];
assert.equal(transports.length, 2);
function start(post) {
    const data = [];
    const host = {postMessage: raw => data.push(JSON.parse(raw))};
    let receive;
    const window = {
        webkit: {messageHandlers: {typephp: host}}, chrome: {webview: host},
        addEventListener(type, cb) {
            assert.equal(type, 'webview:event');
            receive = cb;
        }
    };
    const script = macro.match(/"(?:[^"\\]|\\.)*"|POST/g)
        .map(token => token === 'POST' ? post : JSON.parse(token)).join('');
    vm.runInNewContext(script, {window, location: {href: 'about:blank'}, setTimeout, clearTimeout});
    return {api: window.typephp, data, emit: (event, payload) => receive({detail: {event, payload}})};
}
async function exercise(post) {
    const main = start(post);
    const log = start(post);
    const first = main.api.invoke('open_log');
    const second = log.api.invoke('snapshot');
    assert.equal(main.data[0].id, 1);
    assert.equal(log.data[0].id, 1);
    log.api._resolve({id: 1, ok: true, result: 'child'});
    main.api._resolve({id: 1, ok: true, result: 'root'});
    assert.deepEqual(await Promise.all([first, second]), ['root', 'child']);
    const seen = [];
    const add = x => seen.push(x);
    log.emit('log_entry', 1);
    const stop = log.api.on('log_entry', add);
    log.api.on('log_entry', add);
    main.emit('log_entry', 9);
    log.emit('log_entry', 2);
    stop();
    log.emit('log_entry', 3);
    log.api.on('log_entry', add);
    log.emit('log_entry', 4);
    log.api.off('log_entry');
    log.emit('log_entry', 5);
    log.api.on('log_entry', add);
    const fresh = start(post);
    fresh.emit('log_entry', 6);
    fresh.api.on('log_entry', add);
    fresh.api.on('constructor', add);
    fresh.emit('constructor', 7);
    assert.deepEqual(seen, [1, 2, 4, 6, 7]);
}
(async () => {
    for (const [, post] of transports) await exercise(post);
    console.log('phase3 JS OK');
})().catch(error => { console.error(error); process.exitCode = 1; });
