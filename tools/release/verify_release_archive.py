"""Validate final release bytes, manifest completeness and target contamination."""
import argparse
import hashlib
import json
from pathlib import PurePosixPath
import struct
import zipfile
from linux_runtime_policy import link_only_runtime_path, audit_runtime_file


def check_payload(path, stream, platform):
    parts = PurePosixPath(path).parts
    if path.startswith('/') or '\\' in path or '..' in parts or ':' in path:
        raise RuntimeError(f'Unsafe archive path: {path}')
    if any(p.lower() in ('.git', '.svn', '.hg', '_cpack_packages') for p in parts):
        raise RuntimeError(f'Forbidden metadata: {path}')
    if parts[-1].lower() == 'projectairsim_server.log':
        raise RuntimeError(f'Generated runtime log: {path}')
    if platform == 'Linux':
        if path.lower().endswith(('.dll', '.lib', '.exe')):
            raise RuntimeError(f'Windows file in Linux payload: {path}')
        # Inspect the PE signature, not merely a possibly renamed extension.
        header = stream.read(64)
        if header[:2] == b'MZ' and len(header) == 64:
            offset = struct.unpack_from('<I', header, 60)[0]
            stream.seek(offset)
            if stream.read(4) == b'PE\0\0':
                raise RuntimeError(f'PE binary in Linux payload: {path}')
        stream.seek(0)


def verify_archive(path, expected_platform=None, expected_sha=None):
    with zipfile.ZipFile(path) as archive:
        infos = [i for i in archive.infolist() if not i.is_dir()]
        names = [i.filename for i in infos]
        if len(set(names)) != len(names):
            raise RuntimeError('Duplicate archive member')
        manifest = json.loads(archive.read('build-manifest.json'))
        platform = manifest['platform']
        if expected_platform and platform != expected_platform:
            raise RuntimeError('Platform mismatch')
        if expected_sha and manifest['source_sha'] != expected_sha:
            raise RuntimeError('Source SHA mismatch')
        entries = manifest['files']
        declared = {e['path']: e for e in entries}
        if len(declared) != len(entries):
            raise RuntimeError('Duplicate manifest entry')
        actual = set(names) - {'build-manifest.json'}
        if set(declared) != actual:
            raise RuntimeError(f'Manifest coverage mismatch: missing={set(declared)-actual}, unlisted={actual-set(declared)}')
        for info in infos:
            if info.filename == 'build-manifest.json':
                continue
            with archive.open(info) as stream:
                check_payload(info.filename, stream, platform)
                if platform == 'Linux' and manifest['component'] not in ('Plugins', 'ROS2Cpp', 'CppClient'):
                    if link_only_runtime_path(info.filename):
                        raise RuntimeError(f'Link-only runtime file: {info.filename}')
                    audit_runtime_file(info.filename, stream)
                digest = hashlib.sha256()
                size = 0
                while chunk := stream.read(1024 * 1024):
                    digest.update(chunk)
                    size += len(chunk)
            entry = declared[info.filename]
            if entry['size'] != size or entry['sha256'] != digest.hexdigest():
                raise RuntimeError(f'Manifest content mismatch: {info.filename}')
        return manifest


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive')
    parser.add_argument('--platform')
    parser.add_argument('--source-sha')
    args = parser.parse_args()
    result = verify_archive(args.archive, args.platform, args.source_sha)
    print(f"Verified {args.archive}: {len(result['files'])} payload files")
