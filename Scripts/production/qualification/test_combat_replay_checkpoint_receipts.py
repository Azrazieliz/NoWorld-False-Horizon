"""Portable replay ledger authority checks with real SQLite keyset pagination."""
import json
from pathlib import Path
import sqlite3
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"

class CombatReplayCheckpointReceiptTests(unittest.TestCase):
    def test_native_recovery_crosschecks_ledger_before_publishing_replay_guard(self):
        cpp = (SRC / "OGGameCoreEncounterRecovery.cpp").read_text()
        helper = cpp.split("bool ValidateCommittedActionHistory(", 1)[1].split(
            "bool ReadCanonicalEncounterOpening", 1)[0]
        self.assertIn("Store.ListWorldEventsPage(Battle,NAME_None,false", helper)
        self.assertIn("ReceiptDeclaresCombatRoot(Event.EventType)", helper)
        self.assertIn('TryGetBoolField(TEXT("executed"),Executed)', helper)
        self.assertIn("LedgerActions.Num()!=Saved.Num()", helper)
        self.assertIn("!LedgerActions.Contains(Id)", helper)
        self.assertIn("HasOpeningLink && !ValidateCommittedActionHistory", cpp)
        self.assertLess(cpp.index("HasOpeningLink && !ValidateCommittedActionHistory"),
                        cpp.index("CommittedNativeActionIds=MoveTemp(Seen)"))

    def test_sqlite_history_finds_old_action_without_counting_world_echoes_or_skips(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("create table events(id text primary key,tick int,battle text,type text,payload text)")
            roots = {"turn", "ruler", "world_start"}
            event = lambda i,t,b,k,v: db.execute("insert into events values (?,?,?,?,?)",
                                                (str(i).zfill(4),t,b,k,json.dumps(v)))
            event(0,0,"battle","opening",{"native_reactions":[{"executed":True,"action_id":"open-reaction"}]})
            for i in range(1,270):
                event(i,i//20,"battle","turn",{"action_id":f"root-{i}"})
            event(270,15,"battle","world_start",{"action_id":"projectile"})
            event(271,15,"battle","impact",{"action_id":"projectile","native_reactions":[{"executed":False}]})
            event(272,15,"battle","cancel",{"action_id":"projectile"})
            event(273,15,"other","turn",{"action_id":"foreign"})
            found = set()
            cursor = (10**9,"9999")
            while True:
                page = db.execute("select id,tick,type,payload from events where battle=? and "
                                  "(tick<? or (tick=? and id<?)) order by tick desc,id desc limit 128",
                                  ("battle",cursor[0],cursor[0],cursor[1])).fetchall()
                if not page:
                    break
                for _,_,kind,text in page:
                    data = json.loads(text)
                    if kind in roots:
                        found.add(data["action_id"])
                    for reaction in data.get("native_reactions",[]):
                        if reaction["executed"]:
                            found.add(reaction["action_id"])
                cursor = (page[-1][1],page[-1][0])
            self.assertEqual(len(found),271)
            self.assertIn("root-1",found)
            self.assertNotIn("foreign",found)

if __name__ == "__main__":
    unittest.main()
