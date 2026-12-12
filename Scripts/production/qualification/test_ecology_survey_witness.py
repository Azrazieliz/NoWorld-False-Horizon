"""Portable wiring guard for the native physical-source survey proof."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/World/OGEcologySourceState.cpp"


class EcologySurveyWitnessSourceTests(unittest.TestCase):
    def test_survey_knowledge_checks_committed_event_not_just_fact_id(self):
        reader = SOURCE.read_text(encoding="utf-8").split(
            "bool FOGEcologySourceState::IsKnownTo(", 1
        )[1].split("bool FOGEcologySourceState::Survey(", 1)[0]
        for field in (
            "Store.TryReadWorldEvent(Fact.SourceEventId",
            "Receipt.EventType == SurveyFact",
            "Receipt.PrimaryEntity == Ruler",
            "Receipt.RelatedEntities.Contains(Id)",
            "Receipt.RelatedEntities.Contains(Location)",
            "Receipt.RelatedEntities.Contains(Fact.SourceEntityId)",
            "Receipt.WorldTick == Fact.EvidenceWorldTick",
            "Decode(Receipt.PayloadJson, ReceiptValue)",
        ):
            self.assertIn(field, reader)

    def test_survey_writer_proves_actual_actor_and_live_site_before_knowledge(self):
        writer = SOURCE.read_text().split("bool FOGEcologySourceState::WriteObservedSurvey(", 1)[1]
        for rule in ('OwnerKind!=TEXT("ruler") && OwnerKind!=TEXT("npc") && OwnerKind!=TEXT("character_manifestation")',
                     'CanCommandIndividual(Ruler,Observer,Tick,NAME_None,Commandable,Error)', 'if (!Commandable)',
                     '!Place.bPhysicallyAccessible', 'Place.LatestGeometryWorldTick > Tick'):
            self.assertLess(writer.index(rule), writer.index("Store.AppendWorldEvent("))
        live = SOURCE.with_name("OGEcologyHarvest.cpp").read_text().split("::ResolveWorldAuthority(", 1)[1]
        self.assertIn("CanCommandIndividual(Ruler,ControlledUnit,Core->GetCanonicalWorldTick(),NAME_None,Commandable,Error)",
                      live.split("::CanHarvest(", 1)[0])



if __name__ == "__main__":
    unittest.main()
