"""Independent failure fixtures for the permanent source-only prebuild checks."""
import copy
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from run_prebuild_validation import verify_kit
from unreal_module_preflight import scan, required_names, strict_json
from validate_requirement_source_register import validate


class SourcePrebuildTests(unittest.TestCase):
    def test_literal_registration_and_case_sensitive_include(self):
        source = {'Public/World/Thing.h': 'struct FThing {};',
                  'Private/Test.cpp': '#include "world/Thing.h"\n'
                  'IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTest, "OfflineGame.Test", Flags)\n'
                  '// IMPLEMENT_SIMPLE_AUTOMATION_TEST(Fake, "OfflineGame.Fake", Flags)'}
        errors, observed = scan(source, ['OfflineGame.Test', 'OfflineGame.Fake'])
        self.assertEqual(len(errors), 2)
        self.assertIn('include case', errors[0])
        self.assertIn('OfflineGame.Fake', errors[1])
        self.assertEqual(set(observed), {'OfflineGame.Test'})
        source['Private/Test.cpp'] = source['Private/Test.cpp'].replace('world/Thing', 'World/Thing')
        self.assertEqual(scan(source, ['OfflineGame.Test'])[0], [])

    def test_live_manifestation_admission_not_active_only(self):
        old = 'return Copy.LifecycleState != TEXT("active");'
        old_reversed = 'return FName(TEXT("active")) == Copy->LifecycleState;'
        for source in (old, old_reversed):
            errors, _ = scan({'Private/World/Admission.cpp': source}, [])
            self.assertEqual(len(errors), 1)
            self.assertIn('active-only Manifestation', errors[0])
        errors, _ = scan({'Private/World/Admission.cpp':
                          'return Copy.IsLiveLifecycle(); // ' + old,
                          'Private/Tests/Fixture.cpp': old}, [])
        self.assertEqual(errors, [])

    def test_duplicate_test_registration_is_error(self):
        text = 'IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTest, "OfflineGame.Test", Flags)'
        errors, _ = scan({'Private/A.cpp': text, 'Private/B.cpp': text}, ['OfflineGame.Test'])
        self.assertEqual(len(errors), 1)
        self.assertIn('duplicate literal', errors[0])

    def test_required_names_are_read_without_executing_script(self):
        self.assertEqual(required_names('raise Exception("do not execute")\nNAMES=["A"]'), ['A'])
        with self.assertRaises(ValueError):
            required_names('NAMES=["A","A"]')

    def test_duplicate_json_keys(self):
        with self.assertRaises(ValueError):
            strict_json('{"Module":1,"Module":2}')

    def test_kit_corruption_and_escape(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'fixture').write_bytes(b'correct')
            digest = hashlib.sha256(b'correct').hexdigest()
            manifest = root / 'SHA256SUMS.txt'
            manifest.write_text(digest + '  fixture\n')
            self.assertEqual(verify_kit(root), 1)
            (root / 'fixture').write_bytes(b'wrong')
            with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
                verify_kit(root)
            manifest.write_text(digest + '  ../fixture\n')
            with self.assertRaisesRegex(ValueError, 'invalid or duplicate'):
                verify_kit(root)

    def test_authority_blob_and_complete_line_inventory(self):
        tree = {'spec.md': 'a' * 40, 'detail.md': 'b' * 40, 'impl.cpp': 'c' * 40}
        data = {'schema': 'NOWORLD_REQUIREMENT_SOURCE_REGISTER_V2',
                'source_domains': {'A': {}},
                'documents': [{'path': 'spec.md', 'git_blob': tree['spec.md'], 'line_count': 3,
                               'sections': [{'id': 'first', 'source_range': [1, 3], 'domains': ['A'],
                                             'source_review': 'CURRENT_CLAUSE_SEMANTIC_REVIEW_REQUIRED',
                                             'blocks': [[1, 1], [3, 3]]}]}],
                'additional_detailed_source_references': [{'path': 'detail.md', 'git_blob': tree['detail.md']}],
                'counts': {'documents': 1, 'source_lines': 3, 'sections': 1, 'nonblank_blocks': 2,
                           'source_domains': 1, 'additional_references': 1}}
        read = lambda p: 'first\n\nlast\n'
        errors, _, states = validate(data, tree, read)
        self.assertEqual(errors, [])
        self.assertEqual(states['CURRENT_CLAUSE_SEMANTIC_REVIEW_REQUIRED'], 1)
        bad = copy.deepcopy(data)
        bad['documents'][0]['sections'][0]['blocks'] = [[1, 1]]
        errors, _, _ = validate(bad, {**tree, 'spec.md': 'd' * 40}, read)
        self.assertTrue(any('authority blob changed' in e for e in errors))
        self.assertTrue(any('nonblank block inventory differs' in e for e in errors))


if __name__ == '__main__':
    unittest.main()
