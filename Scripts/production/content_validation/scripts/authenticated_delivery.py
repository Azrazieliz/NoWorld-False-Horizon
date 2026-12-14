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
from validate import (cid, sha, integer, decode_json, require, safe_file, validate_plan, Rejected,
                      validate_dependency_transition)

SCHEMA = 'noworld.package-delivery.payload.v1'
UPDATE_SCHEMA = 'noworld.package-delivery.payload.v2'
ENVELOPE = 'noworld.package-delivery.v1'
MAX_PAYLOAD = 8*1024*1024
FIELDS = {'schema','package_id','version','pak_sha256','manifest_json','mount_order',
          'target_platform','base_apk_sha256','base_registry_sha256'}


def validate_payload(raw):
    require(0 < len(raw) <= MAX_PAYLOAD and raw.isascii() and b'\0' not in raw,
            'payload must be bounded ASCII JSON')
    data = decode_json(raw)
    require(isinstance(data, dict) and data.get('schema') in (SCHEMA,UPDATE_SCHEMA),
            'invalid delivery payload schema')
    update = data['schema']==UPDATE_SCHEMA
    require(set(data)==(FIELDS|{'previous_revision'} if update else FIELDS),
            'invalid delivery payload fields')
    require(cid(data['package_id']) and integer(data['version']) and integer(data['mount_order'], 0, 100),
            'invalid package identity/version/mount order')
    require(data['target_platform'] == 'Android_ASTC' and
            all(sha(data[k]) for k in ('pak_sha256','base_apk_sha256','base_registry_sha256')),
            'invalid Android artifact binding')
    if update:
        prior=data['previous_revision']
        require(isinstance(prior,dict) and set(prior)=={'version','pak_sha256','manifest_sha256'} and
                integer(prior['version']) and prior['version']<data['version'] and
                sha(prior['pak_sha256']) and prior['pak_sha256']!=data['pak_sha256'] and
                sha(prior['manifest_sha256']), 'invalid signed prior revision binding')
    require(isinstance(data['manifest_json'], str), 'manifest must be exact JSON text')
    manifest = decode_json(data['manifest_json'].encode('utf-8'))
    require(isinstance(manifest, dict) and isinstance(manifest.get('cooked_registry'), dict) and
            manifest['cooked_registry'].get('base_sha256') == data['base_registry_sha256'],
            'manifest does not bind the same cooked registry')
    transition=validate_dependency_transition(manifest,data['package_id'],data['version'])
    if transition is not None and update:
        require(prior['version']==transition['from_version'] and
                prior['pak_sha256']==transition['from_pak_sha256'] and
                prior['manifest_sha256']==transition['from_manifest_sha256'],
                'signed dependency migration and release predecessor differ')
    return data


def payload_from_validated_plan(plan_path, plan, package_id, *, previous=None):
    """Call only after artifact-plan validation (and independent comparison for updates)."""
    package = next((p for p in plan['packages'] if p['package_id'] == package_id), None)
    require(package is not None, 'package is absent from validated artifact plan')
    release = plan['release']
    manifest_bytes = safe_file(Path(plan_path).resolve().parent, package['manifest']).read_bytes()
    require(hashlib.sha256(manifest_bytes).hexdigest() == package['manifest_sha256'],
            'manifest changed after artifact validation')
    payload = dict(schema=UPDATE_SCHEMA if previous else SCHEMA, package_id=package_id,
                   version=package['version'],pak_sha256=package['sha256'],
                   manifest_json=manifest_bytes.decode('utf-8'),mount_order=package['mount_order'],
                   target_platform=release['target_platform'],base_apk_sha256=release['apk_sha256'],
                   base_registry_sha256=release['release_registry_sha256'])
    if previous:
        require(previous['package_id']==package_id,'reviewed prior package identity differs')
        payload['previous_revision']=dict(version=previous['version'],pak_sha256=previous['sha256'],
                                          manifest_sha256=previous['manifest_sha256'])
    raw = json.dumps(payload, ensure_ascii=True, separators=(',', ':'), sort_keys=True).encode('ascii')
    validate_payload(raw)
    return raw


def prepare_payload(plan_path, package_id, baseline=None):
    if baseline is None:
        _,plan=validate_plan(plan_path,'artifact',return_plan=True)
        return payload_from_validated_plan(plan_path,plan,package_id)
    from compare_revisions import compare_plans
    _,prior,plan=compare_plans(baseline,plan_path,package_id,'artifact',return_plans=True)
    previous=next((p for p in prior['packages'] if p['package_id']==package_id),None)
    return payload_from_validated_plan(plan_path,plan,package_id,previous=previous)


def verify_detached_signature(raw, key_hex, signature, openssl='openssl'):
    """Only a byte-level public verification. Each protocol owns its exact,
    domain-separated payload validation and envelope schema."""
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


def seal_payload(raw, key_hex, signature, openssl='openssl'):
    validate_payload(raw)
    verify_detached_signature(raw, key_hex, signature, openssl)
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
    prepare.add_argument('--baseline',type=Path,help='Exact previous artifact plan for an independently reviewed update')
    seal = sub.add_parser('seal')
    seal.add_argument('payload', type=Path)
    seal.add_argument('approved_public_key_hex')
    seal.add_argument('signature', type=Path)
    seal.add_argument('envelope', type=Path)
    seal.add_argument('--openssl', default='openssl')
    args = parser.parse_args()
    try:
        if args.operation == 'prepare':
            write_new(args.payload, prepare_payload(args.plan, args.package_id,args.baseline))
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
