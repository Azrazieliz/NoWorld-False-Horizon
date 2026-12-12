"""Verify the actual current Unreal automation report; never starts Unreal."""
import json
import sys
from pathlib import Path

KIT_SCRIPTS=Path(__file__).resolve().parents[1]/'content_validation'/'scripts'
sys.path.insert(0,str(KIT_SCRIPTS))
from native_tests import NAMES as CONTENT_NAMES

NAMES = [*CONTENT_NAMES, "OfflineGame.Intelligence.NativeHost.InputAdmission",
         "OfflineGame.Intelligence.NativeHost.SourceCache",
         "OfflineGame.Persistence.WorldConnectionAdmission",
         "OfflineGame.Runtime.OptionalPackages.NativeMountAndAssetPublicationBoundary"]

def verify(report, required=NAMES):
    data=json.loads(Path(report).read_text(encoding='utf-8-sig'))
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
    missing=sorted(set(required)-set(observed))
    if missing:
        raise ValueError(f'Missing required native tests: {missing}')
    failures={name:state for name,state in observed.items() if state!='Success'}
    if failures:
        raise ValueError(f'Unsuccessful native test rows: {failures}')
    return {'status':'NATIVE_REPORT_PASS','required':len(required),'reported':len(observed)}

if __name__=='__main__':
    try:
        if len(sys.argv)!=2:
            raise ValueError('Provide exactly one actual automation index.json')
        print(json.dumps(verify(sys.argv[1]),indent=2))
    except (OSError,ValueError) as error:
        print(f'NATIVE_REPORT_NOT_PASSED: {error}',file=sys.stderr)
        sys.exit(2)
