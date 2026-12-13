"""Portable shared packet source contract for explicit effect-gated damage conversion."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeDamageTypeConversion(unittest.TestCase):
    def test_exact_status_selects_original_or_explicitly_authored_damage_type(self):
        def read(path):
            return (SOURCE / "Private" / path).read_text()
        definition = read("Combat/OGNativeCombatAbility.cpp")
        self.assertIn("DamageConversionSourceEffectId==V.DamageConversionSourceEffectId", definition)
        self.assertIn("ConvertedDamageType==V.ConvertedDamageType", definition)
        self.assertIn("Packet.ConvertedDamageType==Packet.DamageType", definition)
        self.assertIn("bConvertsDamage && Packet.ConvertedDamageType==EOGBaseDamageType::Physical", definition)
        native = read("Combat/OGTurnBattleNativeAbilities.cpp")
        self.assertIn("Type=Packet.DamageType;", native)
        self.assertIn("HasNativeEffect(Source.UnitEntityId,Packet.DamageConversionSourceEffectId,false)", native)
        self.assertIn("Type=Packet.ConvertedDamageType;", native)
        self.assertIn("ResolveNativePacketDamageType(Source,Packet,Request.DamageType,Error)", native)
        self.assertIn("Request.DamageType==EOGBaseDamageType::Physical && Request.DefenseReference.GetSign()<=0", native)
        self.assertIn("if (Packet.DamageConversionSourceEffectId.IsValid()) Out.AddUnique(Packet.DamageConversionSourceEffectId)", definition)
        gamecore = read("Runtime/OGGameCoreSubsystem.cpp")
        self.assertIn("Ability.CollectMechanicalEffectReferences(Effects)", gamecore)
        self.assertIn("return AdmitSharedNativeReferences(Battle,MoveTemp(Effects),MoveTemp(Fields),Error)", gamecore)
        self.assertIn("!Battle.RegisterNativeEffect(EffectSources.FindChecked(Id)->Specification,Error)", gamecore)
        self.assertIn("!B.NativeEffectDefinitions.Contains(Packet.DamageConversionSourceEffectId)", read("Combat/OGNativeCombatCheckpoint.cpp"))


if __name__ == "__main__":
    unittest.main()
