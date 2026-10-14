#!/usr/bin/env python3
"""Build and qualify clean Linux/editor candidates without starting audio backends.

--source-repo is the verified JamesDSPManager source of the imported native core.
Every command retains its request, result and stdout/stderr, including failures.
"""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import sys
import uuid
from qualify_linux_host_adoption import Evidence, write_json, validate_execution
from qualify_shared_runtime_import import ROOT, STRICT, FP, corpus_inventory

COMPONENTS = {
    'EELEditor': ('src/EELEditor.pri', None),
    'FlatTabWidget': ('FlatTabWidget/FlatTabWidget.pri', '0dd44012961a0307bd025b1cff7119b336303391'),
    'GraphicEQWidget': ('GraphicEQWidget/GraphicEQWidget.pri', '9d13ce5619cfc3d48d910463ad15595cb971e193'),
    'LiquidEqualizerWidget': ('LiquidEqualizerWidget.pri', '013055c360c66a08325208065211ffba1f5bc192'),
}


def check_components(evidence, root):
    result = {}
    for name, (include, qualified) in COMPONENTS.items():
        relative = 'src/subprojects/'+name
        entry = evidence.run(['git','ls-tree','HEAD','--',relative], root).split()
        if len(entry) < 3 or entry[0] != '160000':
            raise ValueError('missing committed gitlink '+name)
        expected = entry[2]
        folder = root/relative
        actual = evidence.run(['git','rev-parse','HEAD'],folder).strip()
        if actual != expected or (qualified and actual != qualified):
            raise ValueError('mismatched component revision '+name)
        if evidence.run(['git','status','--porcelain','--untracked-files=all'],folder).strip():
            raise ValueError('dirty component '+name)
        if not (folder/include).is_file():
            raise ValueError('missing GUI include '+name+'/'+include)
        result[name] = actual
    return result


def check_binary(path):
    if not path.is_file() or not os.access(path, os.X_OK):
        raise ValueError('missing executable binary '+str(path))


def check_gui_flags(build, hooks=False, assertions=False, static_archive=False):
    lines = (build/'Makefile').read_text().splitlines()
    def field(name):
        return next((line for line in lines if line.startswith(name+' ')), '')
    flags = field('CXXFLAGS'); definitions = field('DEFINES'); link = field('LFLAGS')
    for flag in STRICT.split()+FP.split():
        if flag not in flags: raise ValueError('missing GUI compiler flag '+flag)
    for flag in FP.split():
        if flags.rfind(flag) < flags.rfind('-ffast-math'):
            raise ValueError('unsafe GUI floating point policy')
    if not static_archive and '-fsanitize=address,undefined' not in link:
        raise ValueError('missing GUI sanitizer link policy')
    if ('-DJDSP_TEST_HOOKS' in definitions) != hooks:
        raise ValueError('GUI hook isolation mismatch')
    if assertions and '-DNDEBUG' not in definitions:
        raise ValueError('negative controls must exercise NDEBUG')
    return {'CXXFLAGS':flags, 'DEFINES':definitions, 'LFLAGS':link}


def validate_report(report, records, missing):
    native = report['native']
    if native['status'] != 'pass': raise ValueError('native qualification failed')
    validate_execution(native, records, missing)
    expected = {
        'binaries': ('editor','pipewire','pulseaudio'),
        'smoke': ('editor',),
        'tests': ('workflow','host','mainwindow'),
        'negative_controls': ('workflow','host','mainwindow'),
    }
    for kind, targets in expected.items():
        items = report[kind]
        if Counter((item['mode'],item['target']) for item in items) != Counter(
                (mode,target) for mode in ('Debug','Release') for target in targets):
            raise ValueError('incomplete or duplicated '+kind+' roster')
        for item in items:
            if item['status'] != 'pass': raise ValueError('failed '+kind)
            check_binary(Path(item['binary']))
            if kind == 'binaries': continue
            try: command = report['commands'][item['command']]
            except (IndexError,KeyError): raise ValueError('missing execution command')
            negative = kind == 'negative_controls'
            argv = command['argv']
            expected_args = [item['binary']] + (['--intentional-failure'] if negative else ['--smoke-test'] if kind=='smoke' else [])
            if argv[3:] != expected_args or command['status'] != 'pass' or command['sanitizer_report']:
                raise ValueError('missing actual offscreen execution')
            if command['exit_code'] != int(negative) or command['expected_exit'] != int(negative):
                raise ValueError('ineffective execution/negative control')


