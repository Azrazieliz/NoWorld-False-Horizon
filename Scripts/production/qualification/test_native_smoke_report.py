"""Synthetic evidence guard tests, not Unreal automation."""
import json
import tempfile
import unittest
from pathlib import Path
from verify_native_smoke_report import verify,NAMES

class NativeReportGuardTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.report=Path(self.temp.name)/'index.json'
        self.rows=[{'fullTestPath':name,'state':'Success'} for name in NAMES]
    def tearDown(self):
        self.temp.cleanup()
    def write(self,rows):
        self.report.write_text(json.dumps({'tests':rows}),encoding='utf-8')
        return self.report
    def test_exact_selected(self):
        self.assertEqual(verify(self.write(self.rows))['required'],len(NAMES))
    def test_missing(self):
        with self.assertRaisesRegex(ValueError,'Missing required'):
            verify(self.write(self.rows[1:]))
    def test_empty(self):
        with self.assertRaisesRegex(ValueError,'Missing required'):
            verify(self.write([]))
    def test_non_success(self):
        for state in ('Fail','Skipped','NotRun','InProcess',None):
            with self.subTest(state=state):
                rows=[dict(r) for r in self.rows];rows[0]['state']=state
                with self.assertRaisesRegex(ValueError,'Unsuccessful'):
                    verify(self.write(rows))
    def test_additional_failure(self):
        with self.assertRaisesRegex(ValueError,'Unsuccessful'):
            verify(self.write(self.rows+[{'fullTestPath':'OfflineGame.Other','state':'Fail'}]))
    def test_duplicate(self):
        with self.assertRaisesRegex(ValueError,'duplicate'):
            verify(self.write(self.rows+[self.rows[0]]))
    def test_no_report(self):
        with self.assertRaises(OSError):
            verify(self.report)
