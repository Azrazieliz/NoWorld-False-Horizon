"""Synthetic byte-binding tests, not native registry or Android qualification."""
import copy
import unittest
from cooked_registry_contract import registry_logical_path, validate_registry_binding


class RegistryBindingTests(unittest.TestCase):
    def setUp(self):
        self.base = 'a' * 64
        self.registry = 'b' * 64
        self.relative = 'NoWorld/Packages/Character/Cook.assetregistry.bin'
        self.logical = '/Game/' + self.relative
        self.native = {'cooked_registry': {'path': self.relative, 'sha256': self.registry,
                                           'base_sha256': self.base}}
        self.inventory = ['/Game/NoWorld/Packages/Character/Body.uasset', self.logical]
        self.receipt = [{'file': self.inventory[0], 'sha256': 'c' * 64, 'size': 100},
                        {'file': self.logical, 'sha256': self.registry, 'size': 123}]

    def check(self):
        return validate_registry_binding(self.native, self.inventory, self.base, self.registry, 123, self.receipt)

    def test_exact_binding(self):
        self.assertEqual(self.check(), self.logical)

    def test_reject_unsafe_paths(self):
        for path in ('../Cook.assetregistry.bin', '/NoWorld/Packages/Cook.assetregistry.bin',
                     'NoWorld/Packages/../Cook.assetregistry.bin', 'NoWorld/Packages/Cook.bin',
                     'NoWorld/Packages/X\\Cook.assetregistry.bin'):
            with self.subTest(path=path), self.assertRaises(ValueError):
                registry_logical_path(path)

    def test_missing_manifest_evidence(self):
        self.native.clear()
        with self.assertRaisesRegex(ValueError, 'missing cooked_registry'):
            self.check()

    def test_mismatched_base_or_registry(self):
        for field in ('base_sha256', 'sha256'):
            with self.subTest(field=field):
                old = self.native['cooked_registry'][field]
                self.native['cooked_registry'][field] = 'd' * 64
                with self.assertRaisesRegex(ValueError, 'mismatch'):
                    self.check()
                self.native['cooked_registry'][field] = old

    def test_index_must_name_exact_registry(self):
        self.inventory[-1] = self.logical.lower()
        with self.assertRaisesRegex(ValueError, 'exact cooked registry'):
            self.check()

    def test_duplicate_registry_rejected(self):
        self.inventory.append('/Game/NoWorld/Packages/Character/Other.assetregistry.bin')
        with self.assertRaisesRegex(ValueError, 'sole registry'):
            self.check()

    def test_input_receipt_covers_inventory(self):
        self.receipt.append(copy.deepcopy(self.receipt[0]))
        with self.assertRaisesRegex(ValueError, 'exact inventory'):
            self.check()

    def test_exact_input_receipt_is_bound_to_actual_pak_report(self):
        from cooked_registry_contract import validate_pak_input_binding
        receipt_sha='e'*64
        report={'cooked_input_receipt_sha256':receipt_sha}
        validate_pak_input_binding(report,receipt_sha)
        with self.assertRaisesRegex(ValueError,'Pak verification'):
            validate_pak_input_binding(report,'f'*64)

    def test_non_registry_input_still_needs_exact_positive_bytes_evidence(self):
        self.receipt[0]['sha256']='unmeasured'
        with self.assertRaisesRegex(ValueError,'cooked input byte evidence'):
            self.check()
    def test_input_receipt_binds_registry_bytes(self):
        self.receipt[-1]['sha256'] = 'e' * 64
        with self.assertRaisesRegex(ValueError, 'differs from Pak input'):
            self.check()

    def test_input_receipt_binds_registry_size(self):
        self.receipt[-1]['size'] = 122
        with self.assertRaisesRegex(ValueError, 'differs from Pak input'):
            self.check()


if __name__ == '__main__':
    unittest.main()
