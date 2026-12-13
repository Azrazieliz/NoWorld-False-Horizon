"""Synthetic SQLite and report regression inputs only, not Android execution."""
import json
import sqlite3
import sys
import tempfile
import unittest
from contextlib import closing
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
from verify_android_content_update_run import compare_phase, verify_report, TEST_NAME
from validate import Rejected

def row(ident,version,hash_char,dependencies=()):
    return dict(package_id=ident,version=version,sha256=hash_char*64,
                manifest_json='{"version":'+str(version)+'}',dependencies=list(dependencies))

class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        self.shared=row('kit:shared',1,'a')
        self.territory=row('kit:territory',1,'b')
        dep={'package_id':'kit:shared','minimum_version':1}
        self.old=row('kit:character',1,'c',[dep])
        self.new=row('kit:character',2,'d',[dep])
        self.before=self.root/'before.db'
        self.after=self.root/'after.db'
        for path,target in ((self.before,self.old),(self.after,self.new)):
            with closing(sqlite3.connect(path)) as c:
                c.executescript('''CREATE TABLE content_packages(package_id TEXT PRIMARY KEY, version INTEGER,
                    content_hash TEXT, installed INTEGER, validated INTEGER, activated INTEGER,
                    manifest_json TEXT, install_uri TEXT);
                    CREATE TABLE package_dependencies(package_id TEXT, dependency_package_id TEXT, minimum_version INTEGER,
                    PRIMARY KEY(package_id,dependency_package_id));
                    CREATE TABLE world_history(id TEXT PRIMARY KEY, body BLOB);''')
                for item in (self.shared,self.territory,target):
                    c.execute('INSERT INTO content_packages VALUES(?,?,?,?,?,?,?,?)',
                              (item['package_id'],item['version'],'sha256:'+item['sha256'],1,1,
                               int(item is not target),item['manifest_json'],'verified/'+str(item['version'])))
                c.execute('INSERT INTO package_dependencies VALUES(?,?,?)',('kit:character','kit:shared',1))
                c.execute('INSERT INTO world_history VALUES(?,?)',('stable-id',b'existing saved state'))
                c.commit()

    def compare(self):
        return compare_phase(self.before,self.after,self.old,self.new,[self.shared,self.territory])

    def mutate(self,sql):
        with closing(sqlite3.connect(self.after)) as c:
            c.execute(sql)
            c.commit()

    def test_exact_independent_revision_preserves_logical_rows(self):
        result=self.compare()
        self.assertEqual(result['from_revision'],1)
        self.assertEqual(result['to_revision'],2)
        self.assertEqual(result['checked_nonpackage_tables'],1)

    def test_changed_world_history_rejected(self):
        self.mutate("UPDATE world_history SET id='lost-id'")
        with self.assertRaisesRegex(Rejected,'logical data'): self.compare()

    def test_unrelated_package_record_rejected(self):
        self.mutate("UPDATE content_packages SET install_uri='different' WHERE package_id='kit:territory'")
        with self.assertRaisesRegex(Rejected,'unrelated'): self.compare()

    def test_edge_change_rejected(self):
        self.mutate('UPDATE package_dependencies SET minimum_version=2')
        with self.assertRaisesRegex(Rejected,'dependency edges'): self.compare()

    def test_wrong_installed_revision_rejected(self):
        self.mutate("UPDATE content_packages SET manifest_json='{}' WHERE package_id='kit:character'")
        with self.assertRaisesRegex(Rejected,'exact expected revision'): self.compare()

    def test_unexpected_activation_rejected(self):
        self.mutate("UPDATE content_packages SET activated=1 WHERE package_id='kit:character'")
        with self.assertRaisesRegex(Rejected,'exact expected revision'): self.compare()

    def test_sidecar_rejected(self):
        Path(str(self.after)+'-wal').write_bytes(b'')
        with self.assertRaisesRegex(Rejected,'standalone'): self.compare()

    def test_report_requires_exact_success_without_other_failures(self):
        report=self.root/'index.json'
        success={'fullTestPath':TEST_NAME,'state':'Success'}
        report.write_text(json.dumps({'tests':[success]}),encoding='utf-8')
        self.assertEqual(len(verify_report(report)),64)
        for entries in ([],[dict(success,state='Fail')],[success,success],
                        [success,{'fullTestPath':'Other','state':'Skipped'}]):
            report.write_text(json.dumps({'tests':entries}),encoding='utf-8')
            with self.assertRaises(Rejected): verify_report(report)

if __name__=='__main__': unittest.main()
