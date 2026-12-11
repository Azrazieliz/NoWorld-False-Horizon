"""Portable checks of the common Dispatch writer and its authored World custody."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class DispatchAuthoredWriterCustodyTests(unittest.TestCase):
    def test_generic_writers_cannot_mint_or_settle_owned_authored_plans(self):
        src = (SOURCE / "Private/World/OGDispatchService.cpp").read_text()
        start = src.split("::StartDispatchWithAuthority(", 1)[1].split("::ResolveDispatch(", 1)[0]
        resolve = src.split("::ResolveDispatchWithAuthority(", 1)[1]
        self.assertLess(start.index("IsOwnedAuthoredDispatchPolicy(AbortPolicyJson)!=bAuthoredOwner"),
                        start.index("Store.UpsertDispatch("))
        self.assertLess(resolve.index("Store.TryReadDispatch("),
                        resolve.index("IsOwnedAuthoredDispatchPolicy(OutDispatch.AbortPolicyJson)!=bAuthoredOwner"))
        self.assertLess(resolve.index("IsOwnedAuthoredDispatchPolicy(OutDispatch.AbortPolicyJson)!=bAuthoredOwner"),
                        resolve.index("if (!Resolver("))
        header = (SOURCE / "Public/World/OGDispatchService.h").read_text()
        self.assertIn("friend class FOGGatheringDispatch", header.split("private:", 1)[1])

    def test_existing_world_writer_retains_root_consequences_and_deadline(self):
        src = (SOURCE / "Private/World/OGGatheringDispatch.cpp").read_text()
        start = src.split("::Start(", 1)[1].split("::AttachClock(", 1)[0]
        resolve = src.split("::Resolve(", 1)[1].split("::ReadOrders(", 1)[0]
        self.assertLess(start.index("StartDispatchWithAuthority("), start.index("Clock.CommitTransactionWithDueActions("))
        self.assertLess(resolve.index("ResolveDispatchWithAuthority("), resolve.index("FOGReportService(Store).CreateReport("))
        self.assertIn("const FName ResolverKey=FOGDispatchService::AuthoredResolverKey()", src)
