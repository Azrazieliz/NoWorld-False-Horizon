#!/usr/bin/env python3
"""Read-only package preflight. Kit-side policy, not the native installation authority."""
import argparse
import hashlib
import json
import re
import sys
import uuid
from pathlib import Path, PurePosixPath
from cooked_registry_contract import REGISTRY_SUFFIX, registry_logical_path, validate_registry_binding,validate_pak_input_binding

PIN = '7cccfc9104758ff912743d5ec568b2a387abea3a'
PREFIX = '/Game/NoWorld/Packages/'
EXT = {'.uasset', '.umap', '.uexp', '.ubulk', '.uptnl'}
ID = re.compile(r'[a-z0-9_./-]+:[a-z0-9_./-]+\Z')
SHA = re.compile(r'[0-9a-f]{64}\Z')
OBJ = re.compile(r'(/Game/(?:[A-Za-z0-9_]+/)*[A-Za-z0-9_]+)\.([A-Za-z0-9_]+)\Z')
class Rejected(ValueError): pass

def require(cond, msg):
    if not cond: raise Rejected(msg)

def unique_pairs(pairs):
    out = {}
    for key, value in pairs:
        require(key not in out, f'duplicate JSON key: {key}')
        out[key] = value
    return out

def decode_json(raw):
    return json.loads(raw.decode('utf-8'), object_pairs_hook=unique_pairs,
                      parse_constant=lambda x: (_ for _ in ()).throw(Rejected(f'nonfinite JSON: {x}')))

def read_json(path):
    return decode_json(Path(path).read_bytes())

def read_pinned_json(path, expected, message):
    # A second filesystem read is not evidence for the document just parsed.
    raw=Path(path).read_bytes()
    require(sha(expected) and hashlib.sha256(raw).hexdigest()==expected,message)
    return decode_json(raw)

def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for block in iter(lambda: f.read(1024*1024), b''): h.update(block)
    return h.hexdigest()

def sha(x): return isinstance(x,str) and SHA.fullmatch(x) is not None

def cid(x): return isinstance(x,str) and ID.fullmatch(x) is not None

def integer(x, minimum=1, maximum=2147483647): return type(x) is int and minimum <= x <= maximum

def array(x, label):
    require(isinstance(x,list), f'{label} must be an array'); return x

def obj(x, label):
    require(isinstance(x,dict), f'{label} must be an object'); return x

def no_dupes(seq, label):
    seq = list(seq); require(len(seq)==len(set(seq)), f'duplicate {label}'); return seq

def safe_file(root, name):
    require(isinstance(name,str) and '\\' not in name and ':' not in name, 'invalid relative file')
    p = PurePosixPath(name)
    require(not p.is_absolute() and all(x not in ('..','.') for x in name.split('/')) and '' not in name.split('/'), 'unsafe relative file')
    root = Path(root).resolve(); q = root / p
    for part in [q, *q.parents]:
        if part == root: break
        require(not part.is_symlink(), f'symlink forbidden: {part}')
    require(q.resolve().is_relative_to(root) and q.is_file(), f'missing or escaped file: {q}')
    return q

def object_package(path, optional=False, exact_name=False, cls=False):
    require(isinstance(path,str), 'object path must be string')
    m = OBJ.fullmatch(path)
    require(m is not None, f'invalid exact /Game object path: {path}')
    package, asset = m.groups()
    if optional: require(package.startswith(PREFIX), f'outside optional namespace: {path}')
    if exact_name: require(asset==package.rsplit('/',1)[1], f'object name mismatch: {path}')
    if cls: require(asset==package.rsplit('/',1)[1]+'_C', f'generated class path mismatch: {path}')
    return package

def guid(value):
    try: return isinstance(value,str) and re.fullmatch(r'[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}',value) and uuid.UUID(value).int != 0
    except (ValueError,TypeError): return False

