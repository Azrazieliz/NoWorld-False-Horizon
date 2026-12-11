"""Portable runner custody across native World clock and contact callbacks."""
from pathlib import Path
import unittest


class WorldStepRunnerContinuity(unittest.TestCase):
    def test_committed_impact_does_not_complete_a_replaced_local_cast_step(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        commit = cpp.split("bool UOGWorldAbilityExecutionComponent::CommitContacts", 1)[1]
        commit = commit.split("bool UOGWorldAbilityExecutionComponent::CommitProjectileContact", 1)[0]
        self.assertIn("ApplyOwnedWorldAbilityStep(*this,ExpectedCast,Step,Contacts,Error)", commit)
        self.assertIn("if (ActiveCast==ExpectedCast && BattleId==ExpectedBattle) Completed.Add(Step);", commit)

    def test_old_tick_abandons_geometry_after_ownership_changes(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        tick = cpp.split("void UOGWorldAbilityExecutionComponent::TickComponent", 1)[1]
        tick = tick.split("void UOGWorldAbilityExecutionComponent::CancelActiveCast", 1)[0]
        self.assertIn("const auto TickCast=ActiveCast,TickBattle=BattleId;", tick)
        self.assertIn("if (!OwnsTick()) return;", tick)
        self.assertIn("Index<Specification.Steps.Num() && OwnsTick()", tick)
        self.assertIn("const auto Step=Specification.Steps[Index]", tick)
        self.assertIn("InitializeAcceptedStep(this,TickCast,Index,Step,Direction,Error)", tick)
        self.assertIn("if (!OwnsTick()) { if (IsValid(Projectile)) Projectile->Destroy(); return; }", tick)


class WorldCastUnbindCustody(unittest.TestCase):
    def test_teardown_cannot_cancel_other_body_or_reentrant_action(self):
        path = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"
        runner = (path / "OGWorldAbilityExecutionComponent.cpp").read_text()
        cancel = runner.split("::CancelCastForBody(", 1)[1].split("::EndLocalCast(", 1)[0]
        self.assertIn("BattleId==Battle && Root.SourceUnitId==Unit && ActiveCast==ExpectedCast", cancel)
        self.assertIn("if (ActiveCast!=EndingCast || BattleId!=EndingBattle || Root.SourceUnitId!=EndingUnit) return;", cancel)
        end = runner.split("::EndLocalCast(", 1)[1].split("::EndPlay(", 1)[0]
        self.assertIn("EndCanonicalAuthoredActionIfOwned(EndingBattle,EndingCast)", end)
        self.assertLess(end.index("MoveTemp(Projectiles)"), end.index("Projectile->Destroy()"))
        binding = (path / "OGCanonicalCombatActorBindingComponent.cpp").read_text()
        unbind = binding.split("::UnbindVisual(", 1)[1].split("::IsBoundTo(", 1)[0]
        self.assertLess(unbind.index("BoundUnitId=FOGEntityId();"), unbind.index("CancelCastForBody("))
        self.assertNotIn("->CancelActiveCast();", unbind)
        action = (path / "OGWorldActionRuntime.cpp").read_text()
        self.assertIn("CanonicalBattleId==Battle && CanonicalCastId==Cast", action)


class WorldOwnedGeometryAuthority(unittest.TestCase):
    def test_reserved_body_cannot_supply_stale_owned_geometry_to_contacts(self):
        path = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"
        runner = (path / "OGWorldAbilityExecutionComponent.cpp").read_text()
        contact = runner.split("::IsAcceptedBodyCurrent(", 1)[1].split("::ClearSourceMotionTracking(", 1)[0]
        self.assertIn("Binding->IsCurrentPhysicalBodyFor(BattleId,Root.SourceUnitId)", contact)
        start = runner.split("::OwnsPendingStart(", 1)[1].split("::OwnsAcceptedImpact(", 1)[0]
        self.assertIn("Binding->IsCurrentPhysicalBodyFor(PendingStart->Battle,Action.SourceUnitId)", start)
        binding = (path / "OGCanonicalCombatActorBindingComponent.cpp").read_text()
        proof, lookup = binding.split("::IsCurrentPhysicalBodyFor(", 1)[1].split("::FindActualWorldActor(", 1)
        for token in ('Kind!=TEXT("character_manifestation")', "Copy.ActiveVersionId!=BoundVersion",
                      "Copy.OwningRulerId!=BoundOwningRuler", "Copy.AcquisitionWorldTick>Tick",
                      "Store->IsWriteTransactionActive()", "OwnedBody->MatchesOwnedCombatBody"):
            self.assertIn(token, proof)
        self.assertLess(proof.index("ValidateCurrentVersionAt(*Store,Copy,Tick,Error)"),
                        proof.index("Store->IsWriteTransactionActive()"))
        self.assertIn("Binding->IsCurrentPhysicalBodyFor(BattleId,UnitId)", lookup)
        self.assertIn("Reservation->IsBoundTo(State.BattleId,UnitId)", binding)


if __name__ == "__main__":
    unittest.main()
