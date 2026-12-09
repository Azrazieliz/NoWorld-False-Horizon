#!/usr/bin/env python3
"""Generate synthetic byte fixtures. Never create an installable receipt or Pak."""
import json, hashlib, sys
from pathlib import Path
from validate import PIN,digest
ROOT=Path(__file__).resolve().parents[1]/'fixtures'
SPEC='42c47ae74ee097d78acc11ea1df98fc6637c768477fa0d8eccc6cf2e06e742b8'
LOC='62db5fe8-7124-4f90-b65c-c79fa84683ca'
CID='kit:character.orion'; VID='kit:character.orion.base'
CHAR='kit:package.orion'; WORLD='kit:package.terrace'; SHARED='kit:package.motion'

def write(path,value):
    p=ROOT/path;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(value,indent=2,sort_keys=True)+'\n',encoding='utf-8');return path.as_posix()
def hashfile(path):return digest(ROOT/path)
def u(p):return p+'.'+p.rsplit('/',1)[1]
def entry(system,id,ver,asset,cl,fields,dependencies=()):return dict(system=system,id=id,version=ver,asset=u(asset),**{'class':cl},fields=fields,dependencies=list(dependencies))
def build(kind,ver,release):
    sub=Path(kind)/f'v{ver}';base='/Game/NoWorld/Packages/Validation/'+kind.title();bundle=base+'/Bundle';native={}
    if kind=='shared':
        pid=SHARED; motion=base+'/Motion'; assets=[entry('motion','kit:motion.shared',1,motion,'OGSharedMotionLibrary',{})]; deps=[]; bdeps=[]; regions=[];native={bundle:[motion],motion:[]};source_type='K06';definition='kit:motion.shared';out=u(motion)
    elif kind=='character':
        pid=CHAR; vis=base+'/Visual'; app=base+'/Appearance';mesh=base+'/Body';skel=base+'/Skeleton';portrait=base+'/Portrait';preview=base+'/Preview';pawn=base+'/Pawn';motion='/Game/NoWorld/Packages/Validation/Shared/Motion';
        visual=dict(identity_id=CID,version_id=VID,original_artwork_2d=u(portrait),approved_sfw_artwork_2d=u(portrait),genuine_character_preview_class=u(preview)+'_C',approved_world_playable_class=u(pawn)+'_C',wardrobe_state_json_field='wardrobe',approved_wardrobe_choices=['field'])
        appearance=dict(identity_id=CID,version_id=VID,wardrobe_state_json_field='wardrobe',safe_default_wardrobe='field',shared_motion_library=u(motion),wardrobes=[dict(wardrobe_id='field',expected_part_count=1,mature_appearance=False,safe_privacy_fallback='field',rig_profile='orion_rig',anatomy_profile='orion_anatomy',outfit_profile='field',capabilities=['walk'],parts=[dict(part_id='body',mesh=u(mesh),native_skeleton=u(skel),bone_names=['root','pelvis'],bone_parent_indices=[-1,0],morph_targets=['smile'])],expressions=[dict(semantic='smile',morphs=[dict(part_id='body',morph='smile',scale=1.0)])])])
        assets=[entry('character_visual',VID,ver,vis,'OGGate12CharacterVisualCatalog',dict(entries=[visual])),entry('appearance',VID,ver,app,'OGCharacterAppearanceDefinition',appearance,[dict(system='motion',id='kit:motion.shared',minimum_version=1)])]
        deps=[dict(package_id=SHARED,minimum_version=1)];bdeps=[dict(bundle_id='kit:bundle.shared',minimum_version=1)];regions=[];native={bundle:[vis,app],vis:[portrait,preview,pawn],app:[mesh,skel,motion],mesh:[skel],skel:[],portrait:[],preview:[mesh],pawn:[mesh]};source_type='K01';definition=VID;out=u(app)
    else:
        pid=WORLD;level=base+'/Terrace';material=base+'/Ground';deps=[];bdeps=[];regions=[dict(location_id=LOC,level=u(level))];assets=[];native={level:[material],material:[]};source_type='K02';definition='kit:territory.terrace';out=u(level)
    bundles=[u(bundle)] if assets else []
    mf=write(sub/'manifest.json',dict(definition_bundles=bundles,world_regions=regions,dependencies=deps));defs=write(sub/'definitions.json',dict(bundles=[dict(asset=u(bundle),bundle_id='kit:bundle.'+kind,version=ver,dependencies=bdeps,assets=assets,catalogs=[])] if assets else []));graph=write(sub/'asset_graph.json',native)
    files=sorted(k+('.umap' if kind=='territory' and k.endswith('/Terrace') else '.uasset') for k in native)
    inv=write(sub/'inventory.json',files)
    src=write(sub/'synthetic_source.json',dict(fixture=True,type=source_type,revision=f'fixture-{ver}',description='Synthetic stand-in for an Asterion source; NOT a native Asterion file or competence result.'))
    prov=write(sub/'asterion_provenance.json',dict(spec_sha256=SPEC,adapter_version='kit.synthetic.1',sources=[dict(source_id='kit:source.'+kind,type=source_type,revision=f'fixture-{ver}',sha256=hashfile(src),file=src,fixture=True)],mappings=[dict(source_id='kit:source.'+kind,definition_id=definition,native_asset=out)]))
    artifact=sub/'mock_payload.bin'; (ROOT/artifact).write_bytes(f'NOT A PAK: NoWorld synthetic {kind} version {ver}\n'.encode())
    return dict(package_id=pid,version=ver,mount_order=0,dependencies=deps,fixture=True,artifact=artifact.as_posix(),sha256=hashfile(artifact),manifest=mf,manifest_sha256=hashfile(mf),definitions=defs,definitions_sha256=hashfile(defs),asset_graph=graph,asset_graph_sha256=hashfile(graph),inventory=inv,inventory_sha256=hashfile(inv),provenance=prov,provenance_sha256=hashfile(prov),release_apk_sha256=release['apk_sha256'],release_registry_sha256=release['release_registry_sha256'],engine_build_id_sha256=release['engine_build_id_sha256'])