def manifest(data):
    """Native JSON keys recovered from ParseBundlePaths and FOGWorldRegionManifest::Parse.
    Stricter portable syntax than FPackageName; unknown metadata not treated as authority."""
    obj(data,'manifest')
    bundles=array(data.get('definition_bundles',[]),'definition_bundles')
    no_dupes(bundles,'bundle paths')
    claims = no_dupes((object_package(x,True).casefold() for x in bundles),'bundle package claims')
    regions={}
    for row in array(data.get('world_regions',[]),'world_regions'):
        obj(row,'region'); loc=row.get('location_id'); require(guid(loc),'invalid canonical location GUID')
        loc=str(uuid.UUID(loc)); require(loc not in regions,'ambiguous canonical location mapping')
        package=object_package(row.get('level'),True,True)
        require(package.casefold() not in claims,'map collides with bundle claim')
        regions[loc]=row['level']
    if 'director_first_release_content_id' in data:
        require(cid(data['director_first_release_content_id']) and (regions or bundles),
                'Director first release requires one exact content ID and valid content roots')
    return bundles,regions

def inventory(data, optional=True):
    """List of canonical Content-relative files represented as /Game/X.uasset etc."""
    files = array(data,'inventory'); seen=set(); mains={}; sidecars=[]
    for file in files:
        require(isinstance(file,str) and file.startswith('/Game/') and '\\' not in file, f'invalid inventory path: {file}')
        if file.lower().endswith(REGISTRY_SUFFIX):
            require(registry_logical_path(file.removeprefix('/Game/')) == file, f'invalid cooked registry entry: {file}')
            key=file.casefold(); require(key not in seen,f'case-insensitive file collision: {file}');seen.add(key)
            continue  # Raw registry evidence is not a native UObject package or bulk sidecar.
        p=PurePosixPath(file); stem=str(p.with_suffix(''))
        if p.suffix=='.ubulk' and stem.endswith('.m'):stem=stem[:-2]
        require(p.suffix in EXT and re.fullmatch(r'/Game/(?:[A-Za-z0-9_]+/)*[A-Za-z0-9_]+',stem), f'invalid cooked entry: {file}')
        if optional: require(file.startswith(PREFIX), f'optional pak shadows nonoptional root: {file}')
        key=file.casefold(); require(key not in seen,f'case-insensitive file collision: {file}');seen.add(key)
        if p.suffix in ('.uasset','.umap'):
            require(stem.casefold() not in mains,f'duplicate main asset: {stem}');mains[stem.casefold()]=file
        else: sidecars.append(stem.casefold())
    require(all(x in mains for x in sidecars),'orphan cooked sidecar')
    return mains

def topo(nodes, edges, label):
    order=[]; visiting=set(); done=set()
    def visit(n):
        require(n not in visiting,f'{label} dependency cycle at {n}')
        if n in done:return
        require(n in nodes,f'missing {label} dependency {n}')
        visiting.add(n)
        for d,minver in edges.get(n,[]):
            require(d in nodes,f'missing {label} dependency {d}')
            require(nodes[d]>=minver,f'outdated {label} dependency {d}')
            visit(d)
        visiting.remove(n);done.add(n);order.append(n)
    for n in nodes:visit(n)
    return order

def edge_list(rows, key, get_id, label):
    out=[]
    for row in array(rows,label):
        obj(row,label); ident=get_id(row); minimum=row.get('minimum_version')
        require(ident is not None and integer(minimum),f'invalid {label} reference')
        out.append((ident,minimum))
    no_dupes((x[0] for x in out),label);return out

def package_dependencies(rows, owner):
    """Normalize only fields authenticated/enforced by the native package receipt."""
    result=[]
    for row in array(rows,'package dependencies'):
        obj(row,'package dependency'); dep=row.get('package_id'); minimum=row.get('minimum_version')
        require(cid(dep) and dep!=owner and integer(minimum),'invalid/self package dependency')
        edge={'package_id':dep,'minimum_version':minimum}
        if 'exact_version' in row:
            require(integer(row['exact_version'],minimum),'invalid exact dependency version')
            edge['exact_version']=row['exact_version']
        if 'exact_content_hash' in row:
            value=row['exact_content_hash']
            require(isinstance(value,str) and re.fullmatch(r'sha256:[0-9a-fA-F]{64}',value),'invalid exact dependency hash')
            edge['exact_content_hash']=value.lower()
        result.append(edge)
    no_dupes((r['package_id'] for r in result),'package dependency')
    return sorted(result,key=lambda r:r['package_id'])

