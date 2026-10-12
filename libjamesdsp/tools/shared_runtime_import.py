#!/usr/bin/env python3
"""Import/verify fixed shared-runtime ownership from immutable Manager Git blobs.

Mutating callers must exclude concurrent writers to their checkout. Replacement
rolls back ordinary exceptions; verification detects interruption, not crash
atomicity. Builds verify imports but never regenerate them implicitly.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
import tempfile

SOURCE_URL = 'https://github.com/051-lab/JamesDSPManager.git'
LINUX_URL = 'https://github.com/051-lab/JDSP4Linux.git'
SOURCE_PREFIX = 'Main/libjamesdsp/jni/jamesdsp/jdsp/Effects'
DEST_PREFIX = 'libjamesdsp/subtree/' + SOURCE_PREFIX
MANIFEST = 'libjamesdsp/shared-runtime-source.json'
SHARED_FILES = ('liveprogBank.c','liveprogBank.h','liveprogRuntime.c','liveprogRuntime.h',
                'liveprogDiagnostic.h','liveprogProgramInternal.h',
                'liveprogSourceInternal.c','liveprogSourceInternal.h')


def git(repo, *args, input=None):
    try:
        return subprocess.check_output(['git','--no-replace-objects','-C',str(repo),*args],
                                       stderr=subprocess.PIPE,timeout=60,input=input)
    except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        raise ValueError('invalid/unavailable Git source identity: '+str(exc)) from exc


def commit_id(repo, revision):
    if not isinstance(revision,str) or not re.fullmatch('[0-9a-f]{40}',revision):
        raise ValueError('require a full lowercase 40-character commit identity')
    if git(repo,'rev-parse','--verify',revision+'^{commit}').decode().strip()!=revision:
        raise ValueError('source identity is not the specified commit')


def repository_identity(repo, url):
    if git(repo,'remote','get-url','origin').decode().strip()!=url:
        raise ValueError('repository identity: origin must be '+url)


def relative(name):
    if (not isinstance(name,str) or not name or '\\' in name or
            any(ord(c)<32 for c in name) or PurePosixPath(name).is_absolute() or
            any(c in ('','.','..') for c in name.split('/'))):
        raise ValueError('unsafe destination/source path')
    return name


def checked_path(root, name=''):
    # Do not resolve away symlinks before checking them, including root parents.
    p=Path(os.path.abspath(root))
    parts=list(reversed(p.parents))+[p]
    if name:
        relative(name)
        parts += [p.joinpath(*name.split('/')[:i]) for i in range(1,len(name.split('/'))+1)]
    for part in parts:
        try:mode=part.lstat().st_mode
        except FileNotFoundError:continue
        if stat.S_ISLNK(mode):raise ValueError('symlink in owned path: '+str(part))
        if part!=parts[-1] and not stat.S_ISDIR(mode):raise ValueError('non-directory owned parent: '+str(part))
    return parts[-1]


def tree_blobs(repo, revision, prefix):
    commit_id(repo,revision)
    records=git(repo,'ls-tree','-rz',revision,'--',prefix).split(b'\0')
    entries=[]
    for record in records:
        if not record:continue
        info,name=record.split(b'\t',1)
        mode,kind,oid=info.split()
        path=relative(name.decode('utf-8'))
        if not (path.startswith(prefix+'/eel2/') or path in {prefix+'/'+n for n in SHARED_FILES}):
            continue
        if mode!=b'100644' or kind!=b'blob':raise ValueError('nonregular Git source entry: '+path)
        entries.append((path,oid))
    if not entries:return {}
    stream=io.BytesIO(git(repo,'cat-file','--batch',input=b''.join(oid+b'\n' for _,oid in entries)))
    result={}
    for path,oid in entries:
        header=stream.readline().split()
        if len(header)!=3 or header[0]!=oid or header[1]!=b'blob':raise ValueError('invalid Git blob response')
        size=int(header[2]);data=stream.read(size)
        if len(data)!=size or stream.read(1)!=b'\n':raise ValueError('incomplete Git blob response')
        result[path]=data
    if stream.read():raise ValueError('extra Git blob response')
    return result


def owned_blobs(source_repo: Path, revision: str) -> dict[str, bytes]:
    repository_identity(source_repo,SOURCE_URL)
    blobs=tree_blobs(source_repo,revision,SOURCE_PREFIX)
    names=[n for n in blobs if n.startswith(SOURCE_PREFIX+'/eel2/')]
    if not names:raise ValueError('incomplete import: missing eel2 tree')
    for n in SHARED_FILES:
        path=SOURCE_PREFIX+'/'+n
        if path not in blobs:raise ValueError('incomplete import: missing '+n)
        names.append(path)
    return {DEST_PREFIX+n[len(SOURCE_PREFIX):]:blobs[n] for n in sorted(names)}


def manifest_for(revision, blobs):
    return dict(schema_version=1,source_repository=SOURCE_URL,source_revision=revision,
                source_prefix=SOURCE_PREFIX,destination_prefix=DEST_PREFIX,
                files=[dict(source_path=SOURCE_PREFIX+n[len(DEST_PREFIX):],
                            destination_path=n,sha256=hashlib.sha256(data).hexdigest())
                       for n,data in sorted(blobs.items())])


def no_duplicate_keys(pairs):
    d={}
    for k,v in pairs:
        if k in d:raise ValueError('duplicate manifest key: '+k)
        d[k]=v
    return d


def read_manifest(root):
    p=checked_path(root,MANIFEST)
    if not p.is_file():raise ValueError('missing/nonregular import manifest')
    try:
        return json.loads(p.read_bytes(),object_pairs_hook=no_duplicate_keys)
    except (UnicodeError,json.JSONDecodeError) as exc:raise ValueError('invalid manifest JSON') from exc


def filesystem_inventory(root):
    directory=checked_path(root,DEST_PREFIX+'/eel2')
    if not directory.is_dir():raise ValueError('missing/non-directory eel2 import')
    files=set()
    for parent,dirs,names in os.walk(directory,followlinks=False):
        for n in dirs+names:
            p=Path(parent)/n
            name=p.relative_to(root).as_posix()
            checked_path(root,name)
            if not p.is_dir():
                if not stat.S_ISREG(p.lstat().st_mode):raise ValueError('nonregular owned file: '+name)
                files.add(name)
    for n in SHARED_FILES:
        p=checked_path(root,DEST_PREFIX+'/'+n)
        if p.exists():
            if not stat.S_ISREG(p.lstat().st_mode):raise ValueError('nonregular owned file: '+str(p))
            files.add(p.relative_to(root).as_posix())
    return files


def verify_bytes(root, blobs):
    if filesystem_inventory(root)!=set(blobs):raise ValueError('owned file inventory mismatch: deleted/extra/incomplete import')
    for n,data in blobs.items():
        if checked_path(root,n).read_bytes()!=data:raise ValueError('owned file differs from Git source: '+n)


def verify_import(linux_root: Path, source_repo: Path) -> None:
    root=checked_path(linux_root)
    m=read_manifest(root)
    if not isinstance(m,dict):raise ValueError('invalid manifest schema')
    blobs=owned_blobs(source_repo,m.get('source_revision'))
    if m!=manifest_for(m['source_revision'],blobs):raise ValueError('manifest schema/provenance/inventory differs from Git source')
    verify_bytes(root,blobs)


def bootstrap(root, revision):
    repository_identity(root,LINUX_URL)
    commit_id(root,revision)
    blobs=tree_blobs(root,revision,DEST_PREFIX)
    expected={n:d for n,d in blobs.items() if n.startswith(DEST_PREFIX+'/eel2/') or n in {DEST_PREFIX+'/'+n for n in SHARED_FILES}}
    if not any(n.startswith(DEST_PREFIX+'/eel2/') for n in expected):raise ValueError('missing Linux bootstrap tree')
    verify_bytes(root,expected)
    return expected


def import_runtime(linux_root: Path, source_repo: Path, revision: str,
                   bootstrap_from: str | None = None) -> None:
    root=checked_path(linux_root)
    new=owned_blobs(source_repo,revision)
    manifest_path=checked_path(root,MANIFEST)
    if manifest_path.exists():
        if bootstrap_from is not None:raise ValueError('bootstrap only allowed before first import')
        verify_import(root,source_repo)
        old=owned_blobs(source_repo,read_manifest(root)['source_revision'])
    else:
        if bootstrap_from is None:raise ValueError('initial import requires --bootstrap-from exact Linux commit')
        old=bootstrap(root,bootstrap_from)
    encoded=(json.dumps(manifest_for(revision,new),indent=2)+'\n').encode()
    if old==new and manifest_path.exists() and manifest_path.read_bytes()==encoded:return
    changes=dict(new);changes[MANIFEST]=encoded
    paths=set(old)|set(changes)
    for n in paths:checked_path(root,n)
    # Stage under the same filesystem; never stage inside the owned EEL tree.
    stage=Path(tempfile.mkdtemp(prefix='.shared-runtime-stage-',dir=root))
    previous={}
    try:
        for i,n in enumerate(sorted(paths)):
            p=checked_path(root,n)
            previous[n]=p.read_bytes() if p.exists() else None
            if n in changes:
                f=stage/str(i);f.write_bytes(changes[n]);f.chmod(0o644)
        replaced=[]
        try:
            # Manifest last so an interrupted source update fails verification.
            ordered=sorted(paths-{MANIFEST})+[MANIFEST]
            positions={n:i for i,n in enumerate(sorted(paths))}
            for n in ordered:
                p=checked_path(root,n)
                p.parent.mkdir(parents=True,exist_ok=True)
                if n in changes:os.replace(stage/str(positions[n]),p)
                else:p.unlink()
                replaced.append(n)
            verify_import(root,source_repo)
        except Exception:
            for i,n in enumerate(reversed(replaced)):
                p=checked_path(root,n)
                if previous[n] is None:p.unlink(missing_ok=True)
                else:
                    f=stage/('restore-'+str(i));f.write_bytes(previous[n]);f.chmod(0o644)
                    os.replace(f,p)
            raise
    finally:shutil.rmtree(stage)


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    sub=parser.add_subparsers(dest='command',required=True)
    for command in ('import','verify'):
        p=sub.add_parser(command)
        p.add_argument('--linux-root',type=Path,required=True)
        p.add_argument('--source-repo',type=Path,required=True)
        if command=='import':
            p.add_argument('--revision',required=True)
            p.add_argument('--bootstrap-from')
    args=parser.parse_args(argv)
    try:
        if args.command=='verify':verify_import(args.linux_root,args.source_repo)
        else:import_runtime(args.linux_root,args.source_repo,args.revision,args.bootstrap_from)
    except (ValueError,OSError) as exc:
        print('shared runtime verification/import failed: '+str(exc),file=sys.stderr)
        return 1
    print('shared runtime '+args.command+': verified')
    return 0

if __name__=='__main__':sys.exit(main())
