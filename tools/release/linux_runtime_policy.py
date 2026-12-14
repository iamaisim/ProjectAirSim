"""Keep project linker inputs out of runtime payloads; never filter Engine."""
from pathlib import PurePosixPath
import struct


def link_only_name(name):
    return name in ('ProjectAirSimOnnxRuntime.so', 'libonnxruntime.so', 'libz.so') or name.startswith('libtbb')


def link_only_runtime_path(path):
    parts = PurePosixPath(path).parts
    return (len(parts) == 4 and parts[0] != 'Engine' and parts[1:3] == ('Binaries', 'Linux')
            and link_only_name(parts[-1]))


def elf_needed(stream):
    """Read ELF64 little-endian dynamic dependencies without executing binaries."""
    stream.seek(0)
    header = stream.read(64)
    if header[:4] != b'\x7fELF':
        return []
    if header[4:6] != b'\x02\x01' or len(header) != 64:
        raise RuntimeError('Expected Linux x86-64 ELF')
    machine = struct.unpack_from('<H', header, 18)[0]
    if machine != 62:
        raise RuntimeError(f'Unexpected ELF architecture: {machine}')
    offset = struct.unpack_from('<Q', header, 40)[0]
    width, count = struct.unpack_from('<HH', header, 58)
    if not offset or width != 64 or not count:
        raise RuntimeError('ELF section headers required for dependency audit')
    stream.seek(offset)
    sections = [struct.unpack('<IIQQQQIIQQ', stream.read(64)) for _ in range(count)]
    needed = []
    for section in sections:
        if section[1] != 6:
            continue
        strings = sections[section[6]]
        stream.seek(strings[4])
        table = stream.read(strings[5])
        stream.seek(section[4])
        for _ in range(section[5] // 16):
            tag, value = struct.unpack('<qQ', stream.read(16))
            if tag == 1:
                needed.append(table[value:table.index(b'\0', value)].decode())
    stream.seek(0)
    return needed


def audit_runtime_file(path, stream):
    if PurePosixPath(path).parts[0] == 'Engine':
        return
    needed = elf_needed(stream)
    forbidden = [name for name in needed if link_only_name(name)]
    if forbidden:
        raise RuntimeError(f'Cannot omit required runtime dependencies in {path}: {forbidden}')
    stream.seek(0)
    if stream.read(4) == b'\x7fELF':
        # Catch common literal dlopen names as well as DT_NEEDED. Providers
        # and versioned SONAMEs are deliberately preserved.
        stream.seek(0)
        tail = b''
        while chunk := stream.read(1024 * 1024):
            data = tail + chunk
            for name in (b'libtbb.so', b'libtbbmalloc.so', b'libtbbmalloc_proxy.so'):
                if name in data:
                    raise RuntimeError(f'Potential dynamic TBB load in {path}; review before pruning')
            for name in (b'ProjectAirSimOnnxRuntime.so\0', b'libonnxruntime.so\0', b'libz.so\0'):
                if b'\0' + name in data:
                    raise RuntimeError(f'Potential dynamic linker-alias load in {path}; review before pruning')
            tail = data[-128:]
    stream.seek(0)
