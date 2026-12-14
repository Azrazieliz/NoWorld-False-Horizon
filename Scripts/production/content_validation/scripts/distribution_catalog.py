#!/usr/bin/env python3
"""Bind a human-facing discovery catalog to a complete signed distribution.

Uses the same independently approved public key as the package signatures.
There is no signing, key provisioning, installation or download here.
"""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import sys
import unicodedata

from authenticated_delivery import MAX_PAYLOAD, verify_detached_signature, verify_envelope, write_new
from publish_signed_collection import reviewed_request
from seal_artifact_plan import publish_new_json
from validate import decode_json, digest, package_dependencies, require, safe_file, sha


def title(text):
    require(isinstance(text, str) and text.strip() and text == text.strip() and
            len(text.encode('utf-16-le')) // 2 <= 120 and
            all(unicodedata.category(char) not in ('Cc', 'Cf', 'Zl', 'Zp') for char in text),
            'Each catalog title must be a short plain display label')
    return text


def project_choices(listing, request, sizes):
    require(set(listing) == {'schema', 'title', 'choices'} and
            listing['schema'] == 'noworld.distribution-listing.v1' and
            isinstance(listing['choices'], list) and listing['choices'], 'The original choice sheet is required')
    rows = request['packages']
    order = {row['package_id']: number for number, row in enumerate(rows, 1)}
    is_change = request['operation'] == 'compatible_single_package_change'
    seen, names, covered, projected = set(), set(), set(), []
    for choice in listing['choices']:
        require(set(choice) == {'title', 'roots'} and isinstance(choice['roots'], list) and choice['roots']
                and len(set(choice['roots'])) == len(choice['roots']) and set(choice['roots']) <= order.keys(),
                'A choice must select exact distinct root packages in this distribution')
        label = title(choice['title'])
        wanted = set(choice['roots'])
        # The revalidated producer order is topological. A single compatible
        # change keeps its external baseline dependencies on the device.
        if not is_change:
            for row in reversed(rows):
                if row['package_id'] in wanted:
                    for edge in package_dependencies(row['dependencies'], row['package_id']):
                        dep = edge['package_id']
                        require(order[dep] < order[row['package_id']], 'The distribution is not dependency ordered')
                        wanted.add(dep)
        selection = tuple(sorted(order[key] for key in wanted))
        require(label.casefold() not in names and selection not in seen,
                'Catalog choices must name distinct, non-duplicate package selections')
        names.add(label.casefold())
        seen.add(selection)
        covered.update(wanted)
        require(0 < sum(int(sizes[n - 1]) for n in selection) < 2 ** 63,
                'The selected archive size is outside the native storage range')
        projected.append({'title': label, 'members': list(selection)})
    require(covered == set(order), 'A distributed package is unreachable from all authored choices')
    return projected


