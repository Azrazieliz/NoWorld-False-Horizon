"""Portable production ownership checks for generic strategic Dispatch commands."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGFoundationStrategicRuntime.cpp"


class DispatchGenericStrategyOwnerTests(unittest.TestCase):
    def test_generic_strategy_cannot_mint_or_settle_production_work(self):
        execution = SOURCE.read_text().split("Result.bChanged = true;", 1)[1]
        start, post = execution.split("case EOGFoundationStrategicAction::StartDispatch:", 1)[1].split(
            "case EOGFoundationStrategicAction::ResolveDispatch:", 1)
        resolve = post.split("case EOGFoundationStrategicAction::DisplaceClaim:", 1)[0]
        self.assertLess(start.index("if (!Context.bDiagnostic)"), start.index(".StartDispatch("))
        self.assertLess(resolve.index("if (!Context.bDiagnostic)"), resolve.index("CheckOwnedDispatch("))
        self.assertLess(resolve.index("if (!Context.bDiagnostic)"), resolve.index(".ResolveDispatchWithPolicy("))

    def test_headless_due_never_uses_diagnostic_flat_resolver_for_production(self):
        source = SOURCE.read_text()
        due = source.split("bool FOGFoundationStrategicRuntime::ResolveDueAction(", 1)[1]
        dispatch = due.split('else if (Kind == TEXT("dispatch"))', 1)[1]
        self.assertLess(dispatch.index("if (!Context.bDiagnostic)"), dispatch.index("DiagnosticDispatchResolver("))
        self.assertIn("Production Dispatch scheduling requires registration of its authored mission resolver.", source)


if __name__ == "__main__":
    unittest.main()