def dependency_transition(prior, package_id, revision, dependencies):
    """Derive a single forward graph edit from the retained artifact plan.

    The manifest still owns the new minimum/exact edges. Provider snapshots
    witness compatibility at migration, not additional permanent constraints.
    """
    previous=prior.get(package_id)
    require(previous and previous['version']<revision, 'dependency migration needs the actual preceding revision')
    old=package_dependencies(previous.get('dependencies',[]),package_id)
    new=package_dependencies(dependencies,package_id)
    require(old!=new, 'dependency migration cannot be attached to unchanged edges')
    providers=[]
    for row in new:
        target=prior.get(row['package_id'])
        require(target is not None, 'install the independent provider before changing dependency edges')
        providers.append(dict(package_id=row['package_id'],version=target['version'],
                              pak_sha256=target['sha256'],manifest_sha256=target['manifest_sha256']))
    return dict(schema='noworld.package-edges.v1',from_version=previous['version'],
                from_pak_sha256=previous['sha256'],from_manifest_sha256=previous['manifest_sha256'],
                dependencies=old,providers=providers)

def validate_dependency_transition(native,package_id,revision):
    if 'dependency_transition' not in native:
        return None
    registry=obj(native.get('cooked_registry'),'migration registry')
    record=obj(native['dependency_transition'],'dependency transition')
    require(registry.get('contract')=='cooked_registry_v2' and
            set(record)=={'schema','from_version','from_pak_sha256','from_manifest_sha256','dependencies','providers'} and
            record['schema']=='noworld.package-edges.v1' and integer(record['from_version'],1,revision-1) and
            sha(record['from_pak_sha256']) and sha(record['from_manifest_sha256']),
            'dependency migration requires strict native closure and exact predecessor provenance')
    old=package_dependencies(record['dependencies'],package_id)
    new=package_dependencies(native.get('dependencies'),package_id)
    require(old!=new and record['dependencies']==old,
            'migration predecessor must contain the complete normalized changed edge set')
    providers=array(record['providers'],'migration providers')
    require(len(providers)==len(new),'missing or extra dependency migration provider')
    for pin,edge in zip(providers,new):
        require(isinstance(pin,dict) and set(pin)=={'package_id','version','pak_sha256','manifest_sha256'} and
                pin['package_id']==edge['package_id'] and integer(pin['version'],edge['minimum_version']) and
                sha(pin['pak_sha256']) and sha(pin['manifest_sha256']) and
                edge.get('exact_version',pin['version'])==pin['version'] and
                edge.get('exact_content_hash','sha256:'+pin['pak_sha256'])=='sha256:'+pin['pak_sha256'],
                'dependency migration target does not meet its signed constraints')
    return record

def check_dependency_pins(declarations,versions,hashes):
    for rows in declarations.values():
        for edge in rows:
            dep=edge['package_id']
            if 'exact_version' in edge:
                require(versions.get(dep)==edge['exact_version'],'exact dependency revision unavailable: '+dep)
            if 'exact_content_hash' in edge:
                require('sha256:'+hashes.get(dep,'')==edge['exact_content_hash'],'exact dependency artifact unavailable: '+dep)

def content_key(row):
    system=row.get('system'); ident=row.get('id')
    return (system,ident) if isinstance(system,str) and system and cid(ident) else None

def named(values,label,nonempty=False):
    require(isinstance(values,list) and (values or not nonempty) and all(isinstance(x,str) and x and x.casefold()!='none' for x in values), f'invalid {label}')
    no_dupes((x.casefold() for x in values),label)

