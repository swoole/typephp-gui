"""No compilation. Exercise project generation, CLI behavior and type output."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import desktop


class DesktopTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix='desktop cli ')
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / 'test-app'

    def test_init(self):
        desktop.init(self.root)
        self.assertFalse((self.root / 'framework').exists())
        manifest = desktop.json.loads((self.root / 'composer.json').read_text())
        self.assertIn('swoole/typephp-gui', manifest['require'])
        self.assertIn("desktop_run('local.typephp.test-app'", (self.root / 'src/main.php').read_text())
        for system in desktop.PLATFORMS:
            config = (self.root / f'project.{system}.yml').read_text()
            self.assertIn('name: test-app', config)
            self.assertIn('vendor/swoole/typephp-gui/framework/webview/' + system, config)
            self.assertNotIn('examples/', config)
            self.assertNotIn('framework/plugins/interaction', config)
        with self.assertRaises(FileExistsError):
            desktop.init(self.root)
        self.assertFalse((self.root / 'cpp').exists())

    def test_dual(self):
        desktop.init(self.root, app_id='com.example.dual', template='dual-window')
        self.assertIn('com.example.dual', (self.root / 'src/main.php').read_text())
        self.assertTrue((self.root / 'ui/log.html').exists())
        for system in desktop.PLATFORMS:
            config = (self.root / f'project.{system}.yml').read_text()
            self.assertIn('framework/plugins/interaction', config)
            self.assertTrue((desktop.ROOT / 'framework/webview' / system / 'interaction.h').is_file())

    def test_recursive_copy(self):
        for path in ('framework', 'examples/starter'):
            with self.assertRaises(ValueError):
                desktop.init(desktop.ROOT / path / 'nested-project')

    def test_empty_commands(self):
        text = desktop.declarations({'windows': ['main'], 'commands': []})
        self.assertIn('interface DesktopCommands {\n}', text)

    def test_names(self):
        for name in ['a/b', 'bad name', '..', 'a\nb']:
            with self.assertRaises(ValueError):
                desktop.init(self.root, name)
        with self.assertRaises(ValueError):
            desktop.init(self.root, app_id='../unsafe')

    def test_build_flags_and_cleanup(self):
        desktop.init(self.root)
        with patch.dict(os.environ, {
            'TPC': str(desktop.ROOT / 'desktop.py'), 'TYPEPHP_DEDICATED_CI': '0', 'MAKEFLAGS': '-j99',
        }):
            dev = desktop.Project(False, True, self.root)
            release = desktop.Project(False, False, self.root)
            self.assertNotEqual(dev.directory, release.directory)
            def compiler(args, *, cwd, env, check):
                self.assertIn('TYPEPHP_DESKTOP_DEV=1', args[3].read_text())
                self.assertEqual(args[args.index('--job') + 1], '1')
                self.assertEqual(env['CARGO_BUILD_JOBS'], '1')
                self.assertNotEqual(env.get('MAKEFLAGS'), '-j99')
                raise subprocess.CalledProcessError(1, args)
            with patch.object(subprocess, 'run', side_effect=compiler):
                with self.assertRaises(subprocess.CalledProcessError):
                    dev.build()
            self.assertFalse(list(self.root.glob('.desktop-dev-*')))
            self.assertNotIn('TYPEPHP_DESKTOP_DEV', release.config.read_text())

    def test_external_sdk_build(self):
        desktop.init(self.root)
        sdk = self.root.parent / 'SDK #1'
        out = self.root / 'bundle'
        project = desktop.Project(False, False, self.root, out)
        def compiler(args, **kwargs):
            self.assertIn(desktop.json.dumps((sdk / 'framework/host').as_posix()), args[3].read_text())
            self.assertEqual(args[args.index('-o') + 1].parent, out)
            self.assertEqual(args[args.index('--php-version') + 1], '8.5')
        with patch.dict(os.environ, {'TPC': str(desktop.ROOT / 'desktop.py')}), \
                patch.object(desktop, 'ROOT', sdk), patch.object(subprocess, 'run', side_effect=compiler):
            project.build('8.5')
        self.assertFalse(list(self.root.glob('.desktop-dev-*')))
        self.assertIn(desktop.VENDOR, project.config.read_text())

    def test_ci_jobs(self):
        with patch.dict(os.environ, {'TYPEPHP_DEDICATED_CI': '1', 'MAKEFLAGS': '-j99'}), \
                patch.object(os, 'cpu_count', return_value=12):
            env, jobs = desktop.build_env()
            self.assertEqual(jobs, '12')
            for key in ('CMAKE_BUILD_PARALLEL_LEVEL', 'PHP_COMPILER_JOBS', 'CARGO_BUILD_JOBS'):
                self.assertEqual(env[key], jobs)
            if desktop.SYSTEM == 'windows':
                self.assertNotIn('MAKEFLAGS', env)
                self.assertTrue(env['CL'].endswith('/MP12'))
            else:
                self.assertEqual(env['MAKEFLAGS'], '-j12')

    def test_environment(self):
        with patch.dict(os.environ, {'TYPEPHP_WEBVIEW_CSP': 'policy', 'TYPEPHP_DESKTOP_SESSION': 'old',
                                    'TYPEPHP_DUAL_SELFTEST': '1', 'TYPEPHP_WEBVIEW_DEBUG': '1'}):
            env = desktop.environment()
            self.assertEqual(env['TYPEPHP_WEBVIEW_CSP'], 'policy')
            for key in ('TYPEPHP_DESKTOP_SESSION', 'TYPEPHP_DUAL_SELFTEST', 'TYPEPHP_WEBVIEW_DEBUG'):
                self.assertNotIn(key, env)

    def test_types(self):
        schema = {'windows': ['main', 'log'], 'commands': {
            'read': {'windows': ['log'], 'types': {'payload': 'void', 'result': '{ text: string }'}},
            'write': {'windows': ['main'], 'types': {'payload': '{ text: string }'}},
        }, 'development': False}
        desktop.init(self.root)
        project = desktop.Project(False, False, self.root)
        project.directory.mkdir(parents=True)
        project.binary.touch()
        with patch.object(subprocess, 'check_output', return_value=desktop.json.dumps(schema)):
            preview = desktop.Project(False, True, self.root)
            preview.directory.mkdir(parents=True)
            preview.binary.touch()
            with self.assertRaisesRegex(ValueError, 'Wrong build mode'):
                preview.generate(False)
            project.generate(False)
            project.generate(True)
            text = project.types.read_text()
            self.assertIn('payload: { text: string }', text)
            self.assertIn('windows: "log"', text)
            self.assertIn('result: unknown', text)
            project.types.write_text('stale')
            with self.assertRaises(ValueError):
                project.generate(True)
            self.assertEqual(project.types.read_text(), 'stale')


if __name__ == '__main__':
    unittest.main()
