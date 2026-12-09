"""Optional Unreal Editor Python export. UNEXECUTED in this environment.
Set NOWORLD_KIT_INVENTORY, NOWORLD_KIT_GRAPH, NOWORLD_KIT_EXTERNAL_IMPORTS.
Only run in a disposable editor project using matching UE 5.8.
"""
import json,os
from pathlib import Path,PurePosixPath
import unreal

inv=Path(os.environ['NOWORLD_KIT_INVENTORY']);out=Path(os.environ['NOWORLD_KIT_GRAPH']);other=Path(os.environ['NOWORLD_KIT_EXTERNAL_IMPORTS'])
if out.exists() or other.exists() or out.resolve()==other.resolve():raise RuntimeError('Output must be new')
files=json.loads(inv.read_text(encoding='utf-8'));packages=sorted({str(PurePosixPath(x).with_suffix('')) for x in files if PurePosixPath(x).suffix in ('.uasset','.umap')})
registry=unreal.AssetRegistryHelpers.get_asset_registry()
registry.wait_for_completion()
options=unreal.AssetRegistryDependencyOptions(include_soft_package_references=True,include_hard_package_references=True,include_searchable_names=False,include_soft_management_references=True,include_hard_management_references=True)
graph={};external={}
for package in packages:
    assets=registry.get_assets_by_package_name(unreal.Name(package))
    if not assets:raise RuntimeError('No source asset registry entry for '+package)
    refs=registry.get_dependencies(unreal.Name(package),options)
    if refs is None:raise RuntimeError('No dependency information for '+package)
    deps=sorted(set(str(x) for x in refs if str(x)!=package));graph[package]=[x for x in deps if x.startswith('/Game/')];external[package]=[x for x in deps if not x.startswith('/Game/')]
for path,data in ((out,graph),(other,external)):
    with path.open('x',encoding='utf-8') as f:json.dump(data,f,indent=2);f.write('\n')
unreal.log('NoWorld kit: source asset registry graph exported. Review non-Game imports, actual cooked references and dynamic paths before qualification.')
