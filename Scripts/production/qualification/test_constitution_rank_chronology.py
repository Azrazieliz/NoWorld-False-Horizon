from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ConstitutionRankChronologyTests(unittest.TestCase):
    def test_scoped_constitution_uses_combat_rank_authoritys_observation_clock(self):
        cpp = (ROOT / "Characters/OGCharacterConstitution.cpp").read_text(encoding="utf-8")
        branch = cpp.split("case EOGConstitutionConditionKind::EffectiveRank:", 1)[1]
        branch = branch.split("case EOGConstitutionConditionKind::RouteNode:", 1)[0]
        self.assertIn("P.bHasRank && AsOfWorldTick.IsSet()", branch)
        self.assertLess(branch.index("FOGRankService::ValidateObservationTick(P.Rank"),
                        branch.index("P.EffectiveRank.RankId==C.Id"))
        rank = (ROOT / "Progression/OGRankService.cpp").read_text(encoding="utf-8")
        self.assertIn("WorldTick && !ValidateObservationTick(State,*WorldTick,OutError)", rank)
        self.assertIn("Tick<0 || State.UpdatedWorldTick<0 || State.UpdatedWorldTick>Tick", rank)
