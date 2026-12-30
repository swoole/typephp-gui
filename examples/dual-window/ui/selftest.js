// Runs in the actual documents, with separate JS worlds and a shared PHP host.
(() => {
    let failed = false;
    function fail(error) {
        if (failed) return;
        failed = true;
        console.error(error);
        api.invoke('test_fail');
    }
    function check(condition, message) {
        if (!condition) throw new Error(message);
    }
    const watch = (name, fn) => api.on(name, data => Promise.resolve().then(() => fn(data)).catch(fail));
    setTimeout(() => fail('timeout'), 15000);
    if (document.querySelector('#open')) {
        let closed = 0, ready = 0;
        const write = async seq => {
            const reply = await api.invoke('append', {text: '日志 <' + seq + '>'});
            check(reply.seq === seq, 'unexpected sequence');
        };
        watch('log_entry', () => fail('log event reached main'));
        watch('log_ready', async () => {
            check(++ready === closed + 1, 'duplicate child');
            await api.invoke('open_log'); // Focus the same instance.
            await write(closed ? 4 : 1);
        });
        watch('test_paused', async () => {
            await write(2);
            await api.invoke('test_resume');
        });
        watch('window_closed', async ({label}) => {
            check(label === 'log' && ++closed === 1, 'wrong close event');
            await write(3);
            await api.invoke('open_log');
        });
        watch('test_done', () => {
            check(!failed && closed === 1 && ready === 2, 'missing lifecycle events');
            api.invoke('test_pass'); // Close the parent with one active child.
        });
        setup.then(async ([menu, drop, shortcut, url]) => {
            check(menu.ok && drop.ok && shortcut.ok, 'desktop integration');
            if (window.checkLink) check(url === 'typephp-log://check', 'startup URL');
            check(!(await api.invoke('deep_link_take')).url, 'duplicate startup URL');
            const {displays} = await api.invoke('monitors');
            check(displays.length > 0 && displays.every(m => m.width > 0 && m.height > 0), 'work areas');
            check(!(await api.invoke('monitor_center', {index: displays.length})).ok, 'invalid index');
            check((await api.invoke('menu_set', {preset: ''})).ok, 'menu removal');
            check((await api.invoke('menu_set', {preset: 'logs'})).ok, 'menu recreation');
            await api.invoke('open_log');
        }).catch(fail);
    } else {
        let received = 0;
        const denied = Promise.all(['append', 'file_drop_set', 'menu_set', 'shortcut_set',
            'monitor_center', 'monitors', 'deep_link_take'].map(cmd =>
            api.invoke(cmd, {source: 'main', label: 'main', text: 'forbidden'})
                .then(() => false, e => e.message === 'command not allowed'))).then(results => results.every(Boolean));
        watch('log_ready', () => fail('main event reached log'));
        const remove = watch('log_entry', async entry => {
            check(++received === 1 && await denied, 'duplicate event or writable log');
            check(last === entry.seq && list.lastChild.textContent === '日志 <' + last + '>', 'render');
            if (last === 1) {
                remove();
                pause();
                await api.invoke('test_paused');
            } else {
                check(last === 4 && list.children.length === 4, 'history after reopen');
                await api.invoke('test_done');
            }
        });
        watch('test_resume', async () => {
            check(last === 1, 'received while paused');
            const stop = api.on('log_entry', () => fail('replayed after unsubscribe'));
            stop();
            await resume();
            check(last === 2 && list.children.length === 2, 'history after resume');
            await api.invoke('close');
        });
    }
})();
