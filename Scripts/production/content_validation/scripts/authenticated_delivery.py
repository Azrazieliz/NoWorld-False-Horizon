#!/usr/bin/env python3
"""Prepare exact Android delivery bytes and assemble externally signed Ed25519 envelopes.

No key generation, private key access, native admission, signing or deployment is performed.
The authorized signer must independently review the payload and use an approved private key.
"""
import argparse
import base64
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path
from validate import cid, sha, integer, decode_json, require, safe_file, validate_plan, Rejected

SCHEMA = 'noworld.package-delivery.payload.v1'
ENVELOPE = 'noworld.package-delivery.v1'
MAX_PAYLOAD = 8*1024*1024
FIELDS = {'schema','package_id','version','pak_sha256','manifest_json','mount_order',
          'target_platform','base_apk_sha256','base_registry_sha256'}


def validate_payload(raw):
    require(0 < len(raw) <= MAX_PAYLOAD and raw.isascii() and b'\0' not in raw,
            'payload must be bounded ASCII JSON')
    data = decode_json(raw)
    require(isinstance(data, dict) and set(data) == FIELDS and data['schema'] == SCHEMA,
            'invalid delivery payload fields')
    require(cid(data['package_id']) and integer(data['version']) and integer(data['mount_order'], 0, 100),
            'invalid package identity/version/mount order')
    require(data['target_platform'] == 'Android_ASTC' and
            all(sha(data[k]) for k in ('pak_sha256','base_apk_sha256','base_registry_sha256')),
            'invalid Android artifact binding')
    require(isinstance(data['manifest_json'], str), 'manifest must be exact JSON text')
    manifest = decode_json(data['manifest_json'].encode('utf-8'))
    require(isinstance(manifest, dict) and isinstance(manifest.get('cooked_registry'), dict) and
            manifest['cooked_registry'].get('base_sha256') == data['base_registry_sha256'],
            'manifest does not bind the same cooked registry')
    return data


def prepare_payload(plan_path, package_id):
    _, plan = validate_plan(plan_path, 'artifact', return_plan=True)
    package = next((p for p in plan['packages'] if p['package_id'] == package_id), None)
    require(package is not None, 'package is absent from validated artifact plan')
    release = plan['release']
    manifest_bytes = safe_file(Path(plan_path).resolve().parent, package['manifest']).read_bytes()
    require(hashlib.sha256(manifest_bytes).hexdigest() == package['manifest_sha256'],
            'manifest changed after artifact validation')
    payload = dict(schema=SCHEMA, package_id=package_id, version=package['version'],
                   pak_sha256=package['sha256'], manifest_json=manifest_bytes.decode('utf-8'),
                   mount_order=package['mount_order'], target_platform=release['target_platform'],
                   base_apk_sha256=release['apk_sha256'],
                   base_registry_sha256=release['release_registry_sha256'])
    raw = json.dumps(payload, ensure_ascii=True, separators=(',', ':'), sort_keys=True).encode('ascii')
    validate_payload(raw)
    return raw


def seal_payload(raw, key_hex, signature, openssl='openssl'):
    validate_payload(raw)
    require(sha(key_hex) and len(signature) == 64, 'invalid Ed25519 public key or signature size')
    # RFC 8410 SubjectPublicKeyInfo wrapper, not a key received from the envelope.
    # This verifies the actual signature using an independently supplied approved public key.
    with tempfile.TemporaryDirectory(prefix='noworld-delivery-') as directory:
        root = Path(directory)
        (root/'key.der').write_bytes(bytes.fromhex('302a300506032b6570032100'+key_hex))
        (root/'payload').write_bytes(raw)
        (root/'signature').write_bytes(signature)
        proc = subprocess.run([openssl,'pkeyutl','-verify','-pubin','-keyform','DER',
                               '-inkey',str(root/'key.der'),'-rawin','-in',str(root/'payload'),
                               '-sigfile',str(root/'signature')], capture_output=True, check=False)
        require(proc.returncode == 0, 'external signature verification failed')
    return dict(schema=ENVELOPE, public_key=key_hex, payload_base64=base64.b64encode(raw).decode('ascii'),
                signature_base64=base64.b64encode(signature).decode('ascii'))


def verify_envelope(raw, approved_key, openssl='openssl'):
    require(0 < len(raw) <= 16*1024*1024, 'invalid envelope size')
    outer = decode_json(raw)
    require(isinstance(outer,dict) and set(outer)=={'schema','public_key','payload_base64','signature_base64'} and
            outer['schema']==ENVELOPE and outer['public_key']==approved_key,
            'delivery key/schema not approved')
    payload = base64.b64decode(outer['payload_base64'],validate=True)
    signature = base64.b64decode(outer['signature_base64'],validate=True)
    require(outer==seal_payload(payload,approved_key,signature,openssl),
            'delivery envelope is not canonical')
    return payload


def write_new(path, data):
    with Path(path).open('xb') as f:
        f.write(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='operation', required=True)
    prepare = sub.add_parser('prepare')
    prepare.add_argument('plan', type=Path)
    prepare.add_argument('package_id')
    prepare.add_argument('payload', type=Path)
    seal = sub.add_parser('seal')
    seal.add_argument('payload', type=Path)
    seal.add_argument('approved_public_key_hex')
    seal.add_argument('signature', type=Path)
    seal.add_argument('envelope', type=Path)
    seal.add_argument('--openssl', default='openssl')
    args = parser.parse_args()
    try:
        if args.operation == 'prepare':
            write_new(args.payload, prepare_payload(args.plan, args.package_id))
            print('UNSIGNED_PAYLOAD_PREPARED_NOT_AUTHORIZATION')
        else:
            envelope = seal_payload(args.payload.read_bytes(), args.approved_public_key_hex,
                                    args.signature.read_bytes(), args.openssl)
            write_new(args.envelope, json.dumps(envelope, ensure_ascii=True, separators=(',', ':')).encode('ascii'))
            print('EXTERNAL_SIGNATURE_VERIFIED_NOT_NATIVE_ADMISSION')
        return 0
    except (Rejected, OSError, ValueError, TypeError, KeyError) as error:
        print(f'REJECTED: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
