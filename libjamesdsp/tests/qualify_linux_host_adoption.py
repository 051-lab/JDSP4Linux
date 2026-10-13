#!/usr/bin/env python3
"""Qualify the shared Linux native and headless Qt host from a clean revision.

This runner does not qualify the complete GUI, audio backends or editor workflow.
Output must be new; all command and per-script evidence is retained on failure.
"""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import sys
import uuid
from qualify_shared_runtime_import import (ROOT, TARGETS, STRICT, FP, mode_arguments,
    test_arguments, check_flags, corpus_inventory, check_corpus_execution)

ADAPTERS = ('linux_adapter_test', 'linux_adapter_control_test', 'linux_adapter_format_test')
SANITIZERS = ('AddressSanitizer', 'LeakSanitizer', 'UndefinedBehaviorSanitizer', 'runtime error:')
BUILD_ROOT = Path.home()/'Workspace/build/jamesdsp-linux-host-adoption-qualified'


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2)+'\n')


class Evidence:
    def __init__(self, output):
        self.output = output
        output.mkdir(parents=True, exist_ok=False)
        self.commands = []

    def run(self, argv, cwd=ROOT, expected=0, timeout=900):
        folder = self.output/('command-%03d'%len(self.commands)); folder.mkdir()
        command = ['timeout', '--kill-after=5s', str(timeout), *map(str, argv)]
        record = {'argv':command, 'cwd':str(cwd), 'expected_exit':expected}
        write_json(folder/'request.json', record)
        try:
            result = subprocess.run(command, cwd=cwd, capture_output=True, timeout=timeout+15,
                env={**os.environ, 'ASAN_OPTIONS':'detect_leaks=1:abort_on_error=1',
                     'UBSAN_OPTIONS':'halt_on_error=1', 'PYTHONDONTWRITEBYTECODE':'1',
                     'QT_QPA_PLATFORM':'offscreen'})
            code, stdout, stderr = result.returncode, result.stdout, result.stderr
        except subprocess.TimeoutExpired as exc:
            code, stdout, stderr = 124, exc.stdout or b'', exc.stderr or b''
        except OSError as exc:
            code, stdout, stderr = 127, b'', str(exc).encode()
        (folder/'stdout.log').write_bytes(stdout)
        (folder/'stderr.log').write_bytes(stderr)
        sanitizer = any(marker in (stdout+stderr).decode(errors='replace') for marker in SANITIZERS)
        passed = code == expected and not sanitizer
        record.update(exit_code=code, status='pass' if passed else 'fail',
                      sanitizer_report=sanitizer, evidence=str(folder))
        self.commands.append(record); write_json(folder/'result.json', record)
        if not passed: raise RuntimeError('command failed: '+str(folder))
        return stdout.decode(errors='replace')


def roster():
    result = []
    for mode in ('Debug', 'Release'):
        for hooks in (False, True):
            targets = [*ADAPTERS, 'dsp_host_reload_test']
            if hooks: targets += [*TARGETS.values(), 'liveprog_control_test']
            result += [(mode, hooks, target) for target in targets]
    return result


def has_negative(target):
    return target in (*ADAPTERS, 'liveprog_publication_test', 'liveprog_control_test', 'dsp_host_reload_test')


def validate_execution(report, records, missing):
    def identities(items):
        if any(item.get('status') != 'pass' for item in items):
            raise ValueError('failed execution record')
        return Counter((item['mode'], item['hooks'], item.get('target')) for item in items)
    expected = roster()
    if identities(report['tests']) != Counter(expected):
        raise ValueError('native/Qt execution roster incomplete or duplicated')
    if identities(report['negative_controls']) != Counter(item for item in expected if has_negative(item[2])):
        raise ValueError('intentional negative execution roster incomplete')
    if identities(report['archives']) != Counter((mode,hooks,None) for mode in ('Debug','Release') for hooks in (False,True)):
        raise ValueError('fresh archive roster incomplete')
    if Counter(run['mode'] for run in report['corpus_runs']) != Counter(('Debug','Release')):
        raise ValueError('corpus modes incomplete')
    for run in report['corpus_runs']:
        observed = run['observed']
        check_corpus_execution(observed, records, missing)
        for selected, executed in zip(records, observed['results']):
            if selected['expected_compile'] == 'pass':
                if executed['exit_code'] != 0: raise ValueError('corpus pass has nonzero exit')
            elif executed['exit_code'] != -6 or executed['parser_result'] != selected['expected_parser_result']:
                raise ValueError('expected parser reject identity changed')


