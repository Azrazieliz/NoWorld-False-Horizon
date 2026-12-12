#!/usr/bin/env python3
"""Immutable signing request and signed distribution for a real produced collection.

No production signing, key access, device installation, or runtime admission.
The externally authorized signer supplies exactly one raw signature per payload.
"""
import argparse
import hashlib
import json
import sys
from pathlib import Path

from authenticated_delivery import payload_from_validated_plan, seal_payload, write_new
from compare_revisions import compare_plans
from seal_artifact_plan import publish_new_json
from validate import digest, read_json, require, safe_file, sha, validate_plan


def reviewed_request(plan_path, baseline=None, changed=None):
    plan_path=Path(plan_path).resolve(strict=True)
    plan_hash=digest(plan_path)
    require(bool(baseline)==bool(changed),'baseline and changed package are required together')
    prior_hash=None
    previous=None
    if baseline:
        baseline=Path(baseline).resolve(strict=True)
        prior_hash=digest(baseline)
        result,prior,plan=compare_plans(baseline,plan_path,changed,'artifact',return_plans=True)
        previous=next((p for p in prior['packages'] if p['package_id']==changed),None)
        order=[changed]
        unchanged=result['untouched_packages']
    else:
        result,plan=validate_plan(plan_path,'artifact',return_plan=True)
        order=result['dependency_order']
        unchanged=[]
    by_id={p['package_id']:p for p in plan['packages']}
    payloads={}
    rows=[]
    for number,pid in enumerate(order,1):
        row=by_id[pid]
        key=f'{number:04d}'
        raw=payload_from_validated_plan(plan_path,plan,pid,previous=previous if changed else None)
        payloads[key]=raw
        rows.append(dict(package_id=pid,version=row['version'],pak_sha256=row['sha256'],
                         manifest_sha256=row['manifest_sha256'],dependencies=row['dependencies'],
                         payload=f'{key}.payload.json',signature=f'{key}.signature.bin',
                         folder=f'packages/{key}',payload_sha256=hashlib.sha256(raw).hexdigest()))
    require(digest(plan_path)==plan_hash and (baseline is None or digest(baseline)==prior_hash),
            'artifact plan changed during signing preparation')
    release=plan['release']
    request=dict(schema='noworld.collection-signing-request.v1',
                 operation='compatible_single_package_change' if changed else 'initial_collection',
                 artifact_plan_sha256=plan_hash,baseline_plan_sha256=prior_hash,
                 unchanged_packages=unchanged,source_commit=release['source_commit'],
                 source_tree=release['source_tree'],base_apk_sha256=release['apk_sha256'],
                 base_registry_sha256=release['release_registry_sha256'],packages=rows)
    return request,payloads,by_id


def prepare(plan,output,baseline=None,changed=None):
    request,payloads,_=reviewed_request(plan,baseline,changed)
    output=Path(output)
    output.mkdir(parents=True,exist_ok=False)
    for row in request['packages']:
        key=row['folder'].rsplit('/',1)[1]
        write_new(output/row['payload'],payloads[key])
    publish_new_json(request,output/'request.json')
    return {'status':'UNSIGNED_COLLECTION_REQUEST_READY','path':str(output),
            'package_count':len(request['packages']),'production_signing_performed':False}


def copy_verified(source,destination,expected):
    require(sha(expected),'exact Pak digest required')
    h=hashlib.sha256()
    with Path(source).open('rb') as src,Path(destination).open('xb') as dst:
        for block in iter(lambda:src.read(1024*1024),b''):
            dst.write(block);h.update(block)
    require(h.hexdigest()==expected and digest(destination)==expected,'copied Pak differs from reviewed bytes')


def publish(plan,request_dir,signature_dir,output,approved_key,baseline=None,changed=None,openssl='openssl'):
    require(sha(approved_key),'independently approved Ed25519 public key required')
    request,payloads,by_id=reviewed_request(plan,baseline,changed)
    original=safe_file(request_dir,'request.json')
    require(read_json(original)==request,'signing request does not match independently revalidated artifact plan')
    original_hash=digest(original)
    root=Path(plan).resolve(strict=True).parent
    signed=[]
    # Verify every requested signature and payload before creating distribution output.
    for row in request['packages']:
        key=row['folder'].rsplit('/',1)[1]
        prepared=safe_file(request_dir,row['payload']).read_bytes()
        require(prepared==payloads[key],'prepared payload changed: '+row['package_id'])
        sig=safe_file(signature_dir,row['signature']).read_bytes()
        envelope=seal_payload(prepared,approved_key,sig,openssl)
        raw=json.dumps(envelope,ensure_ascii=True,separators=(',',':'),sort_keys=True).encode('ascii')
        source=safe_file(root,by_id[row['package_id']]['artifact'])
        signed.append((row,source,raw))
    require(digest(original)==original_hash,'signing request changed during verification')
    output=Path(output)
    output.mkdir(parents=True,exist_ok=False)
    published=[]
    for row,source,raw in signed:
        folder=output/row['folder']
        folder.mkdir(parents=True,exist_ok=False)
        copy_verified(source,folder/'content.pak',row['pak_sha256'])
        write_new(folder/'delivery.json',raw)
        published.append(dict(row,pak=row['folder']+'/content.pak',delivery=row['folder']+'/delivery.json',
                              delivery_sha256=hashlib.sha256(raw).hexdigest()))
    require(digest(plan)==request['artifact_plan_sha256'] and
            (baseline is None or digest(baseline)==request['baseline_plan_sha256']),
            'reviewed artifact plan changed during distribution publication')
    require(all(digest(safe_file(output,row['pak']))==row['pak_sha256'] and
                digest(safe_file(output,row['delivery']))==row['delivery_sha256'] for row in published),
            'distribution bytes changed before publication')
    # No index exists until all exact signed envelopes and copied Paks are complete.
    index=dict(request,schema='noworld.signed-collection.v1',packages=published,
               request_sha256=original_hash,approved_public_key=approved_key,
               native_admission_verified=False,production_signing_performed=False)
    publish_new_json(index,output/'delivery_index.json')
    return {'status':'SIGNED_DISTRIBUTION_PUBLISHED_NOT_NATIVE_ADMISSION','path':str(output),
            'package_count':len(published),'index_sha256':digest(output/'delivery_index.json'),
            'production_signing_performed':False}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    sub=parser.add_subparsers(dest='operation',required=True)
    for operation in ('prepare','publish'):
        p=sub.add_parser(operation)
        p.add_argument('plan',type=Path)
        p.add_argument('output',type=Path)
        p.add_argument('--baseline',type=Path)
        p.add_argument('--changed-package')
        if operation=='publish':
            p.add_argument('--request-dir',required=True,type=Path)
            p.add_argument('--signature-dir',required=True,type=Path)
            p.add_argument('--approved-public-key',required=True)
            p.add_argument('--openssl',default='openssl')
    args=parser.parse_args()
    try:
        if args.operation=='prepare':
            result=prepare(args.plan,args.output,args.baseline,args.changed_package)
        else:
            result=publish(args.plan,args.request_dir,args.signature_dir,args.output,args.approved_public_key,
                           args.baseline,args.changed_package,args.openssl)
        print(json.dumps(result,indent=2));return 0
    except (OSError,ValueError,TypeError,KeyError,AttributeError) as error:
        print(json.dumps({'status':'REFUSED','error':str(error)}),file=sys.stderr);return 2

if __name__=='__main__': raise SystemExit(main())
