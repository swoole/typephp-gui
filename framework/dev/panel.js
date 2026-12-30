function installDesktopTools(label) {
    if (window.top !== window || !window.typephp) return;
    const api = window.typephp;
    const entries = [];
    let draw = () => {};
    function record(kind, name, detail) {
        entries.unshift([kind, String(name).slice(0, 80), detail]);
        if (entries.length > 80) entries.pop();
        draw();
    }

    // Only record command names, durations and outcomes. Payloads may contain credentials.
    const invoke = api.invoke;
    api.invoke = function (cmd, payload, options) {
        const start = performance.now();
        const duration = () => Math.round(performance.now() - start) + ' ms';
        return invoke(cmd, payload, options).then(value => {
            record('成功', cmd, duration());
            return value;
        }, error => {
            record('失败', cmd, duration());
            throw error;
        });
    };
    window.addEventListener('webview:event', e => {
        if (e.detail && e.detail.event) record('事件', e.detail.event, '');
    });
    window.addEventListener('error', e => record('错误', 'JavaScript', '行 ' + e.lineno));
    window.addEventListener('unhandledrejection', () => record('错误', 'Promise', ''));

    window.addEventListener('DOMContentLoaded', () => {
        const host = document.createElement('div');
        host.id = 'typephp-devtools';
        const root = host.attachShadow({mode: 'open'});
        root.innerHTML = '<style>' +
            ':host{all:initial;position:fixed;bottom:12px;right:12px;z-index:2147483647;color:#e9f4f3;font:13px/1.55 system-ui,sans-serif}' +
            'button{background:#142a33;color:inherit;border:1px solid #597079;border-radius:8px;padding:6px 11px;font:inherit;cursor:pointer}' +
            '#toggle{float:right}section{background:#10232b;border-radius:12px;padding:14px;box-shadow:0 8px 25px #0004;margin-bottom:6px;width:min(375px,78vw)}' +
            'header,li{display:flex;align-items:center;gap:10px}header{justify-content:space-between}ul{padding:0;overflow:auto;max-height:43vh;margin:8px 0 0}' +
            'li{border-top:1px solid #30454d;padding:6px 0}code{flex:1;overflow-wrap:anywhere;color:#b3d5e1}b{color:#83e8ba}b[data-fail]{color:#ffa59e}' +
            '</style><section hidden><header><strong></strong><button id="clear">清空</button></header><ul></ul></section><button id="toggle">IPC</button>';
        const section = root.querySelector('section');
        const list = root.querySelector('ul');
        root.querySelector('strong').textContent = 'TypePHP · ' + label;
        draw = () => {
            if (section.hidden) return;
            list.textContent = entries.length ? '' : '等待命令或事件';
            for (const [kind, name, detail] of entries) {
                const row = document.createElement('li');
                const status = document.createElement('b');
                if (kind === '失败' || kind === '错误') status.dataset.fail = '';
                status.textContent = kind;
                const text = document.createElement('code');
                text.textContent = name;
                row.append(status, text, detail);
                list.appendChild(row);
            }
        };
        root.querySelector('#toggle').onclick = () => { section.hidden = !section.hidden; draw(); };
        root.querySelector('#clear').onclick = () => { entries.length = 0; draw(); };
        document.body.appendChild(host);
    });

    // This private message never enters the application's command registry.
    const transport = window.chrome?.webview || window.webkit?.messageHandlers?.typephp;
    const timer = setInterval(() => transport.postMessage('typephp:dev:poll'), 350);
    window.addEventListener('pagehide', () => clearInterval(timer), {once: true});
}
