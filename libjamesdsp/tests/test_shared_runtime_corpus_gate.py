"""Real child processes prove reject classification and selected execution."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

RUNNER=Path(__file__).with_name('run_eel_corpus.py')
class CorpusGate(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.base=Path(self.temp.name);self.root=self.base/'workspace/linux';self.tests=self.root/'libjamesdsp/tests';self.tests.mkdir(parents=True)
        self.script=self.root/'local.eel';self.script.write_text('@sample\nspl0=spl0;')
        self.native=self.base/'native.py'
        self.manifest=self.tests/'manifest.json';self.results=self.base/'evidence/results.json'

    def run_case(self,behavior,entries,extra=()):
        self.native.write_text('#!'+sys.executable+'\nimport os,sys\n'+behavior+'\n');self.native.chmod(0o700)
        self.manifest.write_text(json.dumps({'bundled':{'glob':'empty/*.eel','expected_compile':'pass'},'custom':entries,'additional':[]}))
        return subprocess.run([sys.executable,str(RUNNER),str(self.manifest),str(self.native),*extra],capture_output=True,text=True,timeout=15)

    def reject(self):return [{'path':'local.eel','expected_compile':'fail','expected_parser_result':-3}]

    def test_reject_does_not_accept_sanitizer_or_arbitrary_failures(self):
        behaviors=["print('ERROR: AddressSanitizer: heap-buffer-overflow',file=sys.stderr);sys.exit(1)",
                   'os.abort()', 'sys.exit(7)',
                   "print(sys.argv[1]+': parser returned -3: bad',file=sys.stderr,flush=True);print(\"Assertion `load_file(jdsp, argv[i])' failed.\",file=sys.stderr,flush=True);print('runtime error: overflow',file=sys.stderr,flush=True);os.abort()"]
        for behavior in behaviors:
            with self.subTest(behavior=behavior):self.assertNotEqual(self.run_case(behavior,self.reject()).returncode,0)

    def test_known_parser_reject_and_pass_have_per_script_evidence(self):
        for code in [-3,-1]:
            results=self.base/f'evidence{code}/results.json'
            entry=[{'path':'local.eel','expected_compile':'fail','expected_parser_result':code}]
            behavior=f"print(sys.argv[1]+': parser returned {code}: bad',file=sys.stderr,flush=True);print(\"Assertion `load_file(jdsp, argv[i])' failed.\",file=sys.stderr,flush=True);os.abort()"
            result=self.run_case(behavior,entry,['--results',str(results)])
            self.assertEqual(result.returncode,0,result.stderr)
            record=json.loads(results.read_text());self.assertEqual(record['executed'],1);self.assertEqual(record['results'][0]['parser_result'],code)
            self.assertIn('parser returned',Path(record['results'][0]['stderr_log']).read_text())
        result=self.run_case('sys.exit(0)',[{'path':'local.eel','expected_compile':'pass'}],['--results',str(self.results)])
        self.assertEqual(result.returncode,0,result.stderr);self.assertEqual(json.loads(self.results.read_text())['executed'],1)

    def test_reject_wrong_parser_code_fails(self):
        behavior="print(sys.argv[1]+': parser returned -1: bad',file=sys.stderr,flush=True);print(\"Assertion `load_file(jdsp, argv[i])' failed.\",file=sys.stderr,flush=True);os.abort()"
        self.assertNotEqual(self.run_case(behavior,self.reject()).returncode,0)

    def test_external_zero_partial_full_availability_matches_execution(self):
        external=self.base/'external';external.mkdir()
        for count in [0,1,2]:
            for i in range(count):(external/f'{i}.eel').write_text('@sample\nspl0=spl0;')
            entries=[{'path':'local.eel','expected_compile':'pass'}]+[{'path':f'../../external/{i}.eel','expected_compile':'pass'} for i in range(2)]
            results=self.base/f'availability{count}/results.json'
            r=self.run_case('sys.exit(0)',entries,['--skip-missing-external','--results',str(results)])
            self.assertEqual(r.returncode,0,r.stderr)
            record=json.loads(results.read_text());self.assertEqual(record['executed'],1+count)
            self.assertEqual({x['path'] for x in record['results']},{'local.eel'}|{f'../../external/{i}.eel' for i in range(count)})
            self.assertEqual(len(record['skipped']),2-count)
            self.assertEqual(record['full_corpus'],count==2)

    def test_missing_local_cannot_be_skipped(self):
        self.script.unlink()
        r=self.run_case('sys.exit(0)',[{'path':'local.eel','expected_compile':'pass'}],['--skip-missing-external'])
        self.assertNotEqual(r.returncode,0)

if __name__=='__main__':unittest.main()
