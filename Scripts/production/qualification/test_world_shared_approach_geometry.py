"""Portable shared authored World approach/physical launch geometry contract."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class SharedWorldApproachGeometry(unittest.TestCase):
    def test_ai_no_longer_substitutes_first_step_or_body_origin_for_each_delivery(self):
        ai = (SOURCE / "OGNativeTurnAgentComponent.cpp").read_text()
        probe = ai.split("if (WorldMode)", 1)[1]
        self.assertIn("Execution->ReadAuthoredTargetApproach(*Timing,*Target", probe)
        self.assertNotIn("Timing->Steps[0]", probe)
        self.assertNotIn("NativeWorldAIAim", probe)
        cpp = (SOURCE / "OGWorldAbilityExecutionComponent.cpp").read_text()
        aim = cpp.split("::ReadAuthoredTargetApproach(", 1)[1].split("::BeginNativeAction(", 1)[0]
        self.assertIn("for (const auto& Step:Spec.Steps)", aim)
        self.assertIn("Step.Delivery==EOGWorldAbilityDelivery::MeleeSweep", aim)
        self.assertIn("ResolveProjectileLaunchOrigin(Step,Origin,Error)", aim)
        self.assertIn("Step.VisibilityChannel", aim)
        self.assertIn("ResolveProjectileLaunchOrigin(Step,LaunchPosition,SocketError)", cpp)


if __name__ == "__main__":
    unittest.main()
