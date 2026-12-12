"""Executed only inside an explicitly launched, precompiled Unreal editor worker."""
import json
import os
from pathlib import Path
import unreal


def compile_collection():
    plan = Path(os.environ['NOWORLD_DEFINITION_PLAN']).resolve(strict=True)
    receipt = Path(os.environ['NOWORLD_DEFINITION_RECEIPT']).resolve()
    if receipt.exists():
        raise FileExistsError('Native production cannot replace an existing receipt')
    result = unreal.OGNativeDefinitionCompiler.compile_collection(str(plan), str(receipt))
    success, error = result if isinstance(result, tuple) else (result, '')
    if success is not True or not receipt.is_file():
        raise RuntimeError(error or 'Native definition compilation did not publish its completed receipt')
    data = json.loads(receipt.read_text(encoding='utf-8'))
    if data.get('schema') != 'noworld.native-definitions-receipt/1':
        raise RuntimeError('Native compiler did not return its supported output contract')
    unreal.log('NOWORLD_NATIVE_DEFINITION_COLLECTION_PRODUCED=' + str(receipt))


compile_collection()
