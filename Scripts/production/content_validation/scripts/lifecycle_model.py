"""Executable reference model for offline lifecycle regressions only.
NOT a NoWorld runtime or installer. All state is isolated in a test-owned SQLite DB.
"""
import json, sqlite3, uuid
from validate import require,topo,package_dependencies,check_dependency_pins

class Model:
    def __init__(self,path):
        self.db=sqlite3.connect(path);self.db.executescript('''
        CREATE TABLE content_packages(package_id TEXT PRIMARY KEY, version INTEGER NOT NULL, sha256 TEXT NOT NULL, activated INTEGER NOT NULL);
        CREATE TABLE package_dependencies(package_id TEXT, dependency_package_id TEXT, minimum_version INTEGER, PRIMARY KEY(package_id,dependency_package_id));
        CREATE TABLE character_manifestations(manifestation_id TEXT PRIMARY KEY, identity_id TEXT, active_version_id TEXT, progression TEXT);
        CREATE TABLE locations(location_id TEXT PRIMARY KEY, territory_id TEXT, accessible INTEGER);
        CREATE TABLE territory_claims(territory_id TEXT PRIMARY KEY, ruler_id TEXT);
        CREATE TABLE world_presence(entity_id TEXT PRIMARY KEY, location_id TEXT, position TEXT);
        CREATE TABLE world_events(event_id TEXT PRIMARY KEY, tick INTEGER, payload TEXT);
        CREATE TABLE inventory_items(item_id TEXT PRIMARY KEY, owner_id TEXT, quantity INTEGER);
        CREATE TABLE encounter_checkpoints(encounter_id TEXT PRIMARY KEY, payload TEXT);
        INSERT INTO character_manifestations VALUES('manifestation-original','kit:character.orion','kit:character.orion.base','{"level":12}');
        INSERT INTO locations VALUES('62db5fe8-7124-4f90-b65c-c79fa84683ca','territory-original',1);
        INSERT INTO territory_claims VALUES('territory-original','ruler-original');
        INSERT INTO world_presence VALUES('ruler-original','62db5fe8-7124-4f90-b65c-c79fa84683ca','[0,0,120]');
        INSERT INTO world_events VALUES('event-original',10,'{"event":"acquired"}');
        INSERT INTO inventory_items VALUES('item-original','ruler-original',7);
        INSERT INTO encounter_checkpoints VALUES('encounter-original','{"version":1,"tick":10}');
        ''');self.db.commit();self.catalog={};self.mounted={};self.leases={};self.trace=[]
    def close(self):self.db.close()
    def record(self,pid):return self.db.execute('SELECT version,sha256,activated FROM content_packages WHERE package_id=?',(pid,)).fetchone()
    def install(self,p,fail=False):
        pid=p['package_id'];old=self.record(pid)
        affected=self.affected(pid)
        require(all(x not in self.mounted and (self.record(x) is None or not self.record(x)[2]) for x in affected),'release, unmount and deactivate before replacement')
        package_dependencies(p.get('dependencies',[]),pid)
        with self.db:
            self.db.execute('INSERT OR REPLACE INTO content_packages VALUES(?,?,?,0)',(pid,p['version'],p['sha256']))
            if fail:raise ValueError('injected install transaction failure')
            self.db.execute('DELETE FROM package_dependencies WHERE package_id=?',(pid,))
            self.db.executemany('INSERT INTO package_dependencies VALUES(?,?,?)',[(pid,d['package_id'],d['minimum_version']) for d in p.get('dependencies',[])])
        self.catalog[pid]=p
    def closure(self,pid):
        nodes={};edges={}
        def collect(x):
            if x in nodes:return
            rec=self.record(x);require(rec is not None,'missing package');nodes[x]=rec[0]
            edges[x]=self.db.execute('SELECT dependency_package_id,minimum_version FROM package_dependencies WHERE package_id=? ORDER BY dependency_package_id',(x,)).fetchall()
            for dep,_ in edges[x]:collect(dep)
        collect(pid)
        declarations={x:package_dependencies(self.catalog[x].get('dependencies',[]),x) for x in nodes}
        for x in nodes:
            require(edges[x]==[(r['package_id'],r['minimum_version']) for r in declarations[x]],'untrusted dependency graph')
        order=topo(nodes,edges,'package')
        check_dependency_pins(declarations,nodes,{x:self.record(x)[1] for x in nodes})
        return order
    def acquire(self,pid,fail_mount=None,fail_admit=None):
        order=self.closure(pid);before=self.mounted.copy();lease=None
        try:
            for x in order:
                rec=self.record(x);require(self.catalog[x]['sha256']==rec[1],'untrusted metadata')
                if x in self.mounted:require(self.mounted[x]==rec[:2],'resident revision mismatch')
                elif x==fail_mount:raise ValueError('injected mount failure')
                else:self.mounted[x]=rec[:2];self.trace.append(('mount',x))
                if x==fail_admit:raise ValueError('injected publication failure')
            with self.db:
                for x in order:self.db.execute('UPDATE content_packages SET activated=1 WHERE package_id=?',(x,))
            lease=str(uuid.uuid4());self.leases[lease]=order;return lease
        except ValueError:
            for x in reversed(order):
                if x not in before and x in self.mounted:self.trace.append(('rollback',x))
            self.mounted=before;raise
    def release(self,lease):require(lease in self.leases,'invalid or duplicate lease');del self.leases[lease]
    def unmount(self,pid,fail=False):
        require(not any(pid in cl for cl in self.leases.values()),'outstanding lease')
        require(not any(pid in self.closure(x)[:-1] for x in self.mounted if x!=pid),'dependent still mounted')
        require(not fail,'physical unload failed; residency retained')
        self.mounted.pop(pid,None);self.trace.append(('unmount',pid))
    def affected(self,pid):
        result={pid};todo=[pid]
        while todo:
            for (parent,) in self.db.execute('SELECT package_id FROM package_dependencies WHERE dependency_package_id=?',(todo.pop(),)):
                if parent not in result:result.add(parent);todo.append(parent)
        return result
    def deactivate(self,pid,fail_withdraw=False):
        affected=self.affected(pid)
        require(not any(affected.intersection(cl) for cl in self.leases.values()),'outstanding lease')
        with self.db:
            for x in affected:self.db.execute('UPDATE content_packages SET activated=0 WHERE package_id=?',(x,))
            if fail_withdraw:raise ValueError('injected withdrawal failure')
        # Logical transition does not imply physical removal of bytes.
    def retire_inactive(self,pid,fail_unmount=None):
        affected=self.affected(pid)
        require(not any(self.record(x) and self.record(x)[2] for x in affected),'deactivate before retirement')
        require(not any(affected.intersection(cl) for cl in self.leases.values()),'outstanding lease')
        for x in reversed(list(self.mounted)):
            if x in affected:self.unmount(x,x==fail_unmount)
    def reopen(self):
        self.mounted={};self.leases={}
        failures={}
        for pid in list(self.catalog):
            if self.record(pid)[2]:
                try:self.release(self.acquire(pid))
                except ValueError as e:failures[pid]=str(e)
        return failures
    def region_ready(self,pid,loc,level_loaded,visible):
        row=self.db.execute('SELECT accessible FROM locations WHERE location_id=?',(loc,)).fetchone()
        return bool(row and row[0] and pid in self.mounted and any(pid in cl for cl in self.leases.values()) and level_loaded and visible)
