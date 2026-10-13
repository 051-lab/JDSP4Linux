#!/usr/bin/env python3
"""Exercise qmake boundaries; retain every command, result and generated Makefile."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument('--source-repo', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
options, remaining = parser.parse_known_args()
options.output.mkdir(parents=True, exist_ok=False)

class BuildConfiguration(unittest.TestCase):
    counter = 0

    def run_command(self, argv, cwd):
        folder = options.output / ('command-%03d' % BuildConfiguration.counter)
        BuildConfiguration.counter += 1
        folder.mkdir()
        command = ['timeout', '--kill-after=5s', '180', *map(str, argv)]
        request = {'argv': command, 'cwd': str(cwd)}
        (folder/'request.json').write_text(json.dumps(request, indent=2)+'\n')
        result = subprocess.run(command, cwd=cwd, capture_output=True)
        (folder/'stdout.log').write_bytes(result.stdout)
        (folder/'stderr.log').write_bytes(result.stderr)
        (folder/'result.json').write_text(json.dumps({**request, 'exit_code': result.returncode}, indent=2)+'\n')
        for makefile in Path(cwd).rglob('Makefile'):
            dest = folder/'makefiles'/makefile.relative_to(cwd)
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(makefile, dest)
        return result

    def configure(self, project, cwd, *args):
        return self.run_command(['qmake6', project, 'JDSP_SHARED_SOURCE_REPO='+str(options.source_repo), *args], cwd)

    def test_default_excludes_hook_tests(self):
        with tempfile.TemporaryDirectory(prefix='jdsp-default-') as tmp:
            result = self.configure(ROOT/'JDSP4Linux.pro', tmp)
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            self.assertNotIn('sub-libjamesdsp-tests', (Path(tmp)/'Makefile').read_text())

    def test_opt_in_requires_hooks(self):
        with tempfile.TemporaryDirectory(prefix='jdsp-nohooks-') as tmp:
            result = self.configure(ROOT/'JDSP4Linux.pro', tmp, 'CONFIG+=BUILD_NATIVE_TESTS')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b'JDSP_TEST_HOOKS', result.stderr)

    def test_opt_in_configures_matching_hooks(self):
        with tempfile.TemporaryDirectory(prefix='jdsp-hooks-') as tmp:
            result = self.configure(ROOT/'JDSP4Linux.pro', tmp, 'CONFIG+=BUILD_NATIVE_TESTS', 'DEFINES+=JDSP_TEST_HOOKS')
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            self.assertIn('sub-libjamesdsp-tests', (Path(tmp)/'Makefile').read_text())
            result = self.run_command(['make', 'qmake_all'], tmp)
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            for relative in ['libjamesdsp/Makefile', 'libjamesdsp/tests/Makefile']:
                defines = next(line for line in (Path(tmp)/relative).read_text().splitlines() if line.startswith('DEFINES '))
                self.assertIn('-DJDSP_TEST_HOOKS', defines)

    def test_missing_gui_dependencies_fail(self):
        for missing in ['FlatTabWidget', 'GraphicEQWidget', 'LiquidEqualizerWidget', 'EELEditor']:
            with self.subTest(dependency=missing), tempfile.TemporaryDirectory(prefix='jdsp-missing-') as tmp:
                fixture = Path(tmp)/'source';fixture.mkdir()
                for entry in ROOT.iterdir():
                    if entry.name != 'src': (fixture/entry.name).symlink_to(entry, target_is_directory=entry.is_dir())
                source = fixture/'src';source.mkdir()
                for entry in (ROOT/'src').iterdir():
                    if entry.name == 'src.pro': shutil.copyfile(entry, source/entry.name)
                    elif entry.name != 'subprojects': (source/entry.name).symlink_to(entry, target_is_directory=entry.is_dir())
                projects = source/'subprojects';projects.mkdir()
                for entry in (ROOT/'src/subprojects').iterdir():
                    if entry.name != missing: (projects/entry.name).symlink_to(entry, target_is_directory=entry.is_dir())
                build = Path(tmp)/'build';build.mkdir()
                result = self.configure(source/'src.pro', build)
                self.assertNotEqual(result.returncode, 0, 'missing '+missing+' silently accepted')
                self.assertIn(missing.encode(), result.stderr)

    def test_workflow_requires_explicit_library(self):
        with tempfile.TemporaryDirectory(prefix='jdsp-editorlib-') as tmp:
            result = self.configure(ROOT/'src/tests/eeleditor_workflow_test.pro', tmp)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b'EELEDITOR_LIB_DIR', result.stderr)

    def test_workflow_rejects_missing_archive(self):
        with tempfile.TemporaryDirectory(prefix='jdsp-editorarchive-') as tmp:
            result = self.configure(ROOT/'src/tests/eeleditor_workflow_test.pro', tmp, 'EELEDITOR_LIB_DIR='+tmp)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b'libeeleditor.a', result.stderr)

if __name__ == '__main__':
    unittest.main(argv=[sys.argv[0], *remaining])
