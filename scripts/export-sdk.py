#!/usr/bin/env python3
"""Export a standalone SDK source archive, sample, platform projects and offline tests."""
from pathlib import Path
import tempfile
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]


def sources():
    yield 'framework/README.md'
    yield from ('README.md', 'LICENSE', 'composer.json', 'bin/tpg', 'desktop.py',
                'docs/DUAL_WINDOW.md', 'scripts/export-sdk.py', '.gitignore')
    yield 'tests/phase7.php'
    yield 'tests/phase7.js'
    yield 'tests/phase7-linux.cc'
    yield 'tests/phase6.php'
    yield 'tests/phase6.py'
    yield 'tests/phase6-preview.py'
    yield 'tests/phase6-types.ts'
    yield 'examples/dual-window/types/desktop.d.ts'
    yield 'scripts/fetch-webview2-sdk.ps1'
    yield 'tests/phase3.php'
    yield 'tests/phase3.js'
    yield 'tests/phase5.php'
    for platform in ('linux', 'windows', 'macos'):
        yield f'project.dual.{platform}.yml'
    for folder in ('framework', 'examples/dual-window', 'examples/starter'):
        for file in sorted((ROOT / folder).rglob('*')):
            if file.suffix in ('.php', '.cc', '.h', '.mm', '.js', '.css', '.html'):
                yield file.relative_to(ROOT).as_posix()


def export():
    target = ROOT / 'dist/typephp-gui-sdk.zip'
    target.parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as temp:
        pending = Path(temp) / target.name
        with ZipFile(pending, 'w') as archive:
            for name in sources():
                file = ROOT / name
                if file.is_symlink() or not file.resolve().is_relative_to(ROOT):
                    raise ValueError(f'Expected local SDK source {name}')
                item = ZipInfo(name)
                item.create_system = 3
                item.external_attr = (0o100755 if name == 'bin/tpg' else 0o100644) << 16
                archive.writestr(item, file.read_bytes(), compress_type=ZIP_DEFLATED)
        pending.replace(target)
    print(target)


if __name__ == '__main__':
    export()
