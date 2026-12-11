"""Portable contracts for authoritative terminal replay of authored Dispatch."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGGatheringDispatch.cpp"


class DispatchTerminalReplayTests(unittest.TestCase):
    def test_terminal_row_alone_cannot_discard_the_authored_deadline(self):
        src = SOURCE.read_text()
        resolve = src.split("::Resolve(", 1)[1]
        replay = resolve.split("if (Order.Status!=EOGDispatchStatus::Active)", 1)[1].split("FOGDispatchRecord Settled", 1)[0]
        self.assertLess(replay.index("Store.TryReadWorldEvent(Current.ScheduleId"), replay.index("Outcome=Order.ResultJson"))
        for proof in ("Receipt.EventType!=Expected", "Receipt.PrimaryEntity!=Order.OwnerEntityId",
                      "Receipt.WorldTick<Activation[0].WorldTick", "Receipt.WorldTick>Tick", "Receipt.PayloadJson!=Order.ResultJson",
                      "Receipt.RelatedEntities.Contains(Id)", "Receipt.RelatedEntities.Contains(Participant)"):
            self.assertIn(proof, replay)

    def test_deadline_label_is_owned_by_the_actual_authored_dispatch(self):
        src = SOURCE.read_text()
        start = src.split("::Start(", 1)[1].split("::AttachClock(", 1)[0]
        resolve = src.split("::Resolve(", 1)[1]
        self.assertIn('Provenance->SetStringField(TEXT("resolver_key"),ResolverKey.ToString())', start)
        self.assertIn('Provenance->SetStringField(TEXT("owner_id"),Fresh.RulerId.ToString())', start)
        for proof in ('Provenance->HasField(TEXT("resolver_key"))', "FName(*RecordedResolver)!=ResolverKey",
                      'Provenance->HasField(TEXT("owner_id"))', "RecordedOwner!=Order.OwnerEntityId"):
            self.assertIn(proof, resolve)