def check_appearance(a):
    obj(a,'appearance'); require(cid(a.get('identity_id')) and cid(a.get('version_id')), 'invalid appearance identity/version')
    require(isinstance(a.get('wardrobe_state_json_field'),str) and a['wardrobe_state_json_field'], 'wardrobe state key required')
    object_package(a.get('shared_motion_library'),exact_name=True)
    rows=array(a.get('wardrobes'),'wardrobes'); names=[x.get('wardrobe_id') for x in rows]; named(names,'wardrobes',True)
    safe={r['wardrobe_id'] for r in rows if r.get('mature_appearance') is False}
    require(a.get('safe_default_wardrobe') in safe,'invalid safe default')
    for w in rows:
        require(type(w.get('mature_appearance')) is bool and w.get('safe_privacy_fallback') in safe,'invalid privacy fallback')
        for field in ('rig_profile','anatomy_profile','outfit_profile'):
            require(isinstance(w.get(field),str) and w[field] and w[field].casefold()!='none',f'missing {field}')
        named(w.get('capabilities',[]),'capabilities')
        parts=array(w.get('parts'),'parts');require(integer(w.get('expected_part_count')) and len(parts)==w['expected_part_count'],'incorrect part count')
        named([p.get('part_id') for p in parts],'part IDs',True)
        no_dupes([object_package(p.get('mesh'),exact_name=True).casefold() for p in parts],'mesh paths')
        bypart={p['part_id']:p for p in parts}
        for p in parts:
            object_package(p.get('native_skeleton'),exact_name=True)
            bones=p.get('bone_names'); named(bones,'bone names',True); parents=array(p.get('bone_parent_indices'),'bone parents')
            require(len(parents)==len(bones) and all(type(v) is int and (v==-1 if i==0 else 0<=v<i) for i,v in enumerate(parents)),'invalid bone hierarchy')
            named(p.get('morph_targets',[]),'morph targets')
            if 'reference_local_transforms' in p:
                require(len(p['reference_local_transforms']) in (0,len(bones)),'incorrect rest transform count')
        expressions=array(w.get('expressions',[]),'expressions');named([e.get('semantic') for e in expressions],'semantics')
        for e in expressions:
            mappings=array(e.get('morphs'),'expression morphs');require(mappings,'empty expression mapping')
            keys=[]
            for m in mappings:
                part=bypart.get(m.get('part_id')); scale=m.get('scale'); morph=m.get('morph')
                require(part is not None and morph in part.get('morph_targets',[]) and type(scale) in (int,float) and -1<=scale<=1,'invalid expression mapping')
                keys.append((m['part_id'],morph))
            no_dupes(keys,'expression targets')
    return a

def validate_asterion(prov, root, release, mode):
    obj(prov,'provenance');require(prov.get('spec_sha256')=='42c47ae74ee097d78acc11ea1df98fc6637c768477fa0d8eccc6cf2e06e742b8','wrong Asterion controlling spec')
    require(isinstance(prov.get('adapter_version'),str) and prov['adapter_version'],'missing semantic adapter version')
    sources=array(prov.get('sources'),'Asterion sources');require(sources,'missing sources')
    ids=no_dupes([s.get('source_id') for s in sources],'Asterion source IDs')
    for s in sources:
        require(cid(s.get('source_id')) and isinstance(s.get('revision'),str) and s['revision'] and sha(s.get('sha256')),'invalid source pin')
        require(s.get('type') in {f'K{i:02}' for i in range(1,8)}|{f'E{i:02}' for i in range(1,10)},'unapproved Asterion derivative')
        require(digest(safe_file(root,s.get('file')))==s['sha256'],'Asterion source byte mismatch')
        if mode=='artifact': require(s.get('fixture') is False,'synthetic Asterion evidence cannot qualify a real artifact')
    links=array(prov.get('mappings'),'Asterion mappings');require(links,'missing source-to-output mapping')
    for link in links:
        require(link.get('source_id') in ids and cid(link.get('definition_id')),'unresolved Asterion provenance mapping')
        object_package(link.get('native_asset'),True)
    return links

