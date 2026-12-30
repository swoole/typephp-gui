// Exercise the application-side handlers with a recording bridge.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const source = fs.readFileSync(__dirname + '/../examples/dual-window/ui/main.html', 'utf8');
const main = source.split('<script>')[1].split('</script>')[0];
const tick = () => new Promise(resolve => setImmediate(resolve));

async function run(link) {
    const events = {}, calls = [], nodes = {};
    const document = {querySelector: key => nodes[key] ||= {focus() {}}};
    const typephp = {
        on(key, cb) { events[key] = cb; },
        async invoke(cmd, payload) {
            calls.push([cmd, payload]);
            if (cmd === 'deep_link_take') return {url: link};
            if (cmd === 'monitors') return {displays: [{current: true}, {current: false}]};
            if (cmd === 'shortcut_set') return {ok: !payload.enabled};
            return {ok: true};
        }
    };
    const ctx = vm.createContext({window: {typephp}, document});
    vm.runInContext(main, ctx);
    await vm.runInContext('setup', ctx);
    assert.equal(calls.filter(([cmd]) => cmd === 'open_log').length, Number(link === 'typephp-log://open'));
    calls.length = 0;
    events.file_drop({paths: ['/tmp/有 空格.log', 'C:\\docs\\readme.txt']});
    assert.equal(nodes['#text'].value, '有 空格.log、readme.txt');
    assert.equal(calls.length, 0);
    events.menu_item({id: 'clear'});
    assert.equal(nodes['#text'].value, '');
    nodes['#shortcut'].checked = true;
    await nodes['#shortcut'].onchange();
    assert.equal(nodes['#shortcut'].checked, false);
    assert.equal(nodes['#shortcut'].disabled, false);
    events.global_shortcut();
    events.menu_item({id: 'open'});
    await tick();
    assert.equal(calls.filter(([cmd]) => cmd === 'open_log').length, 2);
    await nodes['#display'].onclick();
    const [cmd, args] = calls.pop();
    assert.equal(cmd, 'monitor_center');
    assert.equal(args.index, 1);
}
(async () => {
    await run('typephp-log://open');
    await run('typephp-log://open?cmd=other');
    console.log('Phase 7 UI checks passed');
})().catch(error => { console.error(error); process.exitCode = 1; });
