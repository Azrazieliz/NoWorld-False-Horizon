import copy,json,sqlite3,sys,tempfile,shutil,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'scripts'))
from validate import *
from compare_revisions import compare_plans
from save_check import snapshot,compare,backup,PACKAGE_TABLES
from package_cooked import prepare,parse_list
from lifecycle_model import Model
from generate_fixtures import CHAR,WORLD,SHARED,LOC

class FixtureTest(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.root=Path(self.tmp.name)/'fixtures';shutil.copytree(ROOT/'fixtures',self.root);self.path=self.root/'both_v1.json';self.plan=read_json(self.path)
    def tearDown(self):self.tmp.cleanup()
    def write(self,path,value):path.write_text(json.dumps(value),encoding='utf-8')
    def save(self):self.write(self.path,self.plan)
    def change_file(self,pidx,key,mutate):
        p=self.plan['packages'][pidx];path=self.root/p[key];d=read_json(path);mutate(d);self.write(path,d);p[key+'_sha256']=digest(path);self.save()
    def reject(self,pattern):
        self.save()
        with self.assertRaisesRegex((Rejected,ValueError),pattern):validate_plan(self.path)
    def test_all_seven_plans(self):
        for p in self.root.glob('*.json'):
            if p.name not in ('base_inventory.json','world_seed_spec.json'):
                with self.subTest(p=p.name):self.assertEqual(validate_plan(p)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
    def test_one_native_bundle_asset_cannot_claim_two_bundle_identities(self):
        index=next(i for i,row in enumerate(self.plan['packages']) if row['package_id']==CHAR)
        self.change_file(index,'definitions',lambda row:row['bundles'].append(
            {'asset':row['bundles'][0]['asset'],'bundle_id':'kit:bundle.phantom','version':1,'dependencies':[],'assets':[]}))
        self.reject('duplicate bundle descriptor asset')

    def test_provenance_matches_exact_published_definition_without_forcing_world_registry(self):
        index=next(i for i,row in enumerate(self.plan['packages']) if row['package_id']==CHAR)
        self.change_file(index,'provenance',
            lambda row:row['mappings'][0].update(definition_id='kit:version.forged'))
        self.reject('provenance differs from the published definition')
        self.assertEqual(validate_plan(self.root/'territory_only.json')['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')

    def test_provenance_cannot_bypass_definition_identity_through_case_alias(self):
        index=next(i for i,row in enumerate(self.plan['packages']) if row['package_id']==CHAR)
        def alias(row):
            mapping=row['mappings'][0]
            mapping['native_asset']=mapping['native_asset'].replace('/Appearance.Appearance','/appearance.appearance')
        self.change_file(index,'provenance',alias)
        self.reject('provenance differs from the published definition')

    def test_add_character_and_world_independently(self):
        self.assertEqual(compare_plans(self.root/'baseline.json',self.root/'character_only.json',CHAR)['operation'],'addition');self.assertEqual(compare_plans(self.root/'character_only.json',self.path,WORLD)['operation'],'addition')
    def test_update_character_and_territory_independently(self):
        for kind,pid in [('character',CHAR),('territory',WORLD)]:self.assertEqual(compare_plans(self.path,self.root/(kind+'_v2.json'),pid)['operation'],'update')
    def test_update_cannot_silently_replace_an_authored_first_release_binding(self):
        target=self.root/'territory_v2.json'
        update=read_json(target)
        key='director_first_release_content_id'
        release='kit:release.terrace'
        old_index=next(i for i,row in enumerate(self.plan['packages']) if row['package_id']==WORLD)
        self.change_file(old_index,'manifest',lambda row:row.update({key:release}))
        item=next(row for row in update['packages'] if row['package_id']==WORLD)
        path=self.root/item['manifest']
        authored=read_json(path)
        for override in ({},{key:'kit:release.other'},{key:release}):
            candidate=dict(authored,**override)
            self.write(path,candidate)
            item['manifest_sha256']=digest(path)
            self.write(target,update)
            if override.get(key)==release:
                self.assertEqual(compare_plans(self.path,target,WORLD)['operation'],'update')
            else:
                with self.assertRaisesRegex(Rejected,'first-release binding changed'):
                    compare_plans(self.path,target,WORLD)
    def test_comparison_uses_validated_plan_snapshot_and_repins_mutable_sidecars(self):
        import compare_revisions
        from unittest.mock import patch
        target=self.root/'territory_v2.json'
        unchanged=read_json(target)

        def change_plan_after_validation(path,*args,**kwargs):
            result=validate_plan(path,*args,**kwargs)
            if path==target:
                tampered=copy.deepcopy(unchanged)
                tampered['release']['engine_association']='unreviewed'
                self.write(target,tampered)
            return result
        with patch.object(compare_revisions,'validate_plan',side_effect=change_plan_after_validation):
            self.assertEqual(compare_plans(self.path,target,WORLD)['operation'],'update')
        self.write(target,unchanged)

        def change_manifest_after_validation(path,*args,**kwargs):
            result=validate_plan(path,*args,**kwargs)
            if path==target:
                item=next(row for row in unchanged['packages'] if row['package_id']==WORLD)
                manifest_path=self.root/item['manifest']
                changed=read_json(manifest_path)
                changed['director_first_release_content_id']='kit:release.unauthenticated'
                self.write(manifest_path,changed)
            return result
        with patch.object(compare_revisions,'validate_plan',side_effect=change_manifest_after_validation):
            with self.assertRaisesRegex(Rejected,'manifest byte hash mismatch'):
                compare_plans(self.path,target,WORLD)

    def test_update_preserves_saved_character_wardrobe_selector(self):
        target=self.root/'character_v2.json'
        update=read_json(target)
        item=next(p for p in update['packages'] if p['package_id']==CHAR)
        path=self.root/item['definitions']
        document=read_json(path)
        for bundle in document['bundles']:
            for row in bundle['assets']:
                if row['system']=='character_visual':
                    row['fields']['entries'][0]['wardrobe_state_json_field']='new_wardrobe'
                if row['system']=='appearance':
                    row['fields']['wardrobe_state_json_field']='new_wardrobe'
        self.write(path,document)
        item['definitions_sha256']=digest(path)
        self.write(target,update)
        self.assertEqual(validate_plan(target)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
        with self.assertRaisesRegex(Rejected,'wardrobe state selector'):
            compare_plans(self.path,target,CHAR)
    def test_update_cannot_rebind_existing_version_to_another_identity(self):
        target=self.root/'character_v2.json'
        update=read_json(target)
        item=next(p for p in update['packages'] if p['package_id']==CHAR)
        path=self.root/item['definitions']
        document=read_json(path)
        for bundle in document['bundles']:
            for row in bundle['assets']:
                if row['system']=='character_visual':
                    row['fields']['entries'][0]['identity_id']='kit:character.rebound'
                if row['system']=='appearance':
                    row['fields']['identity_id']='kit:character.rebound'
        self.write(path,document)
        item['definitions_sha256']=digest(path)
        self.write(target,update)
        self.assertEqual(validate_plan(target)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
        with self.assertRaisesRegex(Rejected,'canonical identity'):
            compare_plans(self.path,target,CHAR)
    def test_update_cannot_drop_saved_wardrobe_choice(self):
        target=self.root/'character_v2.json'
        update=read_json(target)
        item=next(p for p in update['packages'] if p['package_id']==CHAR)
        path=self.root/item['definitions']
        document=read_json(path)
        for bundle in document['bundles']:
            for row in bundle['assets']:
                fields=row['fields']
                if row['system']=='character_visual':
                    fields['entries'][0]['approved_wardrobe_choices']=['replacement']
                if row['system']=='appearance':
                    fields['safe_default_wardrobe']='replacement'
                    fields['wardrobes'][0]['wardrobe_id']='replacement'
                    fields['wardrobes'][0]['safe_privacy_fallback']='replacement'
        self.write(path,document)
        item['definitions_sha256']=digest(path)
        self.write(target,update)
        self.assertEqual(validate_plan(target)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
        with self.assertRaisesRegex(Rejected,'wardrobe choice removed'):
            compare_plans(self.path,target,CHAR)
    def test_reject_two_changes(self):
        with self.assertRaisesRegex(Rejected,'unrelated'):compare_plans(self.path,self.root/'both_v2.json',CHAR)
    def test_fixture_cannot_pass_real_mode(self):
        with self.assertRaisesRegex(Rejected,'fixture release'):validate_plan(self.path,'artifact')
    def test_hash_corruption(self):
        (self.root/self.plan['packages'][1]['artifact']).write_bytes(b'tampered');self.reject('artifact byte mismatch')
    def test_manifest_exact_byte_corruption(self):
        p=self.root/self.plan['packages'][2]['manifest'];p.write_bytes(p.read_bytes()+b' ');self.reject('manifest byte hash mismatch')
    def test_missing_dependency(self):self.plan['packages'].pop(0);self.reject('missing package dependency')
    def set_dependencies(self,index,rows):
        self.plan['packages'][index]['dependencies']=copy.deepcopy(rows)
        self.change_file(index,'manifest',lambda m:m.update(dependencies=rows))
    def test_old_dependency(self):self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':2}]);self.reject('outdated package')
    def test_package_cycle(self):self.set_dependencies(0,[{'package_id':CHAR,'minimum_version':1}]);self.reject('dependency cycle')
    def test_plan_cannot_override_trusted_dependencies(self):
        self.plan['packages'][1]['dependencies']=[];self.reject('manifest/plan dependency mismatch')
    def test_exact_native_dependency_version(self):
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_version':1}])
        self.assertEqual(validate_plan(self.path)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
        self.plan['packages'][0]['version']=2;self.reject('exact dependency revision unavailable')
    def test_exact_native_dependency_hash(self):
        h=self.plan['packages'][0]['sha256']
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_content_hash':'sha256:'+h.upper()}])
        self.assertEqual(validate_plan(self.path)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_content_hash':'sha256:'+'0'*64}])
        self.reject('exact dependency artifact unavailable')
    def test_invalid_exact_native_dependency(self):
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':2,'exact_version':1}]);self.reject('invalid exact dependency version')
    def test_invalid_native_dependency_hash(self):
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_content_hash':'bad'}]);self.reject('invalid exact dependency hash')
    def test_duplicate_revision(self):self.plan['packages'].append(copy.deepcopy(self.plan['packages'][1]));self.reject('multiple simultaneous')
    def test_unrelated_asset_access(self):self.set_dependencies(1,[]);self.reject('outside package closure')
    def test_wrong_platform(self):self.plan['release']['target_platform']='Windows';self.reject('wrong target')
    def test_wrong_engine_identity(self):self.plan['packages'][1]['engine_build_id_sha256']='a'*64;self.reject('baseline drift')
    def test_duplicate_location(self):self.change_file(2,'manifest',lambda m:m['world_regions'].append(m['world_regions'][0]));self.reject('ambiguous canonical location')
    def test_manifest_rejects_case_aliased_bundle_package_claims(self):
        base='/Game/NoWorld/Packages/Validation/Character/'
        with self.assertRaisesRegex(Rejected,'bundle package claims'):
            manifest({'definition_bundles':[base+'Bundle.Bundle',base+'bundle.bundle']})
    def test_director_first_release_opt_in_is_exact_for_all_content_roots(self):
        valid={"world_regions":[{"location_id":LOC,"level":
            "/Game/NoWorld/Packages/Validation/Territory/Terrace.Terrace"}],
            "director_first_release_content_id":"kit:release.terrace"}
        self.assertIn(LOC,manifest(valid)[1])
        bundle="/Game/NoWorld/Packages/Validation/Territory/Bundle.Bundle"
        self.assertEqual(manifest(dict(valid,definition_bundles=[bundle]))[0],[bundle])
        self.assertEqual(manifest(dict(valid,world_regions=[],definition_bundles=[bundle]))[0],[bundle])
        self.assertEqual(manifest({"director_first_release_content_id":"kit:release.terrace",
                                   "definition_bundles":[bundle]})[1],{})
        for invalid in [dict(valid,director_first_release_content_id="not-an-id"),
                        dict(valid,world_regions=[]),
                        {"director_first_release_content_id":"kit:release.terrace"}]:
            with self.assertRaisesRegex(Rejected,"Director first release"):
                manifest(invalid)
    def test_validator_authenticates_the_same_manifest_bytes_it_parses(self):
        from unittest.mock import patch
        row=self.plan['packages'][2]
        path=self.root/row['manifest']
        original=Path.read_bytes
        authenticated=digest(path)
        doc=read_json(path)
        doc['director_first_release_content_id']='kit:release.unauthenticated'
        wrong=json.dumps(doc).encode()
        with patch.object(Path,'read_bytes',lambda file: wrong if file==path else original(file)):
            self.assertEqual(digest(path),authenticated)
            with self.assertRaisesRegex(Rejected,'manifest byte hash mismatch'):
                validate_plan(self.path)

    def test_sealed_artifact_plan_pins_exact_pak_report_bytes(self):
        # Skeletal portable evidence only; exercise the real report consumer
        # and stop before cooked/engine qualification.
        release=self.plan['release']
        release.update(fixture=False,source_tree='a'*40,native_reference_contract='cooked_registry_v1')
        for field in ('apk','engine_build_id_file','release_registry'):
            target=self.root/(field+'.fixture')
            target.write_bytes(field.encode('ascii'))
            release[field]=target.name
            release[('engine_build_id' if field=='engine_build_id_file' else field)+'_sha256']=digest(target)
        row=self.plan['packages'][0]
        pak=(self.root/row['artifact']).with_suffix('.pak')
        pak.write_bytes((self.root/row['artifact']).read_bytes())
        row.update(fixture=False,artifact=pak.relative_to(self.root).as_posix())
        row['release_apk_sha256']=release['apk_sha256']
        row['release_registry_sha256']=release['release_registry_sha256']
        row['engine_build_id_sha256']=release['engine_build_id_sha256']
        report=self.root/'reviewed_pak_report.json'
        proof={'status':'UNREALPAK_LIST_AND_TEST_PASSED','files':read_json(self.root/row['inventory']),
               'sha256':row['sha256']}
        self.write(report,proof)
        row.update(pak_verification=report.name,pak_verification_sha256=digest(report))
        self.save()
        proof['different_report_metadata']='not reviewed'
        self.write(report,proof)
        with self.assertRaisesRegex(Rejected,'Pak verification report digest mismatch'):
            validate_plan(self.path,'artifact')

    def test_bad_location_guid(self):self.change_file(2,'manifest',lambda m:m['world_regions'][0].update(location_id='invalid'));self.reject('invalid canonical location')
    def test_world_path_outside_namespace(self):self.change_file(2,'manifest',lambda m:m['world_regions'][0].update(level='/Game/Maps/StartingWorld.StartingWorld'));self.reject('outside optional')
    def test_map_wrong_object(self):self.change_file(2,'manifest',lambda m:m['world_regions'][0].update(level='/Game/NoWorld/Packages/Validation/Territory/Terrace.Other'));self.reject('object name mismatch')
    def test_map_missing(self):self.change_file(2,'manifest',lambda m:m['world_regions'][0].update(level='/Game/NoWorld/Packages/Validation/Territory/Missing.Missing'));self.reject('declared map absent')
    def test_bundle_missing(self):self.change_file(1,'manifest',lambda m:m['definition_bundles'].append('/Game/NoWorld/Packages/Validation/Character/Missing.Missing'));self.reject('declared bundle absent')
    def test_native_collision(self):
        shared=read_json(self.root/self.plan['packages'][0]['inventory'])[0];self.change_file(1,'inventory',lambda m:m.append(shared));self.reject('native package collision')
    def test_registry_file_collision_across_packages(self):
        registry='/Game/NoWorld/Packages/Validation/Shared/Cook.assetregistry.bin'
        self.change_file(0,'inventory',lambda m:m.append(registry))
        self.change_file(1,'inventory',lambda m:m.append(registry))
        self.reject('complete indexed-file collision')
    def test_registry_file_is_not_a_package_or_sidecar(self):
        registry='/Game/NoWorld/Packages/Validation/Shared/Cook.assetregistry.bin'
        self.assertEqual(inventory([registry]),{})
        with self.assertRaisesRegex(ValueError,'invalid Content-relative cooked registry path'):
            inventory(['/Game/NoWorld/Packages/../Cook.assetregistry.bin'])
    def test_case_collision(self):
        self.change_file(1,'inventory',lambda m:m.append(m[0].replace('/Body','/BODY')));self.reject('case-insensitive file collision')
    def test_visual_exact_version(self):self.change_file(1,'definitions',lambda m:m['bundles'][0]['assets'][0]['fields']['entries'][0].update(version_id='kit:wrong'));self.reject('visual identity/version mismatch')
    def test_duplicate_visual_rows(self):self.change_file(1,'definitions',lambda m:m['bundles'][0]['assets'][0]['fields']['entries'].append(m['bundles'][0]['assets'][0]['fields']['entries'][0]));self.reject('exactly one entry')
    def test_appearance_topology(self):self.change_file(1,'definitions',lambda m:m['bundles'][0]['assets'][1]['fields']['wardrobes'][0]['parts'][0].update(bone_parent_indices=[-1,1]));self.reject('invalid bone hierarchy')
    def test_appearance_privacy_fallback(self):self.change_file(1,'definitions',lambda m:m['bundles'][0]['assets'][1]['fields']['wardrobes'][0].update(safe_privacy_fallback='absent'));self.reject('invalid privacy fallback')
    def test_definition_dependency_outdated(self):self.change_file(1,'definitions',lambda m:m['bundles'][0]['assets'][1]['dependencies'][0].update(minimum_version=2));self.reject('outdated definition')
    def test_bundle_dependency_outdated(self):self.change_file(1,'definitions',lambda m:m['bundles'][0]['dependencies'][0].update(minimum_version=2));self.reject('outdated bundle')
    def test_transitive_native_reference_missing(self):self.change_file(2,'asset_graph',lambda m:next(iter(m.values())).append('/Game/NoWorld/Packages/Unknown'));self.reject('unresolved or undeclared asset owner')
    def test_provenance_source_corruption(self):
        p=read_json(self.root/self.plan['packages'][1]['provenance'])['sources'][0]['file'];(self.root/p).write_text('altered');self.reject('Asterion source byte mismatch')
    def test_asterion_type_not_in_checkpoint19(self):self.change_file(2,'provenance',lambda m:m['sources'][0].update(type='K08'));self.reject('unapproved Asterion derivative')
    def test_unsafe_inventory(self):self.change_file(2,'inventory',lambda m:m.append('/Game/NoWorld/Packages/../escape.uasset'));self.reject('invalid cooked entry')
    def test_symlink_input(self):
        p=self.root/self.plan['packages'][0]['artifact'];data=p.read_bytes();p.unlink();target=self.root/'outside.bin';target.write_bytes(data);p.symlink_to(target);self.reject('symlink forbidden')
    def test_duplicate_json_keys(self):
        self.path.write_text('{"kit_schema":1,"kit_schema":1}');
        with self.assertRaisesRegex(Rejected,'duplicate JSON key'):validate_plan(self.path)

class NativeScenarioCustodyTest(unittest.TestCase):
    def test_native_scenario_target_is_bound_to_both_reviewed_character_revisions(self):
        import make_native_scenario
        fixtures=ROOT/'fixtures'
        for name in ('both_v1.json','character_v2.json'):
            selected=next(row for row in read_json(fixtures/name)['packages'] if row['package_id']==CHAR)
            from generate_fixtures import CID,VID
            make_native_scenario.require_character_target(fixtures,selected,CID,VID)
            with self.assertRaisesRegex(Rejected,'exact character target'):
                make_native_scenario.require_character_target(fixtures,selected,'kit:identity.wrong',VID)

    def test_native_harness_uses_current_release_and_registry_owner_authorities(self):
        native=(ROOT/'native/NoWorldContentUpdateRealPakTests.cpp').read_text(encoding='utf-8')
        self.assertIn('IsPlayerVisible(Record,R->Store,R->Host.Get(),ReleaseTick)',native)
        self.assertIn('!R->Host->Acquire(Pak.Expected.PackageId,Unreleased,Failure,MapReleaseTick-1)',native)
        self.assertEqual(native.count('WorldLease,Error,MapReleaseTick)'),3)
        self.assertIn('Closure.Last().PackageId==Pak.Expected.PackageId',native)
        self.assertEqual(native.count('Owns(TEXT("'),3)

    def test_self_consistent_staging_copy_cannot_replace_the_reviewed_input(self):
        import make_native_scenario
        with tempfile.TemporaryDirectory() as t:
            root=Path(t)
            raw=root/'original.json'
            raw.write_bytes(b'{"reviewed":true}')
            expected=digest(raw)
            raw.write_bytes(b'{"reviewed":false}')
            with self.assertRaisesRegex(Rejected,'reviewed input'):
                make_native_scenario.copy_pinned_input(raw,root/'wrong.json',expected)
            raw.write_bytes(b'{"reviewed":true}')
            make_native_scenario.copy_pinned_input(raw,root/'staged.json',expected)
            self.assertEqual(digest(root/'staged.json'),expected)
            native=(ROOT/'native/NoWorldContentUpdateRealPakTests.cpp').read_text(encoding='utf-8')
            self.assertIn('TEXT("manifest_sha256")',native)
            self.assertLess(native.index('ComputeManifestSha256'),native.index('BufferToString'))
            self.assertNotIn('LoadFileToString(P.Expected.ManifestJson',native)


class SealPublicationTest(unittest.TestCase):
    def test_only_validated_plan_reaches_public_filename_and_never_overwrites(self):
        import seal_artifact_plan
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as t:
            out=Path(t)/'sealed_plan.json'
            draft={'fixture':'pure validation seam'}
            def invalid(candidate,mode):
                self.assertEqual(candidate.parent,out.parent)
                self.assertEqual(mode,'artifact')
                self.assertFalse(out.exists())
                self.assertEqual(read_json(candidate),draft)
                raise Rejected('bad evidence')
            with patch.object(seal_artifact_plan,'validate_plan',side_effect=invalid):
                with self.assertRaisesRegex(Rejected,'bad evidence'):
                    seal_artifact_plan.publish_validated_plan(draft,out)
            self.assertEqual(list(out.parent.iterdir()),[])
            def racing(candidate,mode):
                out.write_text('a prior writer owns this output',encoding='utf-8')
                return {'status':'PASS'}
            with patch.object(seal_artifact_plan,'validate_plan',side_effect=racing):
                with self.assertRaises(FileExistsError):
                    seal_artifact_plan.publish_validated_plan(draft,out)
            self.assertEqual(out.read_text(encoding='utf-8'),'a prior writer owns this output')
            out.unlink()
            with patch.object(seal_artifact_plan,'validate_plan',return_value={'status':'PASS'}):
                self.assertEqual(seal_artifact_plan.publish_validated_plan(draft,out),{'status':'PASS'})
            self.assertEqual(read_json(out),draft)
            self.assertEqual(list(out.parent.iterdir()),[out])


class PakPlanTest(unittest.TestCase):
    def test_pak_inputs_are_exact_private_snapshots_not_mutable_originals(self):
        import package_cooked
        with tempfile.TemporaryDirectory() as t:
            parent=Path(t)
            root=parent/'Content'
            logical='/Game/NoWorld/Packages/Example/Bundle.uasset'
            original=root/logical.removeprefix('/Game/')
            original.parent.mkdir(parents=True)
            original.write_bytes(b'original cooked fixture')
            _, rows=prepare(root,[logical],[],parent/'output')
            stale=parent/'stale_snapshot'
            stale.mkdir()
            original.write_bytes(b'changed after the preflight')
            with self.assertRaisesRegex(Rejected,'cooked input changed before packaging'):
                package_cooked.snapshot_inputs(root,rows,stale)
            original.write_bytes(b'original cooked fixture')
            stable=parent/'stable_snapshot'
            stable.mkdir()
            lines=package_cooked.snapshot_inputs(root,rows,stable)
            snapshot=stable/logical.removeprefix('/Game/')
            self.assertIn(str(snapshot),lines[0])
            self.assertNotIn(str(original),lines[0])
            original.write_bytes(b'changed during later packaging')
            self.assertEqual(digest(snapshot),rows[0]['sha256'])
            self.assertIn('../../../OfflineGame/Content/'+logical.removeprefix('/Game/'),lines[0])

    def test_response_and_dry_run(self):
        with tempfile.TemporaryDirectory() as t:
            root=Path(t)/'Content';path=root/'NoWorld/Packages/Example/Bundle.uasset';path.parent.mkdir(parents=True);path.write_bytes(b'fake-cooked-test');inv=['/Game/NoWorld/Packages/Example/Bundle.uasset'];lines,source=prepare(root,inv,[],Path(t)/'out');self.assertIn('../../../OfflineGame/Content/NoWorld/Packages/Example/Bundle.uasset',lines[0]);self.assertEqual(source[0]['sha256'],digest(path));self.assertFalse((Path(t)/'out').exists())
            path.with_suffix('.uexp').write_bytes(b'sidecar')
            with self.assertRaisesRegex(Rejected,'missing companion'):prepare(root,inv,[],Path(t)/'out')
    def test_memory_mapped_bulk_is_required_and_owned_by_its_package(self):
        with tempfile.TemporaryDirectory() as t:
            root=Path(t)/'Content'
            main='/Game/NoWorld/Packages/Example/Bundle.uasset'
            bulk='/Game/NoWorld/Packages/Example/Bundle.m.ubulk'
            for logical in (main,bulk):
                path=root/logical.removeprefix('/Game/')
                path.parent.mkdir(parents=True,exist_ok=True)
                path.write_bytes(b'fake-cooked-test')
            with self.assertRaisesRegex(Rejected,'missing companion'):
                prepare(root,[main],[],Path(t)/'out')
            _,inputs=prepare(root,[main,bulk],[],Path(t)/'out')
            self.assertEqual({row['file'] for row in inputs},{main,bulk})
            with self.assertRaisesRegex(Rejected,'orphan cooked sidecar'):
                inventory([bulk])
    def test_listing_relative_and_absolute(self):
        l='LogPakFile: Display: Mount point ../../../OfflineGame/Content/\nLogPakFile: Display: "NoWorld/Packages/Example/B.uasset" offset: 0, size: 2\n';self.assertEqual(parse_list(l),['/Game/NoWorld/Packages/Example/B.uasset']);self.assertEqual(parse_list('LogPakFile: Display: "../../../OfflineGame/Content/NoWorld/Packages/Example/B.uasset" offset: 1'),['/Game/NoWorld/Packages/Example/B.uasset'])
    def test_listing_invalid_mount(self):
        with self.assertRaisesRegex(Rejected,'unexpected Pak mount'):parse_list('LogPakFile: Display: "../../../Other/Content/X.uasset" offset: 1')
    def test_collision_with_base(self):
        with tempfile.TemporaryDirectory() as t:
            p='/Game/NoWorld/Packages/Example/B.uasset';
            with self.assertRaisesRegex(Rejected,'collision with base'):prepare(t,[p],[p],Path(t).parent/'nonexistent_kit_output')

class LifecycleTest(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.path=Path(self.tmp.name)/'world.db';self.m=Model(self.path);self.before=snapshot(self.path);self.v1={p['package_id']:p for p in read_json(ROOT/'fixtures/both_v1.json')['packages']};self.v2={p['package_id']:p for p in read_json(ROOT/'fixtures/both_v2.json')['packages']}
    def tearDown(self):self.m.close();self.tmp.cleanup()
    def init(self):
        for p in self.v1.values():self.m.install(p)
    def assertPreserved(self):self.assertEqual(compare(self.before,snapshot(self.path),PACKAGE_TABLES),[])
    def test_install_independent_and_preserve(self):
        self.init();a=self.m.acquire(CHAR);self.assertEqual(self.m.trace[:2],[('mount',SHARED),('mount',CHAR)]);self.assertNotIn(WORLD,self.m.mounted);b=self.m.acquire(WORLD);self.assertFalse(self.m.region_ready(WORLD,LOC,True,False));self.assertTrue(self.m.region_ready(WORLD,LOC,True,True));self.m.release(b);self.m.release(a);self.assertPreserved()
    def test_update_char_while_world_live(self):
        self.init();a=self.m.acquire(CHAR);b=self.m.acquire(WORLD);self.m.release(a);self.m.unmount(CHAR);self.m.deactivate(CHAR);self.m.install(self.v2[CHAR]);a=self.m.acquire(CHAR);self.assertEqual(self.m.record(CHAR)[0],2);self.assertEqual(self.m.record(WORLD)[0],1);self.assertTrue(self.m.region_ready(WORLD,LOC,True,True));self.m.release(a);self.m.release(b);self.assertPreserved()
    def test_update_world_while_character_live(self):
        self.init();a=self.m.acquire(CHAR);b=self.m.acquire(WORLD);self.m.release(b);self.m.unmount(WORLD);self.m.deactivate(WORLD);self.m.install(self.v2[WORLD]);b=self.m.acquire(WORLD);self.assertEqual(self.m.record(WORLD)[0],2);self.assertEqual(self.m.record(CHAR)[0],1);self.m.release(b);self.m.release(a);self.assertPreserved()
    def test_mount_and_publication_failure_rollback(self):
        self.init()
        for key in ('fail_mount','fail_admit'):
            with self.assertRaisesRegex(ValueError,'injected'):self.m.acquire(CHAR,**{key:CHAR})
            self.assertFalse(self.m.mounted);self.assertFalse(self.m.leases);self.assertEqual(self.m.record(SHARED)[2],0);self.assertEqual(self.m.record(CHAR)[2],0)
        self.assertPreserved()
    def test_in_use_and_failed_unmount(self):
        self.init();a=self.m.acquire(CHAR);b=self.m.acquire(CHAR);self.m.release(a)
        with self.assertRaisesRegex(Rejected,'outstanding lease'):self.m.unmount(CHAR)
        self.m.release(b)
        with self.assertRaisesRegex(Rejected,'dependent still mounted'):self.m.unmount(SHARED)
        with self.assertRaisesRegex(Rejected,'physical unload failed'):self.m.unmount(CHAR,True)
        self.assertIn(CHAR,self.m.mounted)
        with self.assertRaisesRegex(Rejected,'before replacement'):self.m.install(self.v2[CHAR])
        self.m.unmount(CHAR);self.m.deactivate(CHAR);self.m.install(self.v2[CHAR]);self.assertPreserved()
    def test_deactivate_then_retire_dependency_closure(self):
        self.init();a=self.m.acquire(CHAR);b=self.m.acquire(WORLD)
        with self.assertRaisesRegex(Rejected,'outstanding lease'):self.m.deactivate(SHARED)
        self.m.release(a)
        with self.assertRaisesRegex(ValueError,'withdrawal failure'):self.m.deactivate(SHARED,True)
        self.assertEqual(self.m.record(CHAR)[2],1)
        self.m.deactivate(SHARED)
        self.assertEqual(self.m.record(CHAR)[2],0);self.assertEqual(self.m.record(SHARED)[2],0)
        self.assertIn(CHAR,self.m.mounted);self.assertEqual(self.m.record(WORLD)[2],1)
        with self.assertRaisesRegex(Rejected,'physical unload failed'):self.m.retire_inactive(SHARED,CHAR)
        self.assertIn(CHAR,self.m.mounted);self.assertIn(SHARED,self.m.mounted)
        self.m.retire_inactive(SHARED);self.assertNotIn(CHAR,self.m.mounted);self.assertNotIn(SHARED,self.m.mounted)
        self.assertEqual(self.m.trace[-2:],[('unmount',CHAR),('unmount',SHARED)])
        self.assertIn(WORLD,self.m.mounted);self.m.release(b);self.assertPreserved()
    def test_reference_model_rejects_imported_graph(self):
        self.init();self.m.db.execute('DELETE FROM package_dependencies WHERE package_id=?',(CHAR,));self.m.db.commit()
        with self.assertRaisesRegex(Rejected,'untrusted dependency graph'):self.m.acquire(CHAR)
        self.assertFalse(self.m.mounted);self.assertPreserved()
    def test_rollback_to_exact_old_revision(self):
        self.init();a=self.m.acquire(CHAR);self.m.release(a);self.m.unmount(CHAR);self.m.deactivate(CHAR);self.m.install(self.v2[CHAR]);
        with self.assertRaises(ValueError):self.m.acquire(CHAR,fail_admit=CHAR)
        self.m.install(self.v1[CHAR]);a=self.m.acquire(CHAR);self.m.release(a);self.assertEqual(self.m.record(CHAR)[:2],(1,self.v1[CHAR]['sha256']));self.assertPreserved()
    def test_install_failure_preserves_previous_record(self):
        self.init();old=self.m.record(WORLD)
        with self.assertRaisesRegex(ValueError,'transaction failure'):self.m.install(self.v2[WORLD],True)
        self.assertEqual(self.m.record(WORLD),old);self.assertPreserved()
    def test_reopen_and_missing_package(self):
        self.init();a=self.m.acquire(CHAR);self.m.release(a);self.assertFalse(self.m.reopen());self.m.catalog[CHAR]=dict(self.m.catalog[CHAR],sha256='forged');self.assertIn(CHAR,self.m.reopen());self.assertPreserved()
    def test_backup_and_detect_save_mutation(self):
        backup(self.path,Path(self.tmp.name)/'copy.db');self.assertEqual(compare(snapshot(self.path),snapshot(Path(self.tmp.name)/'copy.db')),[]);self.m.db.execute('UPDATE character_manifestations SET progression=\'{}\'');self.m.db.commit();self.assertIn('character_manifestations',compare(self.before,snapshot(self.path),PACKAGE_TABLES))

if __name__=='__main__':unittest.main()