def qualify(source_repo, output):
    evidence = Evidence(output)
    report = {'status':'running','commands':evidence.commands,'binaries':[],
              'tests':[],'negative_controls':[],'smoke':[],
              'unexecuted_gates':['audio backend processing','listening','Android','ViPER','Windows'],
              'full_corpus_conformant':False}
    try:
        report['components'] = check_components(evidence, ROOT)
        for name, folder in [('linux',ROOT),('core',source_repo)]:
            report[name+'_revision'] = evidence.run(['git','rev-parse','HEAD'],folder).strip()
            if evidence.run(['git','status','--porcelain','--untracked-files=all'],folder).strip():
                raise ValueError('qualification requires clean '+name+' revision')
        evidence.run(['python3',ROOT/'libjamesdsp/tools/shared_runtime_import.py','verify',
                      '--linux-root',ROOT,'--source-repo',source_repo])
        records, missing = corpus_inventory(ROOT)
        manifest = json.loads((ROOT/'libjamesdsp/tests/eel_corpus_manifest.json').read_text())
        rejects = {item['path']:item['expected_parser_result'] for item in manifest['additional'] if item['expected_compile']=='fail'}
        for item in records:
            if item['expected_compile']=='fail': item['expected_parser_result']=rejects[item['path']]
        report['missing_corpus'] = missing
        evidence.run(['python3',ROOT/'libjamesdsp/tests/qualify_linux_host_adoption.py',
                      '--source-repo',source_repo,'--output',output/'native'],timeout=21600)
        report['native'] = json.loads((output/'native/summary.json').read_text())
        if report['native']['linux_revision'] != report['linux_revision'] or report['native']['core_revision'] != report['core_revision']:
            raise ValueError('native source identity mismatch')
        build = Path.home()/'Workspace/build/jamesdsp-linux-editor-qualified'/('run-'+uuid.uuid4().hex)
        build.mkdir(parents=True,exist_ok=False); report['build_root']=str(build)
        editor = ROOT/'src/subprojects/EELEditor'
        def compile_project(folder, project, args, hooks=False, assertions=False, static_archive=False):
            folder.mkdir(parents=True,exist_ok=False)
            evidence.run(['qmake6',project,*args],folder)
            policy=check_gui_flags(folder,hooks,assertions,static_archive)
            write_json(output/(folder.parent.name+'-'+folder.name+'-flags.json'),policy)
            evidence.run(['make','-j4'],folder)
        def execute(mode, target, binary, kind):
            check_binary(binary)
            index=len(evidence.commands)
            negative=kind=='negative_controls'
            args=['--intentional-failure'] if negative else ['--smoke-test'] if kind=='smoke' else []
            evidence.run([binary,*args],binary.parent,expected=int(negative),timeout=180)
            report[kind].append(dict(mode=mode,target=target,binary=str(binary),status='pass',command=index))
        for mode in ('Debug','Release'):
            folder=build/mode.lower();folder.mkdir()
            args=['CONFIG+='+mode.lower(),'CONFIG-='+('release' if mode=='Debug' else 'debug'),
                  'QMAKE_CFLAGS+='+STRICT+' '+FP,'QMAKE_CXXFLAGS+='+STRICT+' '+FP,
                  'QMAKE_CXXFLAGS_RELEASE+='+FP,'QMAKE_LFLAGS+=-fsanitize=address,undefined']
            archives={item['hooks']:Path(item['archive']).parent for item in report['native']['archives'] if item['mode']==mode}
            # The application project expects its ordinary archive in this sibling directory.
            (folder/'libjamesdsp').symlink_to(archives[False],target_is_directory=True)
            for target in ('editor','pipewire','pulseaudio'):
                project=editor/'src/src.pro' if target=='editor' else ROOT/'src/src.pro'
                extra=['CONFIG+=COMPILE_STANDALONE'] if target=='editor' else ['CONFIG+=USE_PULSEAUDIO'] if target=='pulseaudio' else []
                dest=folder/target;compile_project(dest,project,args+extra)
                binary=dest/('eeleditor' if target=='editor' else 'jamesdsp');check_binary(binary)
                report['binaries'].append(dict(mode=mode,target=target,binary=str(binary),status='pass'))
                if target=='editor':execute(mode,target,binary,'smoke')
                print('built',mode,target,flush=True)
            lib=folder/'editor-library'
            compile_project(lib,editor/'src/src.pro',args+['DEFINES+=EELEDITOR_TEST_HOOKS'],static_archive=True)
            for target in ('workflow','host','mainwindow'):
                project=ROOT/('src/eeleditor_mainwindow_test.pro' if target=='mainwindow' else 'src/tests/eeleditor_'+target+'_test.pro')
                dest=folder/target
                extra=['EELEDITOR_SOURCE_DIR='+str(editor),'EELEDITOR_LIB_DIR='+str(lib),'DSP_LIB_DIR='+str(archives[True])]
                compile_project(dest,project,args+extra,hooks=target!='workflow',assertions=True)
                binary=dest/('eeleditor_'+target+'_test')
                execute(mode,target,binary,'tests');execute(mode,target,binary,'negative_controls')
                print('tested',mode,target,flush=True)
        evidence.run(['python3',ROOT/'meta/tests/workflow_contract_test.py'])
        evidence.run(['python3',ROOT/'meta/tests/build_configuration_test.py','--source-repo',source_repo,'--output',output/'configuration','-v'])
        validate_report(report,records,missing)
        if check_components(evidence,ROOT) != report['components']:
            raise ValueError('component identities changed during qualification')
        for name,folder in [('linux',ROOT),('core',source_repo)]:
            if evidence.run(['git','rev-parse','HEAD'],folder).strip()!=report[name+'_revision'] or evidence.run(['git','status','--porcelain','--untracked-files=all'],folder).strip():
                raise ValueError('source changed during qualification')
        report['full_corpus_conformant']=not missing
        report['status']='pass'
    except (RuntimeError,ValueError,KeyError,OSError,subprocess.SubprocessError) as exc:
        report['status']='fail';report['error']=str(exc)
    finally:write_json(output/'summary.json',report)
    print(report['status']+': '+str(output/'summary.json'),flush=True)
    return int(report['status']!='pass')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-repo',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    return qualify(args.source_repo.resolve(),args.output.resolve())

if __name__=='__main__':sys.exit(main())
