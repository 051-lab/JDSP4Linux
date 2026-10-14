"""Failure gates for actual application/editor qualification."""
import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from qualify_linux_editor import (Evidence, validate_report, check_binary,
                                  check_components, check_gui_flags)
from qualify_linux_host_adoption import roster, has_negative

class EditorQualification(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_failed_commands_retain_evidence(self):
        for target in ('gui', 'standalone', 'native', 'qt'):
            with self.subTest(target=target):
                output = self.root/target
                e = Evidence(output)
                with self.assertRaises(RuntimeError):
                    e.run([sys.executable, '-c', "print('failure');raise SystemExit(3)"], self.root)
                for name in ('request.json','result.json','stdout.log','stderr.log'):
                    self.assertTrue((output/'command-000'/name).is_file())

    def test_timeout_sanitizer_and_ineffective_negative(self):
        for index, (script, expected, timeout) in enumerate([
            ('import time;time.sleep(10)',0,.05),
            ("print('AddressSanitizer: error')",0,5),
            ("print('unchecked')",1,5)]):
            e = Evidence(self.root/str(index))
            with self.assertRaises(RuntimeError):
                e.run([sys.executable,'-c',script],self.root,expected,timeout)
            self.assertEqual(json.loads((e.output/'command-000/result.json').read_text())['status'],'fail')

    def test_existing_output_preserved(self):
        (self.root/'sentinel').write_text('keep')
        with self.assertRaises(FileExistsError): Evidence(self.root)
        self.assertEqual((self.root/'sentinel').read_text(),'keep')

    def test_missing_or_nonexecutable_binary(self):
        path=self.root/'app'
        with self.assertRaises(ValueError):check_binary(path)
        path.write_text('not executable')
        with self.assertRaises(ValueError):check_binary(path)

    def test_missing_component_fails_with_git_evidence(self):
        subprocess.run(['git','init','-q',self.root/'repo'],check=True)
        e=Evidence(self.root/'evidence')
        with self.assertRaises((ValueError,RuntimeError)):check_components(e,self.root/'repo')
        self.assertTrue((e.output/'command-000/result.json').is_file())

    def component_fixture(self):
        repo=self.root/'repo';repo.mkdir()
        editor=repo/'src/subprojects/EELEditor';editor.mkdir(parents=True)
        def git(folder,*args):
            return subprocess.check_output(['git','-c','user.name=Test','-c','user.email=test@example.invalid',*args],cwd=folder).decode().strip()
        git(editor,'init','-q');(editor/'sentinel').write_text('fixture')
        git(editor,'add','sentinel');git(editor,'commit','-qm','fixture')
        revision=git(editor,'rev-parse','HEAD')
        git(repo,'init','-q')
        git(repo,'update-index','--add','--cacheinfo','160000,'+revision+',src/subprojects/EELEditor')
        git(repo,'commit','-qm','pin')
        return repo,editor,git

    def test_mismatched_editor_object(self):
        repo,editor,git=self.component_fixture()
        (editor/'sentinel').write_text('new revision')
        git(editor,'commit','-qam','different')
        with self.assertRaisesRegex(ValueError,'mismatched component'):
            check_components(Evidence(self.root/'evidence'),repo)

    def test_missing_gui_include_at_matching_object(self):
        repo,editor,git=self.component_fixture()
        with self.assertRaisesRegex(ValueError,'missing GUI include'):
            check_components(Evidence(self.root/'evidence'),repo)

    def test_gui_compiler_policy_and_disabled_assertions(self):
        flags='-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only'
        make=self.root/'Makefile'
        make.write_text('CXXFLAGS = '+flags+'\nDEFINES = -DNDEBUG\nLFLAGS = -fsanitize=address,undefined\n')
        check_gui_flags(self.root,False,True)
        for bad in [flags.replace('-fno-sanitize-recover=all',''), flags+' -ffast-math']:
            make.write_text('CXXFLAGS = '+bad+'\nDEFINES = -DNDEBUG\nLFLAGS = -fsanitize=address,undefined\n')
            with self.assertRaises(ValueError):check_gui_flags(self.root,False,True)
        make.write_text('CXXFLAGS = '+flags+'\nDEFINES =\nLFLAGS = -fsanitize=address,undefined\n')
        with self.assertRaises(ValueError):check_gui_flags(self.root,False,True)

    def test_static_editor_archive_has_no_link_step(self):
        flags='-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only'
        (self.root/'Makefile').write_text('CXXFLAGS = '+flags+'\nDEFINES =\n')
        check_gui_flags(self.root,static_archive=True)
        with self.assertRaises(ValueError):check_gui_flags(self.root)

    def good_report(self):
        native={'status':'pass','archives':[],'tests':[],'negative_controls':[], 'corpus_runs':[]}
        for mode in ('Debug','Release'):
            for hooks in (False,True):native['archives'].append(dict(mode=mode,hooks=hooks,status='pass'))
            native['corpus_runs'].append(dict(mode=mode,observed=dict(status='pass',results=[],executed=0,skipped=[])))
        for mode,hooks,target in roster():
            item=dict(mode=mode,hooks=hooks,target=target,status='pass');native['tests'].append(item)
            if has_negative(target):native['negative_controls'].append(dict(item))
        binary=self.root/'executable';binary.write_text('fixture');binary.chmod(0o755)
        report={'native':native,'binaries':[],'tests':[],'negative_controls':[],'smoke':[],'commands':[]}
        def item(mode,target,kind,negative=False):
            index=len(report['commands']); argv=['timeout','--kill-after=5s','15',str(binary)]
            if negative:argv.append('--intentional-failure')
            elif kind=='smoke':argv.append('--smoke-test')
            report['commands'].append(dict(argv=argv,status='pass',exit_code=int(negative),expected_exit=int(negative),sanitizer_report=False))
            return dict(mode=mode,target=target,status='pass',binary=str(binary),command=index)
        for mode in ('Debug','Release'):
            for target in ('editor','pipewire','pulseaudio'):report['binaries'].append(dict(mode=mode,target=target,status='pass',binary=str(binary)))
            report['smoke'].append(item(mode,'editor','smoke'))
            for target in ('workflow','host','mainwindow'):
                report['tests'].append(item(mode,target,'tests'))
                report['negative_controls'].append(item(mode,target,'negative_controls',True))
        return report

    def test_complete_execution_roster(self):validate_report(self.good_report(),[],[])

    def test_missing_execution_and_inventory_only_rejected(self):
        for key in ('binaries','tests','negative_controls','smoke'):
            report=self.good_report();report[key].pop()
            with self.subTest(key=key),self.assertRaises(ValueError):validate_report(report,[],[])
        report=self.good_report();report['native']['corpus_runs']=[]
        with self.assertRaises(ValueError):validate_report(report,[],[])

    def test_unexecuted_or_ineffective_claim_rejected(self):
        for change in ('exit','command','binary'):
            report=self.good_report();item=report['negative_controls'][0]
            if change=='exit':report['commands'][item['command']]['exit_code']=0
            elif change=='command':report['commands'][item['command']]['argv']=['qmake6']
            else:Path(item['binary']).unlink()
            with self.subTest(change=change),self.assertRaises(ValueError):validate_report(report,[],[])

if __name__=='__main__':unittest.main()
