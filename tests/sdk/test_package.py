import importlib.util
import json
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('package', Path(__file__).resolve().parents[2] / 'tools/sdk/package.py')
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)

class CandidateIntegrity(unittest.TestCase):
    def test_release_inputs(self):
        snapshot = package.build_inputs()
        for name in ('global.json', 'bindings/types/csharp.json', 'src/macos_text.mm',
                     'tools/development/fluent-icons/icons.inc', 'tools/development/fluent-icons/LICENSE',
                     'build/Sunfleck.Components.targets', 'tests/sdk/consumer/command-bar.fleck',
                     'docs/sdk-migration.md', 'resources/standard/templates/Action.fleck'):
            with self.subTest(name=name):
                self.assertEqual(snapshot[name], package.sha((package.ROOT / name).read_bytes()))
        self.assertTrue(any(name.startswith('resources/standard/dictionaries/') for name in snapshot))

    def test_archive_matches_validated_sources(self):
        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            source, sdk, evidence = temp / 'source', temp / 'sdk', temp / 'evidence'
            evidence.mkdir()
            decimal_license = 'share/sunfleck/licenses/Boost.Decimal-LICENSE'
            icon_license = 'share/sunfleck/licenses/Microsoft-Fluent-System-Icons-LICENSE'
            for path, data in ((source / 'resources/standard/templates/Action.fleck', '<ControlTemplate/>'),
                               (source / 'tools/development/fluent-icons/LICENSE', 'Microsoft license'),
                               (sdk / icon_license, 'Microsoft license'),
                               (sdk / decimal_license, 'Boost Software License'),
                               (source / 'global.json', '{}'), (source / 'tools/obj/generated.cs', 'generated'),
                               (sdk / 'share/sunfleck/LICENSE', 'MIT License'),
                               (sdk / 'lib/cmake/Sunfleck/SunfleckConfigVersion.cmake', 'set(PACKAGE_VERSION "1.3.3")')):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(data, encoding='utf-8')
            with patch.object(package, 'ROOT', source):
                snapshot = package.build_inputs()
                self.assertEqual(set(snapshot), {'global.json', 'resources/standard/templates/Action.fleck',
                                                 'tools/development/fluent-icons/LICENSE'})
                package.write(evidence / 'result.json', dict(status='passed', sdk=str(sdk),
                              files=package.inventory(sdk), buildInputs=snapshot))
                package.write(evidence / 'pe-dependencies.json', {})
                (evidence / 'consumers.xml').write_text('<testsuite/>')
                output = package.create(evidence, temp / 'candidate')
                self.assertEqual(package.verify(output)['sourceFiles'], snapshot)
                package.verify_zip(output / 'source.zip', snapshot)
                sbom = json.loads((output / 'sbom.spdx.json').read_text(encoding='utf-8'))
                self.assertTrue(any(p['name'] == '@fluentui/svg-icons' and p['licenseDeclared'] == 'MIT'
                                    for p in sbom['packages']))
                self.assertTrue(any(p['name'] == 'Boost.Decimal' and p['licenseDeclared'] == 'BSL-1.0'
                                    for p in sbom['packages']))
                (sdk / decimal_license).unlink()
                package.write(evidence / 'result.json', dict(status='passed', sdk=str(sdk),
                              files=package.inventory(sdk), buildInputs=snapshot))
                with self.assertRaisesRegex(ValueError, 'Boost.Decimal license'):
                    package.create(evidence, temp / 'missing-decimal-license')
                (sdk / decimal_license).write_text('Boost Software License')
                (sdk / icon_license).unlink()
                package.write(evidence / 'result.json', dict(status='passed', sdk=str(sdk),
                              files=package.inventory(sdk), buildInputs=snapshot))
                with self.assertRaisesRegex(ValueError, 'Microsoft Fluent System Icons license'):
                    package.create(evidence, temp / 'missing-license')
                (source / 'resources/standard/templates/Action.fleck').write_text('changed')
                with self.assertRaisesRegex(ValueError, 'Build sources changed'):
                    package.create(evidence, temp / 'changed')

    def test_content_and_inventory(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'sdk'; source.mkdir()
            (source / 'a').write_text('verified')
            archive = root / 'sdk.zip'
            expected = package.archive_tree(source, archive)
            with zipfile.ZipFile(archive, 'w') as output: output.writestr('a', 'changed')
            with self.assertRaisesRegex(ValueError, 'hash mismatch'): package.verify_zip(archive, expected)
            with zipfile.ZipFile(archive, 'w') as output: output.writestr('extra', 'verified')
            with self.assertRaisesRegex(ValueError, 'inventory mismatch'): package.verify_zip(archive, expected)

    def test_unsafe_paths(self):
        for name in ('../escape', '/absolute', 'C:/escape', 'a\\b'):
            with self.subTest(name=name), self.assertRaises(ValueError): package.safe_name(name)

    def test_duplicate_members(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'duplicate.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('a', 'one')
                archive.writestr('a', 'two')
            with self.assertRaisesRegex(ValueError, 'inventory mismatch'): package.verify_zip(path, {'a': package.sha(b'two')})

if __name__ == '__main__': unittest.main()