def check_adoption_archive(evidence, path, hooks):
    symbols = evidence.run(['nm', '--defined-only', path])
    members = evidence.run(['ar', 't', path])
    names = Counter(line.split()[-1] for line in symbols.splitlines()
                    if len(line.split()) >= 3 and line.split()[-2] in ('T','D','B','R'))
    for symbol in ('NSEEL_code_compile','NSEEL_VM_alloc','LiveProgRuntimeCreate','LiveProgBankCreate',
                   'LiveProgSourceParse','NSEEL_HOSTSTUB_EnterMutex','NSEEL_HOSTSTUB_LeaveMutex',
                   'JDSP_LiveprogCreate','JDSP_LiveprogTryPublishConfigured','LiveProgProcess','LiveProgStringParser'):
        if names[symbol] != 1: raise ValueError('archive definition count '+symbol+': '+str(names[symbol]))
    if 'liveprogWrapper.o' in members or any(name in names for name in
            ('LiveProgGetCurrentVm','LiveProgGetCurrentVM','LiveProgGetVm','LiveProgGetVM','loadDelay')):
        raise ValueError('private legacy wrapper in active archive')
    test_hooks = [name for name in names if 'ForTests' in name]
    if bool(test_hooks) != hooks: raise ValueError('ordinary/hook archive isolation failed')
    return {'definitions':dict(names), 'members':members.splitlines()}


def check_test_flags(build, hooks, legacy, cpp=False):
    text = (build/'Makefile').read_text()
    flags = next(line for line in text.splitlines() if line.startswith(('CXXFLAGS ' if cpp else 'CFLAGS ')))
    for flag in STRICT.split()+FP.split():
        if flag not in flags: raise ValueError('missing test compiler flag '+flag)
    if flags.rfind('-fno-fast-math') < flags.rfind('-ffast-math'): raise ValueError('test fast-math wins')
    definitions = next(line for line in text.splitlines() if line.startswith('DEFINES '))
    if ('-DJDSP_TEST_HOOKS' in definitions) != hooks: raise ValueError('test hook mismatch')
    if legacy and '-UNDEBUG' not in flags: raise ValueError('legacy assertions disabled')
    if not legacy and '-DNDEBUG' not in definitions: raise ValueError('negative control must exercise NDEBUG')
    return {'flags':flags, 'DEFINES':definitions}


