"""Failure evidence and execution gates for Linux host qualification."""
import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest
from qualify_linux_host_adoption import Evidence, validate_execution, qualify, check_adoption_archive
from qualify_shared_runtime_import import corpus_inventory


class HostQualification(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def failed_command(self, script, timeout=5, expected=0):
        evidence = Evidence(self.root/'evidence')
        with self.assertRaises(RuntimeError):
            evidence.run([sys.executable, '-c', script], self.root, expected, timeout)
        folder = self.root/'evidence/command-000'
        for name in ('request.json', 'result.json', 'stdout.log', 'stderr.log'):
            self.assertTrue((folder/name).is_file(), name)
        result = json.loads((folder/'result.json').read_text())
        self.assertEqual(result['status'], 'fail')
        return result, folder

    def test_native_failure_retains_evidence(self):
        result, folder = self.failed_command("print('native assertion'); raise SystemExit(2)")
        self.assertEqual(result['exit_code'], 2)
        self.assertIn('native assertion', (folder/'stdout.log').read_text())

    def test_qt_failure_retains_evidence(self):
        result, _ = self.failed_command("import sys; print('Qt failure',file=sys.stderr); sys.exit(3)")
        self.assertEqual(result['exit_code'], 3)

    def test_timeout_retains_evidence(self):
        result, folder = self.failed_command("import time; print('entered',flush=True); time.sleep(10)", .05)
        self.assertEqual(result['exit_code'], 124)
        self.assertIn('entered', (folder/'stdout.log').read_text())

    def test_sanitizer_report_fails_even_on_zero_exit(self):
        self.failed_command("print('runtime error: invalid memory')")

    def test_negative_control_must_actually_fail(self):
        self.failed_command("print('unchecked negative control')", expected=1)

    def test_existing_output_is_preserved(self):
        self.root.joinpath('sentinel').write_text('keep')
        with self.assertRaises(FileExistsError):
            Evidence(self.root)
        self.assertEqual(self.root.joinpath('sentinel').read_text(), 'keep')

    def test_wrong_import_identity_fails_before_build_with_evidence(self):
        out = self.root/'wrong-import'
        self.assertEqual(qualify(self.root, out), 1)
        report = json.loads((out/'summary.json').read_text())
        self.assertEqual(report['status'], 'fail')
        self.assertEqual(len(report['commands']), 1)
        self.assertTrue((out/'command-000/stderr.log').stat().st_size)

    def test_missing_editor_fixture_is_fatal(self):
        tests = self.root/'libjamesdsp/tests'; tests.mkdir(parents=True)
        (tests/'eel_corpus_manifest.json').write_text(json.dumps({'bundled':{'glob':'none/*.eel','expected_compile':'pass'}, 'custom':[], 'additional':[{'path':'src/subprojects/EELEditor/src/definitions/demo.eel','expected_compile':'fail'}]}))
        with self.assertRaisesRegex(ValueError, 'missing in-repository'):
            corpus_inventory(self.root)

    def good_report(self):
        # Deliberately list the actual required families independently of runner generation.
        tests=[]; negatives=[]; archives=[]
        for mode in ('Debug','Release'):
            for hooks in (False,True):
                archives.append({'mode':mode,'hooks':hooks,'status':'pass'})
                targets=['linux_adapter_test','linux_adapter_control_test','linux_adapter_format_test','dsp_host_reload_test']
                if hooks:
                    targets += ['liveprog_runtime_test','rate_transition_test','asrc_capacity_test','process_allocation_test','crossfeed_lifecycle_test','liveprog_reload_lock_test','liveprog_publication_test','liveprog_callback_probe_test','native_rate_refresh_cli_test','liveprog_control_test']
                for target in targets:
                    item={'mode':mode,'hooks':hooks,'target':target,'status':'pass'}
                    tests.append(item)
                    if target in ['linux_adapter_test','linux_adapter_control_test','linux_adapter_format_test','dsp_host_reload_test','liveprog_publication_test','liveprog_control_test']:
                        negatives.append(dict(item))
        records=[{'path':'../../external.eel','expected_compile':'pass'},{'path':'editor.eel','expected_compile':'fail','expected_parser_result':-1}]
        runs=[]
        for mode in ('Debug','Release'):
            observed={'status':'pass','executed':2,'skipped':['../../missing.eel'],'results':[{'path':'../../external.eel','status':'pass','exit_code':0,'parser_result':None},{'path':'editor.eel','status':'pass','exit_code':-6,'parser_result':-1}]}
            runs.append({'mode':mode,'observed':observed})
        return {'archives':archives,'tests':tests,'negative_controls':negatives,'corpus_runs':runs}, records, ['../../missing.eel']

    def test_complete_execution_passes(self):
        validate_execution(*self.good_report())

    def test_inventory_without_qt_execution_fails(self):
        report, records, missing=self.good_report()
        report['tests']=[t for t in report['tests'] if t['target']!='dsp_host_reload_test']
        with self.assertRaises(ValueError): validate_execution(report,records,missing)

    def test_available_external_omission_fails(self):
        report, records, missing=self.good_report()
        observed=report['corpus_runs'][0]['observed']
        observed['results'][0]['path']='inventory-only.eel'
        with self.assertRaises(ValueError): validate_execution(report,records,missing)

    def test_expected_reject_failure_is_not_pass(self):
        report, records, missing=self.good_report()
        report['corpus_runs'][0]['observed']['results'][1]['status']='fail'
        with self.assertRaises(ValueError): validate_execution(report,records,missing)

    def test_arbitrary_signal_is_not_expected_reject(self):
        report, records, missing=self.good_report()
        report['corpus_runs'][0]['observed']['results'][1]['exit_code']=-11
        with self.assertRaises(ValueError): validate_execution(report,records,missing)

    def test_missing_negative_control_fails(self):
        report, records, missing=self.good_report()
        report['negative_controls'].pop()
        with self.assertRaises(ValueError): validate_execution(report,records,missing)

    def archive_fixture(self, duplicate=False, hook=False):
        evidence=Evidence(self.root/'definitions')
        names=['NSEEL_code_compile','NSEEL_VM_alloc','LiveProgRuntimeCreate','LiveProgBankCreate','LiveProgSourceParse','NSEEL_HOSTSTUB_EnterMutex','NSEEL_HOSTSTUB_LeaveMutex','JDSP_LiveprogCreate','JDSP_LiveprogTryPublishConfigured','LiveProgProcess','LiveProgStringParser']
        if hook: names.append('UnsafeForTests')
        source=self.root/'definitions.c'
        source.write_text('\n'.join('void '+name+'(void){}' for name in names))
        evidence.run(['gcc','-c',source,'-o',self.root/'definitions.o'],self.root)
        objects=[self.root/'definitions.o']
        if duplicate:
            extra=self.root/'duplicate.c'; extra.write_text('void NSEEL_VM_alloc(void){}')
            evidence.run(['gcc','-c',extra,'-o',self.root/'duplicate.o'],self.root)
            objects.append(self.root/'duplicate.o')
        archive=self.root/'fixture.a'
        evidence.run(['ar','rcs',archive,*objects],self.root)
        return evidence, archive

    def test_single_definition_archive_passes(self):
        evidence,archive=self.archive_fixture()
        check_adoption_archive(evidence,archive,False)

    def test_duplicate_interpreter_definition_fails(self):
        evidence,archive=self.archive_fixture(duplicate=True)
        with self.assertRaisesRegex(ValueError, 'definition count NSEEL_VM_alloc'):
            check_adoption_archive(evidence,archive,False)

    def test_ordinary_archive_cannot_contain_hooks(self):
        evidence,archive=self.archive_fixture(hook=True)
        with self.assertRaisesRegex(ValueError, 'isolation'):
            check_adoption_archive(evidence,archive,False)

    def test_private_wrapper_archive_fails(self):
        evidence=Evidence(self.root/'archive-evidence')
        source=self.root/'private.c'
        source.write_text('void LiveProgGetCurrentVm(void){}\n')
        evidence.run(['gcc','-c',source,'-o',self.root/'liveprogWrapper.o'],self.root)
        evidence.run(['ar','rcs',self.root/'bad.a',self.root/'liveprogWrapper.o'],self.root)
        with self.assertRaises(ValueError):
            check_adoption_archive(evidence,self.root/'bad.a',False)
        self.assertTrue((self.root/'archive-evidence/command-003/result.json').exists())

if __name__=='__main__': unittest.main()
