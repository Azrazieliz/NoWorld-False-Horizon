from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class EarnedCombatStatsChronologyTests(unittest.TestCase):
    def test_scoped_live_stats_never_use_future_earned_or_rank_record(self):
        cpp = (SOURCE / "Progression/OGCharacterDevelopmentService.cpp").read_text()
        read, apply = cpp.split("::ReadEarnedStats(", 1)[1].split("::ApplyEarnedStats(", 1)
        self.assertLess(read.index("R.UpdatedWorldTick>AsOfWorldTick.GetValue()"), read.index("ReadGrants("))
        self.assertIn("ReadEarnedStats(ManifestationId,Grants,Error,AsOfWorldTick)", apply)
        self.assertIn("ApplyEarnedStats(Unit.UnitEntityId, Developed, Error, AsOfWorldTick)", apply)
        self.assertLess(apply.index("ValidateObservationTick(Rank,"), apply.index("Unit.Stats = Developed"))
        for path, marker in [
            ("Runtime/OGGameCoreSubsystem.cpp", "ProjectCombatUnit(Unit, OutError, TOptional<int64>(AdmissionWorldTick))"),
            ("Combat/OGCanonicalCombatOperations.cpp", "ProjectCombatUnit(Unit,Error,TOptional<int64>(Tick))"),
            ("Combat/OGWorldActionRuntime.cpp", "Unit, Error, TOptional<int64>(Core->GetCanonicalWorldTick()))"),
            ("Runtime/OGGameCoreRulerTurnCommands.cpp", "ProjectCombatUnit(Out, Error, TOptional<int64>(GetCanonicalWorldTick()))"),
        ]:
            self.assertIn(marker, (SOURCE / path).read_text(), path)
