"""Executed only inside an explicitly launched, precompiled Unreal editor worker."""
import hashlib
import json
import os
import sys
from pathlib import Path
import unreal

sys.path.insert(0, str(Path(__file__).resolve().parent))
from native_production_lock import claim_authorized_worker


def compile_collection():
    plan = Path(os.environ['NOWORLD_DEFINITION_PLAN']).resolve(strict=True)
    receipt = Path(os.environ['NOWORLD_DEFINITION_RECEIPT']).absolute()
    project = Path(os.environ['NOWORLD_DEFINITION_PROJECT']).resolve(strict=True)
    plan_bytes = plan.read_bytes()
    if hashlib.sha256(plan_bytes).hexdigest() != os.environ['NOWORLD_DEFINITION_PLAN_SHA256']:
        raise ValueError('Native source plan changed before Editor admission')
    scope = json.loads(plan_bytes.decode('utf-8-sig'))['output_root']
    with claim_authorized_worker(project, scope, os.environ.get('NOWORLD_NATIVE_WORKER_TOKEN')):
        if receipt.exists() or receipt.is_symlink() or receipt.parent.resolve() != receipt.parent:
            raise FileExistsError('Native production cannot replace or redirect an existing receipt')
        result = unreal.OGNativeDefinitionCompiler.compile_collection(str(plan), str(receipt))
        success, error = result if isinstance(result, tuple) else (result, '')
        if success is not True or not receipt.is_file():
            raise RuntimeError(error or 'Native definition compilation did not publish its completed receipt')
        data = json.loads(receipt.read_text(encoding='utf-8'))
        if data.get('schema') != 'noworld.native-definitions-receipt/1':
            raise RuntimeError('Native compiler did not return its supported output contract')
        unreal.log('NOWORLD_NATIVE_DEFINITION_COLLECTION_PRODUCED=' + str(receipt))


compile_collection()
