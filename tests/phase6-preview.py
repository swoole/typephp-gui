"""Linux GUI test. Pass the path to a dev binary built from the starter template."""
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import desktop

FIRST = """
window.addEventListener('DOMContentLoaded', async () => {
    await window.typephp.invoke('greet', {name: 'first'});
});
"""
SECOND = """
window.addEventListener('DOMContentLoaded', async () => {
    const api = window.typephp;
    const value = await api.invoke('greet', {name: 'private-payload'});
    if (value.count !== 2 || document.title !== 'Reloaded') return;
    if (getComputedStyle(document.body).getPropertyValue('--test').trim() !== 'loaded') return;
    try { await api.invoke('not_registered'); return; } catch (e) {}
    const panel = document.querySelector('#typephp-devtools').shadowRoot;
    panel.querySelector('#toggle').click();
    const rows = panel.querySelector('ul').textContent;
    if (!rows.includes('greet') || !rows.includes('失败') || rows.includes('private-payload')) return;
    panel.querySelector('#clear').click();
    if (panel.querySelectorAll('li').length) return;
    await api.invoke('quit');
});
"""


def run(binary):
    with tempfile.TemporaryDirectory(prefix='desktop preview ') as tmp:
        root = Path(tmp) / 'preview'
        desktop.init(root)
        exe = root / '.build/desktop/preview/dev/preview'
        exe.parent.mkdir(parents=True)
        shutil.copy2(binary, exe)
        ui = root / 'ui'
        (ui / 'app.js').write_text(FIRST)
        env = dict(desktop.environment(), HOME=tmp, XDG_CACHE_HOME=tmp, XDG_CONFIG_HOME=tmp,
                   XDG_DATA_HOME=tmp, TMPDIR=tmp)
        log = root / 'preview.log'
        with log.open('w') as out:
            proc = subprocess.Popen([sys.executable, '-B', desktop.ROOT / 'desktop.py', '--project', root, 'dev', '--no-build'],
                                    cwd=root, stdout=out, stderr=subprocess.STDOUT, env=env,
                                    start_new_session=True)
            try:
                for attempt in range(100):
                    if 'Watching ' in log.read_text() or proc.poll() is not None:
                        break
                    time.sleep(.1)
                time.sleep(2)
                if proc.poll() is not None:
                    raise RuntimeError(log.read_text())
                # Three edits in the same watch interval should cause one document reload.
                html = ui / 'index.html'
                html.write_text(html.read_text().replace('<title>preview</title>', '<title>Reloaded</title>'))
                with (ui / 'style.css').open('a') as style:
                    style.write('\nbody { --test: loaded; }\n')
                (ui / 'app.js').write_text(SECOND)
                status = proc.wait(timeout=12)
                text = log.read_text()
                if status or text.count('Reloading UI #') != 1:
                    raise RuntimeError(text)
                print(text, 'Development preview passed')
            finally:
                if proc.poll() is None:
                    os.killpg(proc.pid, signal.SIGTERM)
                    proc.wait(timeout=4)
                    print(log.read_text(), file=sys.stderr)


if __name__ == '__main__':
    run(Path(sys.argv[1]).resolve(strict=True))
