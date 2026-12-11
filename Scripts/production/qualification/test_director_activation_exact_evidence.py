"""Portable contracts for exact Director activation custody shared by real consumers."""
from pathlib import Path
import json
import re
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DirectorActivationExactEvidenceTests(unittest.TestCase):
    def test_writer_keeps_large_clock_and_seed_exact_beside_historical_numeric_summary(self):
        src = (SRC / "World/OGWorldDirectorService.cpp").read_text()
        writer = src.split("::ActivateDueContent(", 1)[1].split("::ReadCanonicalActivation(", 1)[0]
        self.assertIn('Evidence->SetStringField(TEXT("scheduled_tick_i64"),LexToString(Schedule.ScheduledStartWorldTick))', writer)
        self.assertIn('Evidence->SetStringField(TEXT("effective_tick_i64"),LexToString(EffectiveStartTick))', writer)
        self.assertIn('Evidence->SetStringField(TEXT("observed_tick_i64"),LexToString(ObservedWorldTick))', writer)
        self.assertIn('Evidence->SetStringField(TEXT("seed_i64"),LexToString(Schedule.ResolutionSeed))', writer)
        self.assertIn('Evidence->SetBoolField(TEXT("at_observation"),bActivateAtObservation)', writer)
        self.assertLess(writer.index("FJsonSerializer::Serialize(Evidence"), writer.index("Store.AppendWorldEvent("))

    def test_reader_validates_modern_evidence_and_does_not_infer_exact_legacy_payload_numbers(self):
        src = (SRC / "World/OGWorldDirectorService.cpp").read_text()
        reader = src.split("::ReadCanonicalActivation(", 1)[1].split("::NativeNavigationResolverKey(", 1)[0]
        self.assertIn('ActivationProof->HasField(TEXT("activation_evidence"))', reader)
        for marker in ('ReadDirectorReceiptInteger', 'Scheduled!=Schedule.ScheduledStartWorldTick',
                       'Effective!=Activation[0].WorldTick', "Observed<Scheduled", "Seed!=Schedule.ResolutionSeed",
                       "Effective!=(bAtObservation?Observed:Scheduled)"):
            self.assertIn(marker, reader)
        self.assertNotIn('TryGetNumberField(TEXT("seed")', reader)
        dispatch = (SRC / "World/OGGatheringDispatch.cpp").read_text().split("::Resolve(", 1)[1]
        self.assertLess(dispatch.index("ReadCanonicalActivation(Current,Tick,Activation,Error)"),
                        dispatch.index("ResolveDispatchWithAuthority("))

    def test_production_receipt_format_keeps_i64_evidence_separate_from_rounded_numbers(self):
        src = (SRC / "World/OGWorldDirectorService.cpp").read_text()
        writer = src.split("::ActivateDueContent(", 1)[1].split("::ReadCanonicalActivation(", 1)[0]
        fmt = re.search(r'Event.PayloadJson = FString::Printf\(\s*TEXT\(("(?:\\.|[^"\\])*")', writer)
        self.assertIsNotNone(fmt)
        template = json.loads(fmt[1]).replace("%lld", "%d")
        scheduled, observed, seed = 9007199254740993, 9007199254740997, -9223372036854775808
        exact = {"schema": "noworld.director.activation.v1", "scheduled_tick_i64": str(scheduled),
                 "effective_tick_i64": str(scheduled), "observed_tick_i64": str(observed),
                 "seed_i64": str(seed), "template_content_id": "", "at_observation": False}
        payload = json.loads(template % ("test:release", scheduled, observed, seed, "{}", json.dumps(exact)),
                             parse_int=float)
        self.assertNotEqual(payload["effective_start"], scheduled)
        self.assertNotEqual(payload["observed_tick"], observed)
        self.assertEqual(payload["activation_evidence"], exact)
