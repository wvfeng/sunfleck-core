"""Integrity checks for packaging; no browser/environment expansion."""
import importlib.util
import json
import socket
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/web'))
import release
from serve import Handler, PreviewServer, package

class Packaging(unittest.TestCase):
    def test_candidate_uses_external_api_guide_and_local_contracts(self):
        with tempfile.TemporaryDirectory() as temp:
            guide = Path(temp) / 'guide.md'
            destination = Path(temp) / 'contracts'
            with self.assertRaisesRegex(FileNotFoundError, '--api-support'):
                release.copy_contracts(destination, guide)
            guide.write_bytes(b'# Web API')
            release.copy_contracts(destination, guide)
            self.assertEqual((destination / 'web-api-support.md').read_bytes(), guide.read_bytes())
            for name in ('web-api-inventory.json', 'web-delivery.md'):
                self.assertEqual((destination / name).read_bytes(), (ROOT / 'docs' / name).read_bytes())

    def test_browser_matrix_requires_both_external_drop_cases(self):
        matrix = json.loads((ROOT / 'tests/web/matrix.json').read_text(encoding='utf-8'))
        cases = [dict(host=h, test=t, dpr=d, result='passed')
                 for h in ('cpp', 'dotnet') for t, ds in matrix for d in ds]
        expected = release.verify_suite(dict(result='passed', cases=cases))
        self.assertEqual(len(expected), 22)
        for host in ('cpp', 'dotnet'):
            self.assertIn((host, 'external-drop', 1), expected)
        old = [case for case in cases if case['test'] != 'external-drop']
        for rejected in (old, old + old[:2], cases + cases[:1], cases[:-1] + [dict(cases[-1], result='failed')]):
            with self.assertRaisesRegex(ValueError, '22-case'):
                release.verify_suite(dict(result='passed', cases=rejected))

    def test_framework_asset_connection_burst(self):
        # Simulate a busy server not yet scheduled to accept the connections.
        with PreviewServer(('127.0.0.1', 0), Handler) as server:
            for _ in range(16):
                client = socket.create_connection(server.server_address, timeout=2)
                self.addCleanup(client.close)

    def test_tampered_original_and_compressed_assets(self):
        with tempfile.TemporaryDirectory() as temp:
            site = Path(temp)
            (site / 'main.js').write_text('console.log(1)', encoding='utf-8')
            package(site)
            release.verify_assets(site)
            (site / 'main.js').write_text('console.log(2)', encoding='utf-8')
            with self.assertRaisesRegex(ValueError, 'Asset mismatch'):
                release.verify_assets(site)
            package(site)
            import gzip
            (site / 'main.js.gz').write_bytes(gzip.compress(b'old content'))
            with self.assertRaisesRegex(ValueError, 'Compressed asset mismatch'):
                release.verify_assets(site)

    def test_incomplete_and_escaping_manifest(self):
        with tempfile.TemporaryDirectory() as temp:
            site = Path(temp)
            (site / 'main.js').write_text('hello', encoding='utf-8')
            package(site)
            manifest = json.loads((site / 'asset-manifest.json').read_text())
            (site / 'extra.txt').write_text('not listed', encoding='utf-8')
            with self.assertRaisesRegex(ValueError, 'incomplete'):
                release.verify_assets(site)
            manifest['assets'][0]['path'] = '../outside.js'
            (site / 'asset-manifest.json').write_text(json.dumps(manifest))
            with self.assertRaisesRegex(ValueError, 'Invalid asset path'):
                release.verify_assets(site)

    def test_scaffold_refuses_overwrite(self):
        spec = importlib.util.spec_from_file_location('new_app', ROOT / 'tools/web/new-app.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        with tempfile.TemporaryDirectory() as temp:
            site = Path(temp) / 'app'
            module.create(site, 'cpp')
            (site / 'main.cpp').write_text('user work', encoding='utf-8')
            with self.assertRaises(FileExistsError):
                module.create(site, 'cpp')
            self.assertEqual((site / 'main.cpp').read_text(), 'user work')

if __name__ == '__main__':
    unittest.main()
