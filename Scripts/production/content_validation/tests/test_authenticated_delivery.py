"""Portable contract and real Ed25519 verification for signed delivery.
The signature is over deterministic diagnostic bytes using the public RFC 8032
test key, not a production signing key or a qualified Pak.
"""
import base64
import json
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'scripts'))
from authenticated_delivery import validate_payload, prepare_payload, seal_payload, verify_envelope, write_new, SCHEMA, UPDATE_SCHEMA
from validate import Rejected

KEY='d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a'
SIGNATURE=bytes.fromhex('789de90926025a32abba454d2a6856487c69177a2ee38037cae27dab3131cf230280a7001a2084d2933fe7ecd7927c9d76cbf09eed1b242320eb4ac2720dbb07')
HASH='a'*64


def payload(**changes):
    data=dict(schema=SCHEMA,package_id='test:delivery',version=2,pak_sha256=HASH,
              manifest_json=json.dumps({'cooked_registry':{'base_sha256':HASH}},separators=(',',':')),
              mount_order=3,target_platform='Android_ASTC',base_apk_sha256=HASH,base_registry_sha256=HASH)
    data.update(changes)
    return json.dumps(data,ensure_ascii=True,separators=(',',':'),sort_keys=True).encode('ascii')


class DeliveryTests(unittest.TestCase):
    def test_exact_payload_and_strict_domains(self):
        self.assertEqual(validate_payload(payload())['version'],2)
        for changes in (dict(version=True),dict(version=0),dict(version=2147483648),
                        dict(mount_order=101),dict(target_platform='Win64'),dict(package_id='INVALID'),
                        dict(pak_sha256='A'*64),dict(base_registry_sha256='b'*64),
                        dict(manifest_json='{}'),dict(extra=True)):
            with self.subTest(changes=changes), self.assertRaises((Rejected,ValueError)):
                validate_payload(payload(**changes))

    def test_update_requires_exact_monotonic_prior_revision(self):
        prior=dict(version=1,pak_sha256='b'*64,manifest_sha256='c'*64)
        self.assertEqual(validate_payload(payload(schema=UPDATE_SCHEMA,previous_revision=prior))['previous_revision'],prior)
        for changes in (dict(version=2),dict(version=True),dict(pak_sha256=HASH),
                        dict(manifest_sha256='A'*64),dict(extra=0)):
            with self.subTest(changes=changes), self.assertRaises(Rejected):
                validate_payload(payload(schema=UPDATE_SCHEMA,previous_revision=dict(prior,**changes)))
        with self.assertRaises(Rejected): validate_payload(payload(schema=UPDATE_SCHEMA))
        with self.assertRaises(Rejected): validate_payload(payload(previous_revision=prior))

    def test_duplicate_fields_and_invalid_transport(self):
        for raw in (payload().replace(b'"version":2',b'"version":2,"version":3'),b'{"x":1}\0',b'\xff'):
            with self.subTest(raw=raw), self.assertRaises((Rejected,ValueError)):
                validate_payload(raw)

    def test_fixture_plan_cannot_prepare_production_delivery(self):
        with self.assertRaises((Rejected,ValueError)):
            prepare_payload(ROOT/'fixtures'/'both_v1.json','test:delivery')

    def test_actual_ed25519_verifier(self):
        # Linux hosted qualification provides OpenSSL. A Windows host may use
        # its Git/OpenSSL toolchain; absence is reported as an explicit skip,
        # never as a successful cryptographic verification.
        executable=shutil.which('openssl')
        if executable is None:
            self.skipTest('OpenSSL command is unavailable on this host')
        envelope=seal_payload(payload(),KEY,SIGNATURE,executable)
        self.assertEqual(base64.b64decode(envelope['payload_base64']),payload())
        self.assertEqual(base64.b64decode(envelope['signature_base64']),SIGNATURE)
        wire=json.dumps(envelope).encode('ascii')
        self.assertEqual(verify_envelope(wire,KEY,executable),payload())
        with self.assertRaises(Rejected): verify_envelope(wire,'b'*64,executable)
        for raw,key,signature in ((payload(version=3),KEY,SIGNATURE),(payload(),'b'*64,SIGNATURE),
                                  (payload(),KEY,bytes([SIGNATURE[0]^1])+SIGNATURE[1:])):
            with self.assertRaises(Rejected):
                seal_payload(raw,key,signature,executable)

    def test_outputs_are_never_overwritten(self):
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory)/'delivery.json'
            write_new(path,b'original')
            with self.assertRaises(FileExistsError): write_new(path,b'changed')
            self.assertEqual(path.read_bytes(),b'original')


if __name__=='__main__': unittest.main()