def main():
    ROOT.mkdir(exist_ok=True)
    base=write(Path('base_inventory.json'),['/Game/NoWorld/Definitions/ExistingBase.uasset','/Game/NoWorld/Animation/ExistingShared.uasset'])
    release=dict(fixture=True,source_commit=PIN,target_platform='Android_ASTC',container_format='pak',engine_association='5.8',apk_sha256=hashlib.sha256(b'synthetic apk identity').hexdigest(),engine_build_id_sha256=hashlib.sha256(b'synthetic engine identity').hexdigest(),release_registry_sha256=hashlib.sha256(b'synthetic release registry').hexdigest(),base_inventory=base,base_inventory_sha256=hashfile(base))
    s=build('shared',1,release);c=build('character',1,release);c2=build('character',2,release);w=build('territory',1,release);w2=build('territory',2,release)
    for name,p in [('baseline',[s]),('character_only',[s,c]),('territory_only',[w]),('both_v1',[s,c,w]),('character_v2',[s,c2,w]),('territory_v2',[s,c,w2]),('both_v2',[s,c2,w2])]:
        write(Path(name+'.json'),dict(kit_schema=1,release=release,packages=p))
    write(Path('world_seed_spec.json'),dict(fixture=True,location_id=LOC,territory_id='85ff6a8b-4471-428d-b216-c39947edc6a9',ruler_id='c9c563c1-21ba-4595-ad48-9e2cd4b17f9a',local_position=[0,0,120],physically_accessible=True,note='Seed ONLY via canonical native services in a disposable test world. Not a package manifest and not a save import.'))
    print('Generated 7 synthetic plans, 5 revision descriptors and seed specification.')
if __name__=='__main__':main()
