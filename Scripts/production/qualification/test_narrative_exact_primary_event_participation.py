from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeExactEventParticipationTests(unittest.TestCase):
    def test_exact_primary_role_controls_every_consumer(self):
        service = (SOURCE / "OGNarrativeService.cpp").read_text()
        for call in ("EventRoleMatches(Cause,*Rule", "EventRoleMatches(Event,Rule,EventSubject)",
                     "EventRoleMatches(E,O.Event,Subject)", "EventRoleMatches(Event,Objective.Event,Subject)"):
            self.assertIn(call, service)
        self.assertEqual(service.count("EventRoleMatches(Event,Rule,EventSubject)"), 2)
        self.assertIn("!Rule.bRequirePrimarySubject && Event.RelatedEntities.Contains(Subject)", service)

    def test_default_preserves_fingerprints_and_all_authored_paths_parse(self):
        catalog = (SOURCE / "OGNarrativeCatalog.cpp").read_text()
        fingerprint = (SOURCE / "OGNarrativeFingerprint.cpp").read_text()
        self.assertEqual(catalog.count('TEXT("require_primary_subject")'), 4)
        self.assertIn('if (Event.bRequirePrimarySubject) Part(S,TEXT("event_primary_subject.v1"));', fingerprint)
        self.assertEqual(fingerprint.count("EventPayload(S,"), 3)
