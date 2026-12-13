"""Verify the actual current Unreal automation report; never starts Unreal."""
import argparse
import json
import sys
from pathlib import Path

KIT_SCRIPTS=Path(__file__).resolve().parents[1]/'content_validation'/'scripts'
sys.path.insert(0,str(KIT_SCRIPTS))
from native_tests import NAMES as CONTENT_NAMES
sys.path.insert(0,str(Path(__file__).resolve().parents[2]))
from unreal_module_preflight import (editor_inventory, load_tracked_sources, strict_json,
                                     unresolved_editor_inventory)

NAMES = [*CONTENT_NAMES, "OfflineGame.Intelligence.NativeHost.InputAdmission",
         "OfflineGame.Intelligence.NativeHost.SourceCache",
         "OfflineGame.Persistence.WorldConnectionAdmission",
         "OfflineGame.Runtime.OptionalPackages.NativeMountAndAssetPublicationBoundary"]

def verify(report, required=NAMES, inventory=None):
    data=strict_json(Path(report).read_text(encoding='utf-8-sig'))
    if not isinstance(data,dict) or not isinstance(data.get('tests'),list):
        raise ValueError('Native report has no tests array')
    observed={}
    for row in data['tests']:
        if not isinstance(row,dict):
            raise ValueError('Malformed native test row')
        name=row.get('fullTestPath',row.get('testDisplayName'))
        if not isinstance(name,str) or not name or name in observed:
            raise ValueError(f'Unnamed or duplicate native test row: {name}')
        observed[name]=row.get('state')
    required=set(required)
    if inventory is not None:
        required.update(entry['name'] for entry in inventory['simple'])
        unresolved = unresolved_editor_inventory(inventory)
        if unresolved:
            raise ValueError(f'Unresolved native automation registrations: {unresolved}')
    missing=sorted(required-set(observed))
    if missing:
        raise ValueError(f'Missing required native tests: {missing}')
    if inventory is not None:
        missing_complex=[entry['name'] for entry in inventory['complex']
                         if not any(name==entry['name'] or name.startswith(entry['name']+'.')
                                    for name in observed)]
        if missing_complex:
            raise ValueError(f'Missing editor complex automation registrations: {missing_complex}')
    failures={name:state for name,state in observed.items() if state!='Success'}
    if failures:
        raise ValueError(f'Unsuccessful native test rows: {failures}')
    result={'status':'NATIVE_REPORT_PASS','required':len(required),'reported':len(observed)}
    if inventory is not None:
        result.update(editor_simple_required=len(inventory['simple']),
                      editor_complex_registrations=len(inventory['complex']),
                      other_or_unresolved_registrations=inventory['other'],
                      dynamic_complex_case_completeness='not_inferred_from_literal_source')
    return result

if __name__=='__main__':
    try:
        parser=argparse.ArgumentParser(description=__doc__)
        parser.add_argument('report',type=Path)
        parser.add_argument('--root',type=Path,required=True,
                            help='exact committed project checkout used for the native build')
        args=parser.parse_args()
        sources=load_tracked_sources(args.root.resolve())
        if not sources:
            raise ValueError('No tracked native source inventory for this build')
        inventory=editor_inventory(sources)
        if not inventory['simple'] and not inventory['complex']:
            raise ValueError('No eligible literal editor automation registrations')
        print(json.dumps(verify(args.report,inventory=inventory),indent=2))
    except (OSError,ValueError) as error:
        print(f'NATIVE_REPORT_NOT_PASSED: {error}',file=sys.stderr)
        sys.exit(2)
