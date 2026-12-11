"""Portable call-path evidence for ongoing source motion authorization."""
from pathlib import Path
import unittest

SOURCE=Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class RunningMotionNativeLeaseWitness(unittest.TestCase):
    def test_running_playback_checks_native_residency_before_posing_moving_or_contact(self):
        cpp=(SOURCE/"Animation/OGSharedMotionControllerComponent.cpp").read_text()
        body=cpp.split("::TickComponent(",1)[1].split("::EndPlay(",1)[0]
        check=body.index("Lease->ValidateResidency(ResidencyError)")
        for effect in ("UpdateReferencePose()", "ApplyAuthoredRootMotion(", "OnAuthoredContact.Broadcast(", "OnNativeMotionFinished.Broadcast("):
            self.assertLess(check,body.index(effect))
        self.assertIn("StopAction();",body[check:body.index("UpdateReferencePose()")])

    def test_motion_lease_reuses_physical_host_witness_without_copying_package_records(self):
        definitions=(SOURCE/"Content/OGDefinitionLibrary.cpp").read_text()
        resident=definitions.split("::ValidateResidency(",1)[1].split("::ValidateAsset(",1)[0]
        self.assertIn("Host->ValidateLeaseResidency(Lease,Error)",resident)
        self.assertIn("!Owner.IsValid() && !Lease.IsValid()",resident)
        host=(SOURCE/"Runtime/OGOptionalPackageHost.cpp").read_text()
        shared=host.split("::ValidateLeaseResidency(",1)[1].split("::DescribeLease(",1)[0]
        self.assertIn("ReadLiveLeaseClosure(Lease,Closure,Error)",shared)
        self.assertNotIn("FOGContentPackageRecord",shared)


if __name__=="__main__":
    unittest.main()
