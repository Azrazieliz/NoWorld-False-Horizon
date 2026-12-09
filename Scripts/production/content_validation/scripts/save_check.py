#!/usr/bin/env python3
"""Read-only SQLite logical preservation check and optional consistent backup.
Run on quiesced copies or a closed disposable test world, never a live device.
"""
import argparse, base64, hashlib, json, sqlite3, sys
from contextlib import closing
from pathlib import Path
from validate import require, Rejected, digest
# Source-confirmed lifecycle tables. Exemption is explicit, never blanket.
PACKAGE_TABLES={'content_packages','package_dependencies'}

def conn_ro(path):
    p=Path(path).resolve(strict=True)
    require(p.is_file(),'expected SQLite file')
    c=sqlite3.connect(p.as_uri()+'?mode=ro',uri=True);c.execute('PRAGMA query_only=ON');return c

def q(name):return '"'+name.replace('"','""')+'"'
def norm(v):
    if isinstance(v,bytes):return ['blob',base64.b64encode(v).decode()]
    if isinstance(v,float):return ['real',v.hex()]
    return [type(v).__name__,v]
def snapshot(path):
    with closing(conn_ro(path)) as c:
        c.execute('BEGIN') # one consistent transaction, including committed WAL data
        require(c.execute('PRAGMA integrity_check').fetchall()==[('ok',)],'SQLite integrity check failed')
        require(not c.execute('PRAGMA foreign_key_check').fetchall(),'foreign key check failed')
        schema={name:sql for name,sql in c.execute("SELECT name,sql FROM sqlite_master WHERE type='table' AND (name NOT LIKE 'sqlite_%' OR name='sqlite_sequence') ORDER BY name")}
        objects=c.execute("SELECT type,name,tbl_name,sql FROM sqlite_master WHERE type IN ('index','trigger','view') ORDER BY type,name").fetchall()
        out={'user_version':c.execute('PRAGMA user_version').fetchone()[0],'application_id':c.execute('PRAGMA application_id').fetchone()[0],'objects':objects,'tables':{}}
        for name,sql in schema.items():
            # Logical multiset, preserving multiplicity and SQLite value type; no rowid assumptions.
            row_hashes=[]
            for row in c.execute('SELECT * FROM '+q(name)):
                row_hashes.append(hashlib.sha256(json.dumps([norm(x) for x in row],ensure_ascii=True,separators=(',',':')).encode()).digest())
            h=hashlib.sha256();
            for rh in sorted(row_hashes):h.update(rh)
            out['tables'][name]={'rows':len(row_hashes),'sha256':h.hexdigest(),'schema':sql}
        return out

def compare(a,b,allow=()):
    require(set(allow)<=PACKAGE_TABLES,'only explicit package lifecycle table exceptions are accepted')
    diffs=[]
    for key in ('user_version','application_id','objects'):
        if a[key]!=b[key]:diffs.append(key)
    for name in sorted(set(a['tables'])|set(b['tables'])):
        l=a['tables'].get(name);r=b['tables'].get(name)
        # Even permitted metadata tables cannot be created/dropped or change schema.
        if not l or not r or l['schema']!=r['schema']:diffs.append(name+':schema');continue
        if name not in allow and l!=r:diffs.append(name)
    return diffs

def backup(source,destination):
    dst=Path(destination);require(not dst.exists(),'refusing to overwrite backup');require(dst.parent.is_dir(),'backup parent missing')
    require(Path(source).resolve()!=dst.resolve(),'source and destination must differ')
    # Exclusive create, then SQLite backup. No source writes. Keep failures for inspection.
    with dst.open('xb'):pass
    with closing(conn_ro(source)) as src, closing(sqlite3.connect(dst)) as target:src.backup(target)
    require(not compare(snapshot(source),snapshot(dst)),'backup differs from source; close writers and retry')
    return {'status':'BACKUP_LOGICALLY_VERIFIED','path':str(dst),'sha256':digest(dst)}

def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='command',required=True)
    s=sub.add_parser('snapshot');s.add_argument('database')
    b=sub.add_parser('backup');b.add_argument('database');b.add_argument('destination')
    c=sub.add_parser('compare');c.add_argument('before');c.add_argument('after');c.add_argument('--allow-package-metadata',action='store_true')
    f=sub.add_parser('compare-files');f.add_argument('before');f.add_argument('after')
    args=p.parse_args()
    try:
        if args.command=='snapshot': result=snapshot(args.database)
        elif args.command=='backup':result=backup(args.database,args.destination)
        elif args.command=='compare-files':
            a,b=digest(args.before),digest(args.after);result={'status':'IDENTICAL_BYTES' if a==b else 'CHANGED_BYTES','before':a,'after':b};print(json.dumps(result,indent=2));return 0 if a==b else 2
        else:
            a,b=snapshot(args.before),snapshot(args.after); allow=PACKAGE_TABLES if args.allow_package_metadata else set(); diffs=compare(a,b,allow); result={'status':'LOGICAL_PRESERVATION_PASS' if not diffs else 'LOGICAL_PRESERVATION_FAIL','differences':diffs,'explicit_package_metadata_exceptions':sorted(allow),'changed_metadata_tables':[x for x in sorted(allow) if a['tables'].get(x)!=b['tables'].get(x)]}; print(json.dumps(result,indent=2));return 0 if not diffs else 2
        print(json.dumps(result,indent=2));return 0
    except (OSError,ValueError,sqlite3.Error) as e: print(json.dumps({'status':'ERROR','error':str(e)}),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
