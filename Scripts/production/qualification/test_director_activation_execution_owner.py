"""Portable custody checks for actual Director activation paths."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DirectorActivationExecutionOwnerTests(unittest.TestCase):
    def test_generic_activation_cannot_release_an_authored_resolver_action(self):
        cpp = (SRC / "World/OGWorldDirectorService.cpp").read_text()
        public, private = cpp.split("bool FOGWorldDirectorService::ActivateDueContentWithAuthority(", 1)
        self.assertIn("bActivateAtObservation, NAME_None, false", public)
        self.assertLess(private.index("!AuthorityResolver.IsNone() && !Store.IsWriteTransactionActive()"),
                        private.index("Store.BeginTransaction("))
        self.assertLess(private.index("Resolver != AuthorityResolver"), private.index('FName(TEXT("released"))'))
        self.assertIn("bPhysicalOwner != (Resolver == NativeNavigationResolverKey())", private)

    def test_real_clock_and_native_body_provide_distinct_owning_routes(self):
        cpp = (SRC / "Runtime/OGCanonicalClockRuntime.cpp").read_text()
        self.assertLess(cpp.index("EvaluateOfflineCatchupGovernor("),
                        cpp.index("Director.ActivateDueContentWithAuthority("))
        self.assertIn("Entry.Action.bDeferredUntilActive, Entry.Action.ResolverKey, false", cpp)
        native = (SRC / "Runtime/OGFoundationWorldSimulationRuntime.cpp").read_text()
        activate = native.split("::ActivateDue(", 1)[1].split("::Checkpoint(", 1)[0]
        self.assertLess(activate.index("CheckTransactionalMovementAuthority("),
                        activate.index("ActivateDueContentWithAuthority("))
        self.assertIn("false, ResolverKey(), true", activate)


if __name__ == "__main__":
    unittest.main()