def reviewed_catalog(args):
    key = args.approved_public_key
    require(sha(key) and sha(args.listing_sha256), 'Independent public key and exact authored choice pin required')
    request, payloads, _ = reviewed_request(args.plan, args.baseline, args.changed_package)
    source = safe_file(args.request_dir, 'request.json').read_bytes()
    require(decode_json(source) == request, 'The original package signing request no longer matches the plan')
    path = safe_file(args.distribution, 'delivery_index.json')
    index = path.read_bytes()
    require(0 < len(index) <= 16 * 1024 * 1024 and index.isascii() and b'\0' not in index,
            'The actual delivery index must fit the Android document contract')
    listing = args.listing.read_bytes()
    require(hashlib.sha256(listing).hexdigest() == args.listing_sha256,
            'The authored choice sheet differs from its approval pin')
    listing = decode_json(listing)
    published, sizes = [], []
    change = 'initial'
    for row in request['packages']:
        prefix = row['folder'] + '/'
        envelope = safe_file(args.distribution, prefix + 'delivery.json').read_bytes()
        actual = verify_envelope(envelope, key, args.openssl)
        require(actual == payloads[row['folder'].rsplit('/', 1)[1]],
                'The signed delivery identifies another source, APK, order or package')
        if args.changed_package:
            change = 'revision' if 'previous_revision' in decode_json(actual) else 'addition'
        pak = safe_file(args.distribution, prefix + 'content.pak')
        size = pak.stat().st_size
        require(0 < size < 2 ** 63 and digest(pak) == row['pak_sha256'] and pak.stat().st_size == size,
                'The archive no longer matches the approved package')
        sizes.append(str(size))
        published.append(dict(row, pak=prefix + 'content.pak', delivery=prefix + 'delivery.json',
                              delivery_sha256=hashlib.sha256(envelope).hexdigest()))
    expected = dict(request, schema='noworld.signed-collection.v1', packages=published,
                    request_sha256=hashlib.sha256(source).hexdigest(), approved_public_key=key,
                    native_admission_verified=False, production_signing_performed=False)
    require(decode_json(index) == expected and path.read_bytes() == index,
            'The index does not belong to this exact verified distribution')
    value = {'schema': 'noworld.distribution-catalog.v1', 'index_sha256': hashlib.sha256(index).hexdigest(),
             'title': title(listing['title']), 'change': change, 'bytes': sizes,
             'choices': project_choices(listing, request, sizes)}
    raw = json.dumps(value, ensure_ascii=True, sort_keys=True, separators=(',', ':'), allow_nan=False).encode('ascii')
    require(0 < len(raw) <= MAX_PAYLOAD, 'The catalog exceeds the application signature payload contract')
    return raw


def produce(args):
    raw = reviewed_catalog(args)
    if args.operation == 'prepare':
        write_new(args.payload, raw)
        require(args.payload.read_bytes() == raw, 'Cannot preserve the discovery signing request')
        return {'status': 'UNSIGNED_CATALOG_REQUEST', 'sha256': hashlib.sha256(raw).hexdigest(),
                'production_signing_performed': False}
    require(args.payload.read_bytes() == raw, 'The catalog snapshot or selected choices changed after preparation')
    signature = args.signature.read_bytes()
    verify_detached_signature(raw, args.approved_public_key, signature, args.openssl)
    envelope = {'schema': 'noworld.catalog-delivery.v1', 'public_key': args.approved_public_key,
                'payload_base64': base64.b64encode(raw).decode('ascii'),
                'signature_base64': base64.b64encode(signature).decode('ascii')}
    destination = args.distribution / 'distribution_catalog.json'
    require(not destination.is_symlink() and args.distribution.resolve() == args.distribution.absolute(),
            'An explicit original distribution location is required')

    def check(candidate):
        require(decode_json(candidate.read_bytes()) == envelope and
                digest(safe_file(args.distribution, 'delivery_index.json')) == decode_json(raw)['index_sha256'],
                'The signed transport or delivery index changed before publication')

    publish_new_json(envelope, destination, check)
    return {'status': 'SIGNED_DISCOVERY_NOT_NATIVE_ADMISSION', 'sha256': digest(destination),
            'production_signing_performed': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='operation', required=True)
    for operation in ('prepare', 'attach'):
        p = sub.add_parser(operation)
        p.add_argument('plan', type=Path)
        p.add_argument('distribution', type=Path)
        p.add_argument('payload', type=Path)
        p.add_argument('--request-dir', type=Path, required=True)
        p.add_argument('--listing', type=Path, required=True)
        p.add_argument('--listing-sha256', required=True)
        p.add_argument('--approved-public-key', required=True)
        p.add_argument('--openssl', default='openssl')
        p.add_argument('--baseline', type=Path)
        p.add_argument('--changed-package')
        if operation == 'attach':
            p.add_argument('--signature', type=Path, required=True)
    try:
        print(json.dumps(produce(parser.parse_args()), indent=2))
    except (OSError, ValueError, TypeError, KeyError, AttributeError) as error:
        print(json.dumps({'status': 'REFUSED', 'error': str(error)}), file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
