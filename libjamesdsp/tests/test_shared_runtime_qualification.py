"""Test command policy, persisted failures, and honest corpus accounting."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import qualify_shared_runtime_import as runner

class Qualification(unittest.TestCase):
    def test_observed_corpus_must_match_selected_identity_count_and_skips(self):
        records=[{'path':'local.eel'},{'path':'../../external/present.eel'}]
        missing=['../../external/missing.eel']
        valid={'status':'pass','executed':2,'results':[{'path':r['path'],'status':'pass'} for r in records],'skipped':missing}
        self.assertEqual(runner.check_corpus_execution(valid,records,missing),[r['path'] for r in records])
        for changes in [{'executed':3},{'results':valid['results'][:1]}, {'skipped':[]},{'status':'fail'}, {'results':[{'path':r['path'],'status':'fail'} for r in records]}]:
            with self.subTest(changes=changes),self.assertRaises(ValueError):
                runner.check_corpus_execution({**valid,**changes},records,missing)

    def test_modes_preserve_fatal_sanitizers_and_fp_order(self):
        for mode in ['Debug','Release']:
            for hooks in [False,True]:
                args=runner.mode_arguments(mode,hooks)
                self.assertIn('-fsanitize=address,undefined',' '.join(args))
                self.assertIn('-fno-sanitize-recover=all',' '.join(args))
                self.assertIn('CONFIG+='+mode.lower(),args)
                self.assertEqual('DEFINES+=JDSP_TEST_HOOKS' in args,hooks)
                self.assertIn('QMAKE_CFLAGS+=-ffast-math',args)
                self.assertIn('QMAKE_LFLAGS+=-fsanitize=address,undefined',args)
        args=runner.test_arguments('Release')
        self.assertIn('-UNDEBUG',' '.join(args))
        self.assertLess(' '.join(args).rfind('-ffast-math'),' '.join(args).rfind('-fno-fast-math'))

    def test_failure_is_retained_and_returns_nonzero(self):
        with tempfile.TemporaryDirectory() as t:
            output=Path(t)/'new-run'
            with patch.object(runner.subprocess,'run',return_value=subprocess.CompletedProcess(['fixture'],7,'failed output','diagnosis')):
                self.assertEqual(runner.qualify(Path('/unavailable'),output),1)
            summary=json.loads((output/'summary.json').read_text())
            self.assertEqual(summary['status'],'fail')
            self.assertEqual(summary['commands'][0]['exit_code'],7)
            self.assertEqual((output/'command-000/stdout.log').read_text(),'failed output')
            self.assertEqual((output/'command-000/stderr.log').read_text(),'diagnosis')

    def test_existing_output_rejected(self):
        with tempfile.TemporaryDirectory() as t:
            p=Path(t);(p/'sentinel').write_text('keep')
            with self.assertRaises(FileExistsError):runner.qualify(Path('/unavailable'),p)
            self.assertEqual((p/'sentinel').read_text(),'keep')

    def test_missing_external_scripts_remain_unqualified(self):
        with tempfile.TemporaryDirectory() as t:
            root=Path(t);p=root/'libjamesdsp/tests';p.mkdir(parents=True)
            preset=root/'resources/assets/liveprog/simple.eel';preset.parent.mkdir(parents=True);preset.write_text('@sample\nspl0=spl0;')
            manifest=dict(bundled={'glob':'resources/assets/liveprog/*.eel','expected_compile':'pass','role':'bundled'},custom=[{'path':'../../external/missing.eel','role':'external','expected_compile':'pass'}],additional=[])
            (p/'eel_corpus_manifest.json').write_text(json.dumps(manifest))
            inventory,missing=runner.corpus_inventory(root)
            self.assertEqual(missing,['../../external/missing.eel'])
            self.assertEqual(len(inventory),1)
            self.assertEqual(inventory[0]['expected_compile'],'pass')
            self.assertEqual(len(inventory[0]['sha256']),64)

if __name__=='__main__':unittest.main()
