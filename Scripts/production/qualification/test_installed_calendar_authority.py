"""Portable source contract for exact installed Time Domain calendar selection."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class InstalledCalendarAuthorityTests(unittest.TestCase):
    def test_domain_projects_first_then_selects_exact_admitted_calendar(self):
        src = (ROOT / "Private/World/OGWorldTimeService.cpp").read_text()
        body = src.split("bool FOGWorldTimeService::HasCalendarDuration(", 1)[1]
        self.assertIn("Reopened.Last().CalendarId!=CalendarId", body)
        self.assertIn("if (Resolver) return Resolver(Query, bOutElapsed, OutError)", body)
        self.assertIn("Library->Resolve(UOGFixedDayCalendarDefinition::SystemId(), Query.CalendarId)", body)
        self.assertIn("Definition->DefinitionId != Query.CalendarId", body)
        self.assertIn("Definition->LocalTicksPerDay, Definition->DaysPerMonth", body)
        self.assertLess(body.index("if (Resolver)"), body.index("Library->Resolve("))

    def test_no_default_days_or_inferred_gacha_domain(self):
        definition = (ROOT / "Public/World/OGFixedDayCalendarDefinition.h").read_text()
        self.assertIn("LocalTicksPerDay = 0", definition)
        self.assertIn("DaysPerMonth = 0", definition)
        self.assertIn("OriginalSourceReference", definition)
        src = (ROOT / "Private/Gacha/OGRulerGachaAccessService.cpp").read_text()
        body = src.split("bool FOGRulerGachaAccessService::RefreshGachaQualification(", 1)[1]
        self.assertIn("if (!QualificationTimeDomainId.IsValid())", body)
        self.assertNotIn("!CalendarResolver", body)
        self.assertIn("QualificationTimeDomainId,", body)


if __name__ == "__main__":
    unittest.main()
