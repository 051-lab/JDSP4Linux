"""Behavior tests: Git identity, ownership, corruption, and replacement rollback."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

TOOL = Path(__file__).resolve().parents[1] / 'tools/shared_runtime_import.py'
spec = importlib.util.spec_from_file_location('shared_runtime_import', TOOL)
imp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(imp)
SRC = 'Main/libjamesdsp/jni/jamesdsp/jdsp/Effects'
DST = 'libjamesdsp/subtree/' + SRC
FILES = ['liveprogBank.c', 'liveprogBank.h', 'liveprogRuntime.c', 'liveprogRuntime.h',
         'liveprogDiagnostic.h', 'liveprogProgramInternal.h',
         'liveprogSourceInternal.c', 'liveprogSourceInternal.h']


def git(repo, *args):
    return subprocess.check_output(['git', '-C', str(repo), *args], stderr=subprocess.PIPE).decode().strip()


def commit(repo):
    git(repo, 'add', '.')
    git(repo, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
        'commit', '-qm', 'fixture')
    return git(repo, 'rev-parse', 'HEAD')


def init(repo, url):
    repo.mkdir()
    git(repo, 'init', '-q')
    git(repo, 'config', 'core.autocrlf', 'false')
    git(repo, 'remote', 'add', 'origin', url)


def write(root, name, data):
    p = root / name
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data)
    return p


class ImportFixture(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / 'manager'
        self.linux = self.root / 'linux'
        init(self.source, 'https://github.com/051-lab/JamesDSPManager.git')
        init(self.linux, 'https://github.com/051-lab/JDSP4Linux.git')
        for n in FILES:
            write(self.source, SRC+'/'+n, (n+'\n').encode())
        write(self.source, SRC+'/eel2/compiler.c', b'source\r\n')
        self.rev = commit(self.source)
        write(self.linux, DST+'/eel2/compiler.c', b'old\n')
        write(self.linux, DST+'/unowned.c', b'linux-owned\r\n')
        self.base = commit(self.linux)

    def imported(self):
        imp.import_runtime(self.linux, self.source, self.rev, self.base)

    def manifest(self):
        return self.linux/'libjamesdsp/shared-runtime-source.json'

    def tree(self):
        return {str(p.relative_to(self.linux)): p.read_bytes()
                for p in self.linux.rglob('*') if p.is_file() and '.git' not in p.parts}

    def test_exact_git_blobs_ignore_dirty_source(self):
        write(self.source, SRC+'/eel2/compiler.c', b'DIRTY')
        self.imported()
        self.assertEqual((self.linux/DST/'eel2/compiler.c').read_bytes(), b'source\r\n')
        self.assertEqual((self.linux/DST/'liveprogRuntime.h').read_bytes(), b'liveprogRuntime.h\n')
        imp.verify_import(self.linux, self.source)

    def test_deterministic_idempotent_manifest(self):
        self.imported()
        before = self.tree()
        imp.import_runtime(self.linux, self.source, self.rev)
        self.assertEqual(before, self.tree())
        other = self.root/'other'
        subprocess.run(['git','clone','-q',str(self.linux),str(other)], check=True)
        git(other, 'remote', 'set-url', 'origin', 'https://github.com/051-lab/JDSP4Linux.git')
        imp.import_runtime(other, self.source, self.rev, self.base)
        self.assertEqual(self.manifest().read_bytes(), (other/'libjamesdsp/shared-runtime-source.json').read_bytes())

    def test_bootstrap_requires_exact_linux_baseline(self):
        for mutation in ['changed','extra','missing']:
            with self.subTest(mutation=mutation):
                p=self.linux/DST/'eel2/compiler.c'
                p.write_bytes(b'old\n')
                extra=self.linux/DST/'eel2/extra.c'
                if extra.exists():extra.unlink()
                if mutation=='changed':p.write_bytes(b'changed')
                if mutation=='extra':extra.write_bytes(b'extra')
                if mutation=='missing':p.unlink()
                before=self.tree()
                with self.assertRaises(ValueError):self.imported()
                self.assertEqual(before,self.tree())

    def test_unowned_linux_files_preserved(self):
        self.imported()
        write(self.linux, DST+'/unowned.c', b'new unowned')
        imp.verify_import(self.linux,self.source)
        self.assertEqual((self.linux/DST/'unowned.c').read_bytes(),b'new unowned')

    def test_executable_unowned_files_are_not_imported(self):
        p=write(self.source,SRC+'/unowned-tool',b'unowned');p.chmod(0o755)
        self.rev=commit(self.source)
        p=self.linux/DST/'unowned.c';p.chmod(0o755)
        self.base=commit(self.linux)
        self.imported()
        self.assertFalse((self.linux/DST/'unowned-tool').exists())
        imp.verify_import(self.linux,self.source)

    def test_invalid_source_identities_and_modes(self):
        for rev in [self.rev[:8], 'HEAD', '0'*40]:
            with self.subTest(rev=rev), self.assertRaises(ValueError):
                imp.owned_blobs(self.source,rev)
        git(self.source,'remote','set-url','origin','https://example.invalid/wrong.git')
        with self.assertRaises(ValueError):imp.owned_blobs(self.source,self.rev)
        git(self.source,'remote','set-url','origin','https://github.com/051-lab/JamesDSPManager.git')
        (self.source/SRC/'liveprogBank.h').unlink()
        missing=commit(self.source)
        with self.assertRaises(ValueError):imp.owned_blobs(self.source,missing)
        os.symlink('compiler.c', self.source/SRC/'eel2/link')
        bad=commit(self.source)
        with self.assertRaises(ValueError):imp.owned_blobs(self.source,bad)

    def test_corruption_deletion_extra_and_interrupted_import_detected(self):
        self.imported()
        p=self.linux/DST/'eel2/compiler.c'
        for mutation in ['changed','missing','extra']:
            with self.subTest(mutation=mutation):
                p.write_bytes(b'source\r\n')
                extra=p.parent/'extra.c'
                if extra.exists():extra.unlink()
                if mutation=='changed':p.write_bytes(b'partial replacement')
                if mutation=='missing':p.unlink()
                if mutation=='extra':extra.write_bytes(b'extra')
                with self.assertRaises(ValueError):imp.verify_import(self.linux,self.source)
                with self.assertRaises(ValueError):imp.import_runtime(self.linux,self.source,self.rev)

    def test_forged_hash_manifest_still_rejected(self):
        self.imported()
        p=self.linux/DST/'eel2/compiler.c';p.write_bytes(b'forged')
        manifest=json.loads(self.manifest().read_text())
        for item in manifest['files']:
            if item['destination_path'].endswith('/compiler.c'):
                item['sha256']=hashlib.sha256(b'forged').hexdigest()
        self.manifest().write_text(json.dumps(manifest))
        with self.assertRaises(ValueError):imp.verify_import(self.linux,self.source)

    def test_manifest_schema_inventory_paths_rejected(self):
        self.imported();original=self.manifest().read_bytes()
        for mutation in ['extra-field','duplicate','escape','revision','missing']:
            with self.subTest(mutation=mutation):
                m=json.loads(original)
                if mutation=='extra-field':m['unrecognized']=1
                if mutation=='duplicate':m['files'].append(m['files'][0])
                if mutation=='escape':m['files'][0]['destination_path']='../outside'
                if mutation=='revision':m['source_revision']='HEAD'
                if mutation=='missing':m['files'].pop()
                self.manifest().write_text(json.dumps(m))
                with self.assertRaises(ValueError):imp.verify_import(self.linux,self.source)

    def test_symlink_paths_rejected(self):
        self.imported()
        baseline=self.tree()
        for name in [DST+'/eel2/compiler.c',DST+'/eel2',DST,'libjamesdsp/shared-runtime-source.json']:
            with self.subTest(name=name):
                p=self.linux/name;backup=self.root/'backup'
                p.rename(backup)
                outside=self.root/'outside'
                outside.mkdir(exist_ok=True)
                sentinel=write(outside,'sentinel',b'untouched')
                os.symlink(outside,p)
                with self.assertRaises(ValueError):imp.verify_import(self.linux,self.source)
                with self.assertRaises(ValueError):imp.import_runtime(self.linux,self.source,self.rev)
                self.assertEqual(sentinel.read_bytes(),b'untouched')
                p.unlink();backup.rename(p)
        self.assertEqual(baseline,self.tree())

    def test_replace_failure_restores_previous_import(self):
        self.imported();before=self.tree()
        write(self.source,SRC+'/eel2/compiler.c',b'next')
        next_rev=commit(self.source)
        replace=os.replace; calls=0
        def fail_once(a,b):
            nonlocal calls
            calls+=1
            if calls==3:raise OSError('injected replacement failure')
            return replace(a,b)
        with patch.object(imp.os,'replace',side_effect=fail_once):
            with self.assertRaises(OSError):imp.import_runtime(self.linux,self.source,next_rev)
        self.assertEqual(before,self.tree())
        imp.verify_import(self.linux,self.source)

    def test_cli_failure_and_success(self):
        cmd=['python3',str(TOOL),'import','--linux-root',str(self.linux),'--source-repo',str(self.source),'--revision',self.rev,'--bootstrap-from',self.base]
        self.assertEqual(subprocess.run(cmd,capture_output=True).returncode,0)
        result=subprocess.run(['python3',str(TOOL),'verify','--linux-root',str(self.linux),'--source-repo',str(self.source)],capture_output=True)
        self.assertEqual(result.returncode,0,result.stderr)
        (self.linux/DST/'eel2/compiler.c').unlink()
        result=subprocess.run(['python3',str(TOOL),'verify','--linux-root',str(self.linux),'--source-repo',str(self.source)],capture_output=True)
        self.assertNotEqual(result.returncode,0)
        self.assertIn(b'verification',result.stderr)

if __name__=='__main__':unittest.main()