def qualify(source_repo, output):
    evidence = Evidence(output)
    summary = {'status':'running','commands':evidence.commands,'archives':[], 'tests':[],
               'negative_controls':[], 'corpus_runs':[], 'full_corpus_conformant':False}
    try:
        evidence.run(['python3',ROOT/'libjamesdsp/tools/shared_runtime_import.py','verify',
                      '--linux-root',ROOT,'--source-repo',source_repo])
        summary['linux_revision'] = evidence.run(['git','rev-parse','HEAD']).strip()
        summary['linux_status'] = evidence.run(['git','status','--porcelain']).strip()
        summary['core_revision'] = evidence.run(['git','rev-parse','HEAD'],source_repo).strip()
        summary['core_status'] = evidence.run(['git','status','--porcelain'],source_repo).strip()
        if summary['linux_status'] or summary['core_status']: raise ValueError('qualification requires clean Linux and core revisions')
        for tool in ('gcc','g++','qmake6','make','git'): evidence.run([tool,'--version'])
        editor = ROOT/'src/subprojects/EELEditor'
        summary['editor_revision'] = evidence.run(['git','rev-parse','HEAD'],editor).strip()
        evidence.run(['git','diff','--exit-code','HEAD','--','src/subprojects/EELEditor'])
        summary['source_manifest'] = json.loads((ROOT/'libjamesdsp/shared-runtime-source.json').read_text())
        records, missing = corpus_inventory(ROOT)
        manifest = json.loads((ROOT/'libjamesdsp/tests/eel_corpus_manifest.json').read_text())
        rejects = {item['path']:item['expected_parser_result'] for item in manifest['additional'] if item['expected_compile']=='fail'}
        for item in records:
            if item['expected_compile']=='fail': item['expected_parser_result']=rejects[item['path']]
        summary['missing_corpus'] = missing
        write_json(output/'corpus-inventory.json', {'entries':records})
        build_root = BUILD_ROOT/('run-'+uuid.uuid4().hex)
        build_root.mkdir(parents=True,exist_ok=False); summary['build_root']=str(build_root)
        for mode in ('Debug','Release'):
            for hooks in (False,True):
                library = build_root/(mode.lower()+('-hooks' if hooks else '-ordinary')); library.mkdir()
                evidence.run(['qmake6',ROOT/'libjamesdsp/libjamesdsp.pro','JDSP_SHARED_SOURCE_REPO='+str(source_repo),*mode_arguments(mode,hooks)],library)
                flags=check_flags(library,hooks); write_json(output/(library.name+'-flags.json'),flags)
                evidence.run(['make','-j4'],library)
                archive=library/'liblibjamesdsp.a'
                checked=check_adoption_archive(evidence,archive,hooks)
                write_json(output/(library.name+'-archive.json'),checked)
                summary['archives'].append({'mode':mode,'hooks':hooks,'archive':str(archive),'status':'pass'})
                for selected_mode, selected_hooks, target in roster():
                    if (mode,hooks)!=(selected_mode,selected_hooks): continue
                    test=library/target; test.mkdir()
                    qt=target in ('liveprog_control_test','dsp_host_reload_test')
                    project=(ROOT/'src/tests' if qt else ROOT/'libjamesdsp/tests')/('tests.pro' if target=='liveprog_runtime_test' else target+'.pro')
                    legacy=target in TARGETS.values() and target!='liveprog_publication_test'
                    args=test_arguments(mode)+(['DEFINES+=JDSP_TEST_HOOKS'] if hooks else []) if legacy else mode_arguments(mode,hooks)
                    evidence.run(['qmake6',project,'DSP_LIB_DIR='+str(library),'JDSP_SHARED_SOURCE_REPO='+str(source_repo),*args],test)
                    write_json(output/(library.name+'-'+target+'-flags.json'),check_test_flags(test,hooks,legacy,qt or target=='liveprog_publication_test'))
                    evidence.run(['make','-j4'],test)
                    evidence.run([test/target],test,timeout=180)
                    item={'mode':mode,'hooks':hooks,'target':target,'status':'pass','binary':str(test/target)}
                    summary['tests'].append(item)
                    if has_negative(target):
                        evidence.run([test/target,'--intentional-failure'],test,expected=1,timeout=180)
                        summary['negative_controls'].append(dict(item))
                    print('passed', mode, hooks, target, flush=True)
                    if target=='liveprog_runtime_test':
                        results_file=output/('corpus-'+mode.lower())/'results.json'
                        args=['python3',ROOT/'libjamesdsp/tests/run_eel_corpus.py',ROOT/'libjamesdsp/tests/eel_corpus_manifest.json',test/target,'--inventory',output/'corpus-inventory.json','--results',results_file]
                        if missing: args+=['--skip-missing-external']
                        evidence.run(args,timeout=7200)
                        observed=json.loads(results_file.read_text()); check_corpus_execution(observed,records,missing)
                        summary['corpus_runs'].append({'mode':mode,'results_file':str(results_file),'observed':observed})
        validate_execution(summary,records,missing)
        if evidence.run(['git','status','--porcelain']).strip(): raise ValueError('qualification modified Linux source')
        summary['full_corpus_conformant']=not missing
        summary['status']='pass'
    except (RuntimeError,ValueError,KeyError,OSError,subprocess.SubprocessError) as exc:
        summary['status']='fail'; summary['error']=str(exc)
    finally: write_json(output/'summary.json',summary)
    print(summary['status']+': '+str(output/'summary.json'),flush=True)
    return int(summary['status']!='pass')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-repo',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    return qualify(args.source_repo.resolve(),args.output.resolve())

if __name__=='__main__': sys.exit(main())
