"""Byte-level preflight for the native cooked registry admission contract.

This never parses Unreal registry data or grants native admission.
"""
import re

REGISTRY_SUFFIX = '.assetregistry.bin'
_REGISTRY_PATH = re.compile(r'NoWorld/Packages/(?:[A-Za-z0-9_]+/)*[A-Za-z0-9_]+\.assetregistry\.bin\Z')
_SHA256 = re.compile(r'[0-9a-fA-F]{64}\Z')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def registry_logical_path(relative):
    require(isinstance(relative, str) and _REGISTRY_PATH.fullmatch(relative),
            'invalid Content-relative cooked registry path')
    return '/Game/' + relative


def validate_pak_input_binding(report, receipt_sha256):
    """The verifier and the sealed plan must name the same exact input ledger."""
    require(isinstance(receipt_sha256, str) and _SHA256.fullmatch(receipt_sha256)
            and report.get('cooked_input_receipt_sha256') == receipt_sha256,
            'Pak verification report does not bind the exact cooked input receipt')


def validate_registry_binding(manifest, inventory, base_sha256, registry_sha256,
                              registry_size, cooked_inputs):
    """Validate the exact evidence joining a registry to a Pak input and base.

    Digests/size must be measured from the selected local files by the caller.
    Cook input receipts are evidence, not proof of actual Pak byte membership;
    native admission verifies the mounted file against the trusted digest.
    """
    row = manifest.get('cooked_registry')
    require(isinstance(row, dict), 'missing cooked_registry evidence in native manifest')
    logical = registry_logical_path(row.get('path'))
    for key in ('sha256', 'base_sha256'):
        require(isinstance(row.get(key), str) and _SHA256.fullmatch(row[key]),
                'invalid cooked registry digest: ' + key)
    require(row['base_sha256'].lower() == base_sha256,
            'cooked registry base release digest mismatch')
    require(row['sha256'].lower() == registry_sha256,
            'cooked registry source byte mismatch')
    require(type(registry_size) is int and registry_size > 0,
            'empty cooked registry input')
    require([p for p in inventory if p.lower().endswith(REGISTRY_SUFFIX)] == [logical],
            'exact cooked registry must be the sole registry in its package inventory')
    require(isinstance(cooked_inputs, list) and all(isinstance(item, dict) for item in cooked_inputs),
            'invalid cooked input receipt')
    names = [item.get('file') for item in cooked_inputs]
    require(all(isinstance(name, str) for name in names) and len(names) == len(set(names))
            and set(names) == set(inventory), 'cooked input receipt does not cover the exact inventory')
    for item in cooked_inputs:
        require(isinstance(item.get('sha256'),str) and _SHA256.fullmatch(item['sha256'])
                and type(item.get('size')) is int and item['size']>0,
                'invalid cooked input byte evidence')
    match = next(item for item in cooked_inputs if item['file'] == logical)
    require(match.get('sha256') == registry_sha256 and type(match.get('size')) is int
            and match['size'] == registry_size, 'cooked registry differs from Pak input receipt')
    return logical
