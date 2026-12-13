"""Portable signing-request and immutable publication tests; no real artifact claim."""
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'scripts'))
from publish_signed_collection import copy_verified, prepare, publish, reviewed_request
from validate import Rejected,digest

class CollectionTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        self.plan=self.root/'plan.json'
        self.plan.write_text('{}')
        self.pak=self.root/'original.pak'
        self.pak.write_bytes(b'portable diagnostic bytes, NOT a Pak')
        self.manifest=self.root/'manifest.json'
        self.manifest.write_text(json.dumps({'cooked_registry':{'base_sha256':'b'*64}}))
        self.row=dict(package_id='test:collection',version=2,sha256=digest(self.pak),
                      manifest='manifest.json',manifest_sha256=digest(self.manifest),
                      artifact='original.pak',dependencies=[],mount_order=3)
        self.release=dict(source_commit='c'*40,source_tree='d'*40,apk_sha256='a'*64,
                          release_registry_sha256='b'*64,target_platform='Android_ASTC')
        self.current={'release':self.release,'packages':[self.row]}
        self.verified={'dependency_order':['test:collection']}

    def test_real_fixture_cannot_be_signing_request(self):
        with self.assertRaises((Rejected,ValueError)):
            reviewed_request(ROOT/'fixtures'/'both_v1.json')

    def test_reviewed_request_and_no_overwrite(self):
        # Mock only the unavailable real artifact validator boundary. No
        # production artifact is represented as qualified by this fixture.
        with patch('publish_signed_collection.validate_plan',return_value=(self.verified,self.current)):
            output=self.root/'request'
            prepare(self.plan,output)
            index=json.loads((output/'request.json').read_text())
            self.assertEqual(index['artifact_plan_sha256'],digest(self.plan))
            self.assertEqual(index['packages'][0]['payload_sha256'],digest(output/'0001.payload.json'))
            with self.assertRaises(FileExistsError): prepare(self.plan,output)

    def test_changed_request_rejected_before_publication(self):
        with patch('publish_signed_collection.validate_plan',return_value=(self.verified,self.current)):
            request=self.root/'request'
            prepare(self.plan,request)
            self.plan.write_text('{"changed":true}')
            dest=self.root/'distribution'
            with self.assertRaisesRegex(Rejected,'signing request'):
                publish(self.plan,request,self.root,dest,'a'*64)
            self.assertFalse(dest.exists())

    def test_wrong_signature_is_rejected_before_creating_output(self):
        with patch('publish_signed_collection.validate_plan',return_value=(self.verified,self.current)):
            request=self.root/'request'
            prepare(self.plan,request)
            (self.root/'0001.signature.bin').write_bytes(b'wrong')
            dest=self.root/'distribution'
            with self.assertRaises(Rejected):
                publish(self.plan,request,self.root,dest,'a'*64)
            self.assertFalse(dest.exists())

    def test_verified_copy_preserves_source_and_never_overwrites(self):
        dest=self.root/'copy.pak'
        copy_verified(self.pak,dest,self.row['sha256'])
        self.assertEqual(digest(dest),digest(self.pak))
        with self.assertRaises(FileExistsError): copy_verified(self.pak,dest,self.row['sha256'])
        self.assertEqual(digest(self.pak),self.row['sha256'])

    def test_single_update_binds_reviewed_prior_revision(self):
        baseline=self.root/'baseline.json';baseline.write_text('{}')
        before=dict(self.row,version=1,sha256='e'*64)
        result={'untouched_packages':[]}
        prior={'release':self.release,'packages':[before]}
        with patch('publish_signed_collection.compare_plans',return_value=(result,prior,self.current)):
            request,payloads,_=reviewed_request(self.plan,baseline,'test:collection')
            data=json.loads(payloads['0001'])
            self.assertEqual(data['previous_revision'],dict(version=1,pak_sha256='e'*64,manifest_sha256=before['manifest_sha256']))
            self.assertEqual(request['baseline_plan_sha256'],digest(baseline))

if __name__=='__main__': unittest.main()
