import hashlib
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from verify_release_archive import verify_archive
from linux_runtime_policy import link_only_runtime_path, audit_runtime_file, elf_needed


class ArchiveIntegrityTests(unittest.TestCase):
    def archive(self, root, files, entries=None, component='Plugins'):
        path = root / 'test.zip'
        if entries is None:
            entries = [dict(path=n, size=len(b), sha256=hashlib.sha256(b).hexdigest()) for n,b in files.items()]
        with zipfile.ZipFile(path, 'w') as z:
            for name, data in files.items():
                z.writestr(name, data)
            z.writestr('build-manifest.json', json.dumps(dict(platform='Linux',source_sha='sha',component=component,files=entries)))
        return path

    def test_rejects_contamination_even_when_manifest_matches(self):
        pe = bytearray(132)
        pe[:2] = b'MZ'
        struct.pack_into('<I', pe, 60, 128)
        pe[128:] = b'PE\0\0'
        for name, data in [('x.DLL', b'x'), ('x.lib', b'x'), ('Eigen/.git/objects/pack/a', b'x'), ('renamed.bin', bytes(pe)), ('projectairsim_server.log', b'x')]:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as temp:
                with self.assertRaises(RuntimeError):
                    verify_archive(self.archive(Path(temp), {name:data}))

    def test_manifest_coverage_and_hashes(self):
        good = dict(path='file',size=1,sha256=hashlib.sha256(b'x').hexdigest())
        for entries in ([], [good,good], [{**good,'path':'missing'}], [{**good,'size':2}], [{**good,'sha256':'bad'}]):
            with self.subTest(entries=entries), tempfile.TemporaryDirectory() as temp:
                with self.assertRaises(RuntimeError):
                    verify_archive(self.archive(Path(temp), {'file':b'x'}, entries))

    def test_plugin_link_inputs_and_models_remain_valid(self):
        names = ['SimLibs/shared_libs/'+n for n in ('ProjectAirSimOnnxRuntime.so','libonnxruntime.so','libonnxruntime.so.1.12.1','libz.so.1','libonnxruntime_providers_cuda.so')]
        names += ['SimLibs/jsbsim/models/a.xml','SimLibs/core_sim/jsbsim/models/a.xml','COPYING']
        with tempfile.TemporaryDirectory() as temp:
            verify_archive(self.archive(Path(temp), {n:b'x' for n in names}))

    def test_runtime_policy_does_not_strip_engine_or_plugin_aliases(self):
        for name in ('ProjectAirSimOnnxRuntime.so','libonnxruntime.so','libz.so','libtbb.so.12'):
            self.assertTrue(link_only_runtime_path('Blocks/Binaries/Linux/'+name))
            self.assertFalse(link_only_runtime_path('Engine/Binaries/Linux/'+name))
            self.assertFalse(link_only_runtime_path('Plugins/ProjectAirSim/SimLibs/shared_libs/'+name))
        self.assertFalse(link_only_runtime_path('Blocks/Binaries/Linux/libz.so.1'))

    def test_elf_dependency_and_dynamic_load_guard(self):
        for dependency, fails in [('libz.so.1',False), ('libtbb.so.12',True), ('libonnxruntime.so',True)]:
            strings = b'\0'+dependency.encode()+b'\0'
            header = bytearray(64)
            header[:6] = b'\x7fELF\x02\x01'
            struct.pack_into('<H',header,18,62)
            struct.pack_into('<Q',header,40,64)
            struct.pack_into('<HH',header,58,64,2)
            sections = struct.pack('<IIQQQQIIQQ',0,3,0,0,192,len(strings),0,0,1,0)
            sections += struct.pack('<IIQQQQIIQQ',0,6,0,0,192+len(strings),16,0,0,8,16)
            data = bytes(header)+sections+strings+struct.pack('<qQ',1,1)
            self.assertEqual(elf_needed(io.BytesIO(data)),[dependency])
            if fails:
                with self.assertRaises(RuntimeError): audit_runtime_file('Blocks/Binaries/Linux/app',io.BytesIO(data))
            else:
                audit_runtime_file('Blocks/Binaries/Linux/app',io.BytesIO(data))
                with self.assertRaises(RuntimeError): audit_runtime_file('Blocks/Binaries/Linux/app',io.BytesIO(data+b'libtbb.so.12\0'))


if __name__ == '__main__': unittest.main()
