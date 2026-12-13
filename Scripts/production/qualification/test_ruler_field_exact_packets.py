"""Portable field-command packet authority contract."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGRulerTurnCommand.cpp"


class RulerFieldExactPackets(unittest.TestCase):
    def test_existing_authored_packet_values_reach_damage_math(self):
        field = SOURCE.read_text().split("bool FOGTurnBattle::ApplyRulerFieldAttack", 1)[1]
        self.assertIn("Packet.ResolveDefenseReference(Attacker)", field)
        self.assertIn("Request.NegativeDefenseBase = Packet.NegativeDefenseBase", field)
        self.assertIn("Packet.RankDamageBypassSourceReference.IsEmpty() &&", field)

    def test_unimplemented_special_scaling_is_not_silently_applied_as_atk(self):
        validation, _ = SOURCE.read_text().split("bool FOGTurnBattle::ApplyRulerFieldAttack", 1)
        self.assertIn("Packet.DamageConversionSourceEffectId.IsEmpty()", validation)
        for stat in ("Attack", "Defense", "MaxHp"):
            self.assertIn(f"Scale.Stat!=EOGNativeScaleStat::{stat}", validation)

    def test_recipient_scaling_uses_shared_live_projection_per_repeat(self):
        field = SOURCE.read_text().split("bool FOGTurnBattle::ApplyRulerFieldAttack", 1)[1]
        shared = SOURCE.with_name("OGTurnBattleNativeAbilities.cpp").read_text()
        self.assertIn("Scale.Stat!=EOGNativeScaleStat::TargetAttack", SOURCE.read_text())
        self.assertIn("Scale.Stat!=EOGNativeScaleStat::TargetMissingNominalHp", SOURCE.read_text())
        self.assertLess(field.index("for (int32 Repeat"), field.index("ResolveNativePacketMagnitude"))
        self.assertIn("ResolveNativePacketMagnitude(Packet,Attacker,nullptr,*Target", field)
        self.assertIn("ResolveNativePacketMagnitude(Packet,Attacker,&Source,*Target", shared)
        self.assertIn("WideBonuses.DamageTakenProjectionDeltaBps", field)

    def test_exact_recipient_stacks_are_admitted_and_pinned(self):
        field = SOURCE.read_text()
        self.assertIn("Scale.Stat!=EOGNativeScaleStat::TargetExactEffectStacks", field)
        self.assertIn('Ref.System=TEXT("effect"); Ref.Id=Scale.EffectStackTypeId', field)
        self.assertIn("Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id))", field)
        runtime = SOURCE.parents[1] / "Runtime"
        opening = (runtime / "OGGameCoreSubsystem.cpp").read_text()
        self.assertIn("!Battle.RegisterNativeEffect(EffectSources.FindChecked(Id)->Specification,Error)", opening)
        ruler_admission = opening.split("Command->CollectRecipientStackEffects(Effects)", 1)[1]
        self.assertLess(ruler_admission.index("EffectIds.AddUnique(Ref.Id)"),
                        ruler_admission.index("!AdmitSharedNativeReferences(*Candidate,MoveTemp(EffectIds),{},OutError)"))
        pins = (runtime / "OGGameCoreEncounterDefinitions.cpp").read_text()
        self.assertIn("Battle.NativeEffectDefinitions.Contains(Ref.Id)", pins)


if __name__ == "__main__":
    unittest.main()
