"""Exercise real qmake/make rejection and archive definition ownership."""
import argparse
from collections import Counter
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
from test_shared_runtime_import import imp, init, commit, SRC, DST

ROOT=Path(__file__).resolve().parents[2]
CORE=Path('/mnt/c/src/051-lab/.worktrees/jamesdsp-manager-linux-prerequisites')
REV='2e0d89c94fdfeef14b289420ff80929ebc5e626e'


def check_archive(path, hooks=False):
    result=subprocess.run(['nm','--defined-only',str(path)],check=True,capture_output=True,text=True)
    names=Counter(line.split()[-1] for line in result.stdout.splitlines()
                  if len(line.split())>=3 and line.split()[-2] in ('T','D','B','R'))
    for symbol in ['NSEEL_code_compile','NSEEL_VM_alloc','LiveProgRuntimeCreate','LiveProgBankCreate','LiveProgSourceParse','NSEEL_HOSTSTUB_EnterMutex','NSEEL_HOSTSTUB_LeaveMutex']:
        if names[symbol]!=1:raise ValueError('archive definition count '+symbol+': '+str(names[symbol]))
    test_hooks=[n for n in names if 'ForTests' in n or n=='LiveProgFailNextOverrideAllocationForTests']
    if not hooks and test_hooks:raise ValueError('ordinary archive contains test hooks: '+str(test_hooks))
    if hooks and not test_hooks:raise ValueError('test archive missing hooks')
    return names


class BuildBoundary(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory()
        cls.fixture=Path(cls.temp.name)/'fixture'
        init(cls.fixture,'https://github.com/051-lab/JDSP4Linux.git')
        shutil.copytree(ROOT/'libjamesdsp',cls.fixture/'libjamesdsp',ignore=shutil.ignore_patterns('__pycache__','.shared-runtime-stage-*'))
        for p in (cls.fixture/'libjamesdsp').rglob('*'):
            if p.is_file():p.chmod(0o644)
        if not (cls.fixture/'libjamesdsp/shared-runtime-source.json').exists():
            # RED fixtures bootstrap from real pre-import native sources.
            base=commit(cls.fixture)
            imp.import_runtime(cls.fixture,CORE,REV,base)
        cls.original={str(p.relative_to(cls.fixture)):p.read_bytes() for p in cls.fixture.rglob('*')
                      if p.is_file() and '.git' not in p.parts}

    @classmethod
    def tearDownClass(cls):cls.temp.cleanup()

    def setUp(self):
        self.tempdir=tempfile.TemporaryDirectory();self.addCleanup(self.tempdir.cleanup)
        self.root=Path(self.tempdir.name)/'linux'
        shutil.copytree(self.fixture,self.root,ignore=shutil.ignore_patterns('.git','__pycache__'))
        self.build=Path(self.tempdir.name)/'build';self.build.mkdir()

    def configure(self,source=CORE):
        return subprocess.run(['qmake6',str(self.root/'libjamesdsp/libjamesdsp.pro'),
                               'JDSP_SHARED_SOURCE_REPO='+str(source)],cwd=self.build,capture_output=True,text=True,timeout=120)

    def test_qmake_requires_verified_import(self):
        p=self.root/DST/'eel2/nseel-compiler.c';p.write_bytes(b'corrupted')
        r=self.configure()
        self.assertNotEqual(r.returncode,0)
        self.assertIn('verification',r.stdout+r.stderr)

    def test_missing_source_identity_blocks_configuration(self):
        r=self.configure(self.root/'missing-manager')
        self.assertNotEqual(r.returncode,0)
        self.assertIn('verification',r.stdout+r.stderr)

    def test_changed_after_configure_blocks_make(self):
        for mutation in ['change','delete','extra']:
            with self.subTest(mutation=mutation):
                p=self.root/DST/'eel2/nseel-compiler.c'
                p.write_bytes(self.original[str(p.relative_to(self.root))])
                extra=p.parent/'extra-owned.c';extra.unlink(missing_ok=True)
                r=self.configure();self.assertEqual(r.returncode,0,r.stderr)
                if mutation=='change':p.write_bytes(b'interrupted replacement')
                if mutation=='delete':p.unlink()
                if mutation=='extra':extra.write_bytes(b'extra')
                r=subprocess.run(['make','-j4'],cwd=self.build,capture_output=True,text=True,timeout=120)
                self.assertNotEqual(r.returncode,0)
                self.assertIn('verification',r.stdout+r.stderr)
                self.assertFalse(list(self.build.glob('*.o')),r.stdout+r.stderr)
                self.assertFalse(list(self.build.glob('*.a')))

    def test_explicit_sources_compile_interpreter_once(self):
        r=self.configure();self.assertEqual(r.returncode,0,r.stderr)
        result=subprocess.run(['make','-n'],cwd=self.build,capture_output=True,text=True,timeout=120)
        self.assertEqual(result.returncode,0,result.stderr)
        for name in ['nseel-compiler.c','nseel-ram.c','y.tab.c','compilerGate.c','liveprogSourceInternal.c','liveprogBank.c','liveprogRuntime.c']:
            commands=[line for line in result.stdout.splitlines() if ' -c ' in line and line.endswith('/'+name)]
            self.assertEqual(len(commands),1,(name,commands))
        for line in result.stdout.splitlines():
            if ' -c ' in line:
                self.assertGreater(line.rfind('-fno-fast-math'),line.rfind('-O2'))
                self.assertGreater(line.rfind('-fno-finite-math-only'),line.rfind('-O2'))


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--archive',type=Path);parser.add_argument('--hooks',action='store_true')
    args,rest=parser.parse_known_args()
    if args.archive:
        check_archive(args.archive,args.hooks);print('archive verified: one interpreter/shared runtime; hook isolation')
    else:unittest.main(argv=[__file__,*rest])
