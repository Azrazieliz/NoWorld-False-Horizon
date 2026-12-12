"""Static call-path qualification of native mount and UObject publication fences."""
from pathlib import Path
import unittest

SOURCE=Path(__file__).resolve().parents[3]/"Source/OfflineGame/Private/Runtime"

class NativeMountAssetPublicationTests(unittest.TestCase):
    def test_external_production_mount_requires_witnesses_before_activation(self):
        src=(SOURCE/"OGOptionalPackageHost.cpp").read_text()
        verify=src.split("::ResolveAndVerify(",1)[1].split("static bool HaveConflictingClaims",1)[0]
        self.assertIn("RequiresProductionMountEvidence()",verify)
        for name in ("DidMount","DidUnmount","StillPhysicallyMounted","ConfirmsPhysicalMountAbsent","AdmitContent","WithdrawContent"):
            self.assertIn("!Callbacks."+name,verify)
        acquire=src.split("::AcquireInternal(",1)[1].split("::AcquirePublishedConsumer(",1)[0]
        self.assertLess(acquire.index("Existing->LeaseCount==MAX_int32"),acquire.index("MountContainer("))
        self.assertLess(acquire.index("The engine did not retain the exact newly mounted package"),acquire.index("Callbacks.AdmitContent(Record"))
        self.assertLess(acquire.index("Callbacks.AdmitContent(Record"),acquire.index("Package activation lost its admitted native dependency closure"))
        self.assertLess(acquire.index("Package activation lost its admitted native dependency closure"),acquire.index("Store.BeginTransaction(Error)"))

    def test_asset_loading_rechecks_residency_before_publication(self):
        src=(SOURCE/"OGOptionalAssetRuntime.cpp").read_text()
        load=src.split("::ActivateAndLoad(",1)[1].split("::ValidateResident(",1)[0]
        self.assertLess(load.index("Ref.AssetPath.TryLoad()"),load.index("TStrongObjectPtr<UObject> Retained"))
        self.assertLess(load.index("const bool bStillAdmitted"),load.index("ResidentAssets.Add("))
        self.assertLess(load.index("!bStillAdmitted || bAbortAcquisition"),load.index("Asset=Candidate"))
        self.assertIn("ReleaseContainerOrRetain(ContainerLease)",load.split("!bStillAdmitted || bAbortAcquisition",1)[1])
        release=src.split("::ReleaseAll()",1)[1]
        self.assertIn("if (bAcquiringAsset) bAbortAcquisition=true",release)

    def test_cached_asset_requires_same_lease_after_callback(self):
        src=(SOURCE/"OGOptionalAssetRuntime.cpp").read_text()
        body=src.split("::ValidateResident(",1)[1].split("::Release(",1)[0]
        self.assertLess(body.index("const FGuid Witness=Match->ContainerLease"),body.index("ValidateAssetAccess(Match->ContainerLease"))
        self.assertLess(body.index("ValidateAssetAccess(Match->ContainerLease"),body.index("CurrentLeases->ContainsByPredicate"))
        self.assertIn("Lease.ContainerLease==Witness",body)
        self.assertIn("return IsAvailable(Ref.PackageId,Reason)",body)