def validate_plan(path, mode='fixture', *, return_plan=False):
    path=Path(path).resolve(); root=path.parent; plan=read_json(path)
    require(plan.get('kit_schema')==1,'unsupported kit schema')
    release=obj(plan.get('release'),'release')
    if mode=='fixture':
        require(release.get('source_commit')==PIN,'fixture release source pin mismatch')
    else:
        require(release.get('fixture') is False,'fixture release cannot qualify actual artifacts')
        require(all(isinstance(release.get(k),str) and re.fullmatch(r'[0-9a-f]{40}',release[k])
                    for k in ('source_commit','source_tree')), 'missing actual application source commit/tree')
        require(release.get('native_reference_contract') in ('cooked_registry_v1', 'cooked_registry_v2'),
                'missing current native reference contract')
    require(release.get('target_platform')=='Android_ASTC' and release.get('container_format')=='pak','wrong target/backend')
    require(release.get('engine_association')=='5.8','wrong engine association')
    require(sha(release.get('apk_sha256')) and sha(release.get('engine_build_id_sha256')) and sha(release.get('release_registry_sha256')),'missing exact baseline evidence digests')
    if mode=='artifact':
        require(release.get('fixture') is False,'fixture release cannot qualify actual artifacts')
        for field,digest_field in [('apk','apk_sha256'),('engine_build_id_file','engine_build_id_sha256'),('release_registry','release_registry_sha256')]:
            require(digest(safe_file(root,release[field]))==release[digest_field],f'baseline {field} bytes mismatch')
    base_file=safe_file(root,release['base_inventory'])
    base_files=read_pinned_json(base_file,release.get('base_inventory_sha256'),'base inventory digest mismatch')
    base=inventory(base_files,False)
    indexed_files={name.casefold():'base' for name in base_files}
    require(not any(x.startswith(PREFIX.casefold()) for x in base),'base inventory contains optional namespace')
    versions={}; p_edges={}; declarations={}; by_id={}; b_versions={}; b_edges={}; b_owner={}; d_versions={}; d_edges={}; d_owner={}; locations={}; identities={}; ownership={k:'base' for k in base}; files_by_id={}; native_refs={}; mappings_by_id={}
    definition_outputs={}
    d_observations={}
    base_bundles={}
    for item in array(plan.get('packages'),'packages'):
        p=obj(item,'package'); pid=p.get('package_id'); ver=p.get('version'); require(cid(pid) and integer(ver),'invalid package ID/version');require(pid not in versions,'multiple simultaneous revisions of one package')
        require(integer(p.get('mount_order'),0,100),'invalid mount order');versions[pid]=ver;by_id[pid]=p
        mf=safe_file(root,p['manifest'])
        native=read_pinned_json(mf,p.get('manifest_sha256'),'manifest byte hash mismatch');bundles,regions=manifest(native)
        if validate_dependency_transition(native,pid,ver) is not None:
            require(mode=='artifact' and release.get('native_reference_contract')=='cooked_registry_v2',
                    'dependency transition cannot be demonstrated by a fixture or legacy registry')
        declared=package_dependencies(native.get('dependencies',[]),pid)
        require(declared==package_dependencies(p.get('dependencies',[]),pid),'native manifest/plan dependency mismatch')
        declarations[pid]=declared
        p_edges[pid]=[(r['package_id'],r['minimum_version']) for r in declared]
        require(bundles or regions,'validation kit requires at least one real declared content root')
        file_list=read_pinned_json(safe_file(root,p['inventory']),p.get('inventory_sha256'),'inventory digest mismatch')
        mains=inventory(file_list);files_by_id[pid]=mains
        for key in mains:
            require(key not in ownership,f'native package collision with {ownership.get(key)}: {key}');ownership[key]=pid
        for name in file_list:
            key=name.casefold()
            require(key not in indexed_files,f'complete indexed-file collision with {indexed_files.get(key)}: {name}')
            indexed_files[key]=pid
        for loc,level in regions.items():
            require(loc not in locations,'multiple installed packages claim same location'); locations[loc]=pid
            key=object_package(level,True,True).casefold();require(mains.get(key,'').endswith('.umap'),'declared map absent from package inventory')
        for path_ in bundles:
            key=object_package(path_,True).casefold();require(mains.get(key,'').endswith('.uasset'),'declared bundle absent from package inventory')
        require(p.get('release_apk_sha256')==release['apk_sha256'] and p.get('release_registry_sha256')==release['release_registry_sha256'] and p.get('engine_build_id_sha256')==release['engine_build_id_sha256'],'package baseline drift')
        require(sha(p.get('sha256')),'missing artifact digest')
        artifact=safe_file(root,p['artifact']);require(digest(artifact)==p['sha256'],'artifact byte mismatch')
        if mode=='artifact':
            require(p.get('fixture') is False and artifact.suffix.lower()=='.pak','real standalone Pak required')
            require(not any(artifact.with_suffix(e).exists() for e in ('.utoc','.ucas')),'IoStore companion unsupported')
            report=read_pinned_json(safe_file(root,p['pak_verification']),p.get('pak_verification_sha256'),
                'Pak verification report digest mismatch')
            require(report.get('status')=='UNREALPAK_LIST_AND_TEST_PASSED' and report.get('sha256')==p['sha256'] and report.get('files')==file_list,'actual Pak verification report missing or mismatched')
            # Check the real registry source and complete packing input receipt
            # against the same manifest the native runtime authenticates.
            registry_file=safe_file(root,p['cooked_registry_file'])
            require(registry_file.name.endswith(REGISTRY_SUFFIX),'expected cooked registry evidence file')
            input_receipt=read_pinned_json(safe_file(root,p['cooked_input_receipt']),
                p.get('cooked_input_receipt_sha256'),'cooked input receipt digest mismatch')
            validate_pak_input_binding(report,p['cooked_input_receipt_sha256'])
            validate_registry_binding(native,file_list,release['release_registry_sha256'],
                                      digest(registry_file),registry_file.stat().st_size,input_receipt)
            registry = native['cooked_registry']
            if release['native_reference_contract'] == 'cooked_registry_v2':
                require(set(registry) == {'path','sha256','base_sha256','contract'} and
                        registry['contract'] == 'cooked_registry_v2',
                        'strict base graph admission must be bound by the exact signed package manifest')
            else:
                require('contract' not in registry, 'a versioned runtime graph must match its exact release contract')
        else: require(p.get('fixture') is True,'fixture mode cannot validate a real package as fixture')
        descriptors=read_pinned_json(safe_file(root,p['definitions']),p.get('definitions_sha256'),'definition descriptor hash mismatch')
        bundle_rows=[obj(row,'bundle descriptor') for row in array(descriptors.get('bundles'),'bundle descriptors')]
        descriptor_paths=[]
        for row in bundle_rows:
            asset=row.get('asset')
            require(isinstance(asset,str),'invalid bundle descriptor asset')
            object_package(asset)
            descriptor_paths.append(asset)
        require(set(bundles)==set(no_dupes(descriptor_paths,'bundle descriptor asset')),'bundle descriptor coverage mismatch')
        refs=native_refs[pid]=set()
        definitions_to_validate=[(row,pid) for row in bundle_rows]
        for b in array(descriptors.get('base_bundles',[]),'base bundle descriptors'):
            b=obj(b,'base bundle descriptor'); bid=b.get('bundle_id')
            require(cid(bid) and object_package(b['asset']).casefold() in base,
                    'external base bundle is absent from the pinned release inventory')
            if bid in base_bundles:
                require(base_bundles[bid]==b,'conflicting projections of a base release bundle')
            else:
                base_bundles[bid]=b
                definitions_to_validate.append((b,'base'))
        for b,owner in definitions_to_validate:
            bid=b.get('bundle_id');require(cid(bid) and integer(b.get('version')) and bid not in b_versions,'invalid/colliding bundle ID')
            b_versions[bid]=b['version'];b_owner[bid]=owner;b_edges[bid]=edge_list(b.get('dependencies',[]),'bundle_id',lambda r:r.get('bundle_id') if cid(r.get('bundle_id')) else None,'bundle')
            bundle_refs=native_refs.setdefault(owner,set())
            for d in array(b.get('assets'),'definition assets'):
                key=content_key(d);require(key and integer(d.get('version')) and key not in d_versions,'duplicate/invalid definition key')
                d_versions[key]=d['version'];d_owner[key]=owner;d_edges[key]=edge_list(d.get('dependencies',[]),'definition',content_key,'definition')
                # Runtime field observations require exact source ownership and
                # availability but are not construction-order dependencies.
                d_observations[key]=edge_list(d.get('observed_dependencies',[]),'definition',content_key,'observed definition')
                asset=d['asset']
                bundle_refs.add(asset);fields=obj(d.get('fields',{}),'definition fields')
                # A published native UObject may have legitimate distinct
                # definition aliases. Bind the output to the authored exact
                # asset reference and one of its actual Definition IDs.
                package_key=object_package(asset).casefold()
                require(owner!='base' or package_key in base,'external base definition is absent from the pinned release inventory')
                if owner!='base':
                    definition_outputs.setdefault(package_key,set()).add((asset,key[1]))
                if key[0]=='character_visual':
                    require(d.get('class')=='OGGate12CharacterVisualCatalog','wrong visual catalog class')
                    entries=array(fields.get('entries'),'visual entries');require(len(entries)==1,'visual definition must have exactly one entry'); e=entries[0]
                    require(cid(e.get('identity_id')) and e.get('version_id')==key[1],'visual identity/version mismatch')
                    require(identities.setdefault(key[1],e['identity_id'])==e['identity_id'],'cross-definition exact Identity mismatch')
                    for field in ('original_artwork_2d','approved_sfw_artwork_2d','genuine_character_preview_class','approved_world_playable_class'):
                        if e.get(field):
                            object_package(e[field],cls=field.endswith('class'));bundle_refs.add(e[field])
                if key[0]=='appearance':
                    require(d.get('class')=='OGCharacterAppearanceDefinition','wrong appearance class');a=check_appearance(fields);require(a['version_id']==key[1],'appearance version mismatch');bundle_refs.add(a['shared_motion_library']);require(identities.setdefault(key[1],a['identity_id'])==a['identity_id'],'cross-definition exact Identity mismatch')
                    for w in a['wardrobes']:
                        for part in w['parts']:bundle_refs.update((part['mesh'],part['native_skeleton']))
                for r in array(d.get('native_references',[]),'direct native references'):bundle_refs.add(r)
            # Catalog fragments must actually be registered engine systems; do not infer support offline.
            for c in array(b.get('catalogs',[]),'catalog fragments'):
                require(isinstance(c.get('system'),str) and isinstance(c.get('json'),str),'invalid catalog fragment');obj(json.loads(c['json'],object_pairs_hook=unique_pairs),'catalog JSON')
        graph=read_pinned_json(safe_file(root,p['asset_graph']),p.get('asset_graph_sha256'),'asset graph digest mismatch')
        # Export must cover every cooked main package. Verify all declared refs, including transitive native dependencies.
        require(isinstance(graph,dict) and len(graph)==len(mains) and set(k.casefold() for k in graph)==set(mains),'asset graph does not cover every cooked main package')
        for k, dependencies in graph.items():
            require(k.startswith(PREFIX) and k.casefold() in mains,'graph contains unowned package')
            for dependency in array(dependencies,'asset graph dependencies'):
                require(isinstance(dependency,str) and dependency.startswith('/Game/'),'graph dependency outside /Game; list engine/script imports separately in native audit')
                refs.add(dependency+'.'+dependency.rsplit('/',1)[1])
        provenance=read_pinned_json(safe_file(root,p['provenance']),p.get('provenance_sha256'),'provenance digest mismatch')
        mappings_by_id[pid]=validate_asterion(provenance,root,release,mode)
    require(versions,'empty package set')
    order=topo(versions,p_edges,'package');topo(b_versions,b_edges,'bundle');topo(d_versions,d_edges,'definition')
    for edges in d_observations.values():
        for target,minimum in edges:
            require(target in d_versions and d_versions[target]>=minimum,'missing or outdated observed definition')
    check_dependency_pins(declarations,versions,{pid:row['sha256'] for pid,row in by_id.items()})
    closure={'base':{'base'}}
    for pid in order:
        closure[pid]={pid,'base'}
        for dep,_ in p_edges[pid]:closure[pid]|=closure[dep]
    for nodes,edges,owners in [(b_versions,b_edges,b_owner),(d_versions,d_edges,d_owner),(d_versions,d_observations,d_owner)]:
        for n in nodes:
            for dep,_ in edges[n]:require(owners[dep] in closure[owners[n]],'definition/bundle dependency owner outside package closure')
    for pid,refs in native_refs.items():
        for ref in refs:
            owner=ownership.get(object_package(ref).casefold());require(owner in closure[pid],f'unresolved or undeclared asset owner for {pid}: {ref}')
        for mapping in mappings_by_id.get(pid,[]):
            key=object_package(mapping['native_asset'],True).casefold();require(ownership.get(key)==pid,'provenance output not owned by package')
            published=definition_outputs.get(key)
            if published:
                require((mapping['native_asset'], mapping['definition_id']) in published,
                        'Asterion provenance differs from the published definition')
            # A territory/domain or other owned native asset absent from the
            # definition library can still have authored output provenance.
    result={'status':'OFFLINE_FIXTURE_PREFLIGHT_PASS' if mode=='fixture' else 'OFFLINE_ARTIFACT_PREFLIGHT_PASS_NOT_NATIVE_ADMISSION', 'source_commit':release['source_commit'],'source_tree':release.get('source_tree'),'packages':versions,'dependency_order':order,'location_claims':locations,'native_packages':len(ownership),'native_admission_verified':False,'android_verified':False}
    return (result,plan) if return_plan else result

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('plan',type=Path);ap.add_argument('--mode',choices=['fixture','artifact'],default='fixture');args=ap.parse_args()
    try: print(json.dumps(validate_plan(args.plan,args.mode),indent=2));return 0
    except (Rejected,OSError,ValueError,TypeError,KeyError,AttributeError) as e: print(json.dumps({'status':'REJECTED','error':str(e)}),file=sys.stderr);return 2
if __name__=='__main__': raise SystemExit(main())
