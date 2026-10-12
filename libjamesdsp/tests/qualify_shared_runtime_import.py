#!/usr/bin/env python3
"""Strict native import qualification. Does not qualify Linux host adoption."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import uuid
import inventory_eel_corpus as inventory
from test_shared_runtime_build import check_archive

ROOT=Path(__file__).resolve().parents[2]
BUILD_ROOT=Path('/home/soloarch/Workspace/build/jamesdsp-linux-source-import')
STRICT='-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer'
FP='-fno-fast-math -fno-finite-math-only'
TARGETS={'tests.pro':'liveprog_runtime_test','rate_transition_test.pro':'rate_transition_test',
         'asrc_capacity_test.pro':'asrc_capacity_test','process_allocation_test.pro':'process_allocation_test',
         'crossfeed_lifecycle_test.pro':'crossfeed_lifecycle_test','liveprog_reload_lock_test.pro':'liveprog_reload_lock_test',
         'liveprog_publication_test.pro':'liveprog_publication_test','liveprog_callback_probe_test.pro':'liveprog_callback_probe_test',
         'native_rate_refresh_cli_test.pro':'native_rate_refresh_cli_test'}


def mode_arguments(mode,hooks=False):
    return ['CONFIG+='+mode.lower(),'CONFIG-='+('release' if mode=='Debug' else 'debug'),
            'QMAKE_CFLAGS+=-ffast-math','QMAKE_CFLAGS+='+STRICT,
            'QMAKE_LFLAGS+=-fsanitize=address,undefined']+(['DEFINES+=JDSP_TEST_HOOKS'] if hooks else [])


def test_arguments(mode):
    return mode_arguments(mode)+['QMAKE_CFLAGS+=-UNDEBUG '+FP,
                                'QMAKE_CFLAGS_'+mode.upper()+'+=-UNDEBUG '+FP]


def corpus_inventory(root):
    manifest=json.loads((root/'libjamesdsp/tests/eel_corpus_manifest.json').read_text())
    records=[];missing=[]
    for entry in inventory.entries(str(root),manifest):
        path=Path(os.path.normpath(os.path.join(root,entry['path'])))
        external=not path.is_relative_to(root.resolve())
        if not path.is_file():
            if external:missing.append(entry['path']);continue
            raise ValueError('missing in-repository corpus fixture: '+entry['path'])
        item=inventory.inspect(str(root),entry)
        item['sha256']=hashlib.sha256(path.read_bytes()).hexdigest()
        records.append(item)
    return records,missing


def check_corpus_execution(observed, records, missing):
    executed=[r['path'] for r in observed['results']]
    if (observed['status']!='pass' or any(r['status']!='pass' for r in observed['results'])
            or executed!=[r['path'] for r in records] or observed['executed']!=len(executed)):
        raise ValueError('corpus execution does not match selected inventory')
    if sorted(observed['skipped'])!=sorted(missing):
        raise ValueError('corpus skipped identities do not match missing inventory')
    return executed


def check_flags(build,hooks=False):
    text=(build/'Makefile').read_text()
    flags=next(line for line in text.splitlines() if line.startswith('CFLAGS '))
    for flag in STRICT.split()+FP.split():
        if flag not in flags:raise ValueError('missing strict compiler flag: '+flag)
    if flags.rfind('-fno-fast-math')<flags.rfind('-ffast-math'):raise ValueError('fast-math wins over validation flags')
    if flags.rfind('-fno-finite-math-only')<flags.rfind('-ffast-math'):raise ValueError('finite-math policy overridden')
    definitions=next(line for line in text.splitlines() if line.startswith('DEFINES '))
    if ('-DJDSP_TEST_HOOKS' in definitions)!=hooks:raise ValueError('hook build isolation failed')
    return {'CFLAGS':flags,'DEFINES':definitions}


def qualify(source_repo: Path, output: Path) -> int:
    output.mkdir(parents=True,exist_ok=False)
    summary={'status':'running','commands':[],'native_tests':[], 'full_corpus_conformant':False}
    build_root=BUILD_ROOT/('run-'+uuid.uuid4().hex)
    def run(argv,cwd=ROOT,expected=0,timeout=900):
        folder=output/('command-%03d'%len(summary['commands']));folder.mkdir()
        command=['timeout','--kill-after=5s',str(timeout),*map(str,argv)]
        record={'argv':command,'cwd':str(cwd),'expected_exit':expected}
        (folder/'request.json').write_text(json.dumps(record,indent=2)+'\n')
        try:
            result=subprocess.run(command,cwd=cwd,capture_output=True,text=True,timeout=timeout+15,
                                  env={**os.environ,'ASAN_OPTIONS':'detect_leaks=1:abort_on_error=1','UBSAN_OPTIONS':'halt_on_error=1','PYTHONDONTWRITEBYTECODE':'1'})
            code=result.returncode;stdout=result.stdout;stderr=result.stderr
        except subprocess.TimeoutExpired as exc:
            code=124;stdout=exc.stdout or b'';stderr=exc.stderr or b''
        if isinstance(stdout,bytes):stdout=stdout.decode(errors='replace')
        if isinstance(stderr,bytes):stderr=stderr.decode(errors='replace')
        (folder/'stdout.log').write_text(stdout);(folder/'stderr.log').write_text(stderr)
        record.update(exit_code=code,status='pass' if code==expected else 'fail',evidence=str(folder))
        summary['commands'].append(record);(folder/'result.json').write_text(json.dumps(record,indent=2)+'\n')
        if code!=expected:raise RuntimeError('command failed: '+str(folder))
        return stdout
    try:
        run(['python3',ROOT/'libjamesdsp/tools/shared_runtime_import.py','verify','--linux-root',ROOT,'--source-repo',source_repo])
        for tool in ['gcc','qmake6','make','git']:run([tool,'--version'])
        summary['linux_revision']=run(['git','rev-parse','HEAD']).strip()
        summary['linux_status']=run(['git','status','--porcelain']).strip()
        summary['source_manifest']=json.loads((ROOT/'libjamesdsp/shared-runtime-source.json').read_text())
        records,missing=corpus_inventory(ROOT)
        summary['missing_corpus']=missing
        (output/'corpus-inventory.json').write_text(json.dumps({'entries':records},indent=2)+'\n')
        build_root.mkdir(parents=True,exist_ok=False);summary['build_root']=str(build_root)
        for mode in ['Debug','Release']:
            for hooks in [False,True]:
                library=build_root/(mode.lower()+('-hooks' if hooks else '-ordinary'));library.mkdir()
                run(['qmake6',ROOT/'libjamesdsp/libjamesdsp.pro','JDSP_SHARED_SOURCE_REPO='+str(source_repo),*mode_arguments(mode,hooks)],library)
                flags=check_flags(library,hooks)
                (output/(library.name+'-flags.json')).write_text(json.dumps(flags,indent=2)+'\n')
                run(['make','-j4'],library)
                check_archive(library/'liblibjamesdsp.a',hooks)
                run(['nm','--defined-only',library/'liblibjamesdsp.a'])
                targets=TARGETS if hooks else {'shared_runtime_import_test.pro':'shared_runtime_import_test'}
                for project,target in targets.items():
                    test=library/target;test.mkdir()
                    run(['qmake6',ROOT/'libjamesdsp/tests'/project,'DSP_LIB_DIR='+str(library),'JDSP_SHARED_SOURCE_REPO='+str(source_repo),*test_arguments(mode)],test)
                    run(['make','-j4'],test)
                    run([test/target],test,timeout=180)
                    summary['native_tests'].append({'mode':mode,'target':target,'hooks':hooks,'status':'pass'})
                    if not hooks:run([test/target,'--intentional-failure'],test,expected=1)
                    if target=='liveprog_runtime_test':
                        # Existing runner owns the per-script120s timeout and expected rejects.
                        args=['python3',ROOT/'libjamesdsp/tests/run_eel_corpus.py',ROOT/'libjamesdsp/tests/eel_corpus_manifest.json',test/target,'--inventory',output/'corpus-inventory.json']
                        if missing:args+=['--skip-missing-external']
                        results_file=output/('corpus-'+mode.lower())/'results.json'
                        args+=['--results',results_file]
                        run(args,timeout=7200)
                        observed=json.loads(results_file.read_text())
                        executed=check_corpus_execution(observed,records,missing)
                        summary.setdefault('corpus_runs',[]).append({'mode':mode,'executed':observed['executed'],'paths':executed,'status':'pass','missing':missing,'results_file':str(results_file)})
        summary['full_corpus_conformant']=not missing
        summary['status']='pass'
    except (RuntimeError,ValueError,OSError,subprocess.SubprocessError) as exc:
        summary['status']='fail';summary['error']=str(exc)
    finally:
        (output/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
    print(summary['status']+': '+str(output/'summary.json'))
    return 0 if summary['status']=='pass' else 1


def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--source-repo',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args(argv)
    return qualify(a.source_repo.resolve(),a.output.resolve())

if __name__=='__main__':sys.exit(main())
