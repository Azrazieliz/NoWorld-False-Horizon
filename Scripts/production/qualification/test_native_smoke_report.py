"""Synthetic evidence guard tests, not Unreal automation."""
import json
import tempfile
import unittest
from pathlib import Path
from verify_native_smoke_report import verify,NAMES,editor_inventory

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


    def test_inventory_covers_editor_tests_outside_historical_selection(self):
        sources={'Private/Tests/Fixture.cpp': '''
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTest, "OfflineGame.Extra",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FCustom, FBase, TEXT("OfflineGame.Custom"),
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
IMPLEMENT_COMPLEX_AUTOMATION_TEST(FComplex, "OfflineGame.Dynamic",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FClient, "OfflineGame.Client",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRender, "OfflineGame.Render",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUnknown, "OfflineGame.Unknown", SomeFlags)
// IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFake, "OfflineGame.Fake", EAutomationTestFlags::EditorContext)
'''}
        inventory=editor_inventory(sources)
        self.assertEqual({x['name'] for x in inventory['simple']},
                         {'OfflineGame.Extra','OfflineGame.Custom'})
        self.assertEqual([x['name'] for x in inventory['complex']],['OfflineGame.Dynamic'])
        self.assertEqual({x['name'] for x in inventory['other']},
                         {'OfflineGame.Client','OfflineGame.Render','OfflineGame.Unknown'})
        with self.assertRaisesRegex(ValueError,'Unresolved native automation'):
            verify(self.write(self.rows),inventory=inventory)
        # Explicit non-Editor/rendered contexts remain separately reported.
        inventory['other']=[entry for entry in inventory['other']
                            if entry['name']!='OfflineGame.Unknown']
        with self.assertRaisesRegex(ValueError,'Missing required'):
            verify(self.write(self.rows),inventory=inventory)
        extra=[{'fullTestPath':name,'state':'Success'} for name in
               ['OfflineGame.Extra','OfflineGame.Custom']]
        with self.assertRaisesRegex(ValueError,'Missing editor complex'):
            verify(self.write(self.rows+extra),inventory=inventory)
        with self.assertRaisesRegex(ValueError,'Missing editor complex'):
            verify(self.write(self.rows+extra+
                  [{'fullTestPath':'OfflineGame.DynamicLookalike','state':'Success'}]),inventory=inventory)
        report=verify(self.write(self.rows+extra+
                     [{'fullTestPath':'OfflineGame.Dynamic.Case','state':'Success'}]),inventory=inventory)
        self.assertEqual(report['editor_simple_required'],2)
        self.assertEqual(report['editor_complex_registrations'],1)
        self.assertEqual(len(report['other_or_unresolved_registrations']),2)
        self.assertEqual(report['dynamic_complex_case_completeness'],'not_inferred_from_literal_source')

    def test_outside_suite_cannot_silently_pass(self):
        source = 'IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTest, "NoWorld.World.Missed", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)'
        inventory = editor_inventory({'Private/Tests/Fixture.cpp': source})
        self.assertEqual(inventory['other'][0]['reason'], 'outside_OfflineGame_suite')
        with self.assertRaisesRegex(ValueError, 'Unresolved native automation'):
            verify(self.write(self.rows), inventory=inventory)

    def test_duplicate_json_fields_cannot_fabricate_native_pass(self):
        self.report.write_text('{"tests":[],"tests":[]}',encoding='utf-8')
        with self.assertRaisesRegex(ValueError,'duplicate JSON key'):
            verify(self.report)
