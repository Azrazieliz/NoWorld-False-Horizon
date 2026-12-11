"""Portable call-path fixture; does not execute the Unreal package provider."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / 'Source/OfflineGame/Private'


class PlayableClassEmbeddedOwnership(unittest.TestCase):
    def test_existing_base_owner_guard_precedes_each_native_load(self):
        for file, load, guard in (
            ('Runtime/OGGate12RulerSessionSubsystem.cpp', 'PawnClass = ApprovedClass.LoadSynchronous()',
             'Lease=FOGDefinitionConsumerLease::ForBase(Core->GetOptionalPackageHost(),ClassPath,OutError)'),
            ('UI/OGGate12CharacterPreviewStage.cpp', 'PreviewClass=PreviewSource.',
             '!Lease && !FOGDefinitionConsumerLease::ForBase(Core?Core->GetOptionalPackageHost():nullptr,'),
            ('World/OGStartingRegionPresentation.cpp', 'Class=Installed->',
             '!ClassLease && !FOGDefinitionConsumerLease::ForBase(Host,ClassPath,OutError)'),
        ):
            with self.subTest(file=file):
                source = (ROOT / file).read_text()
                load_pos = source.index(load)
                guard_pos = source.rfind(guard, 0, load_pos)
                self.assertGreaterEqual(guard_pos, 0)
                self.assertLess(load_pos - guard_pos, 500)
                self.assertIn('return false;', source[guard_pos:load_pos])


if __name__ == '__main__':
    unittest.main()
