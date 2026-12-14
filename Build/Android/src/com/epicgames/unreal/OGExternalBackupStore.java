package com.epicgames.unreal;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.UriPermission;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.util.Base64;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.InputStream;
import java.security.MessageDigest;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.atomic.AtomicBoolean;

/** Writes completed SQLite snapshots to a player-selected, uninstall-safe folder. */
final class OGExternalBackupStore {
    private static final String DIRECTORY = "backup_directory";
    private static final long DAY_MS = 24L * 60 * 60 * 1000;
    private static final int DAILY_SNAPSHOTS = 7;
    private static final int WEEKLY_SNAPSHOTS = 4;
    private static final AtomicBoolean writing = new AtomicBoolean(false);
    private static final ExecutorService io = Executors.newSingleThreadExecutor();
    private static volatile String lastState = "";

    private static SharedPreferences settings(Context context) {
        return context.getSharedPreferences("NoWorldExternalBackups", Context.MODE_PRIVATE);
    }

    private static final String SELECTION = "backup_selection";
    private static boolean selecting;
    private static volatile boolean needsReview;
    private static Job reserved;

    private static void require(boolean allowed) throws Exception {
        if (!allowed) throw new IllegalStateException("Unknown automatic snapshot custody");
    }

    static synchronized boolean pickFolder(Activity activity, int requestCode) {
        if (selecting || writing.get() || activity.isFinishing() || activity.isDestroyed())
            return false;
        if (reserved != null) {
            reserved.fail();
            reserved = null;
        }
        selecting = true;
        try {
            activity.runOnUiThread(() -> {
                try {
                    Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                    picker.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                            | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                            | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
                    activity.startActivityForResult(picker, requestCode);
                } catch (RuntimeException error) {
                    synchronized (OGExternalBackupStore.class) {
                        selecting = false;
                        lastState = "folder_unavailable";
                    }
                }
            });
            return selecting;
        } catch (RuntimeException error) {
            selecting = false;
            lastState = "folder_unavailable";
            return false;
        }
    }

    static synchronized void acceptFolder(Activity activity, int resultCode, Intent data) {
        if (!selecting) return;
        selecting = false;
        if (resultCode != Activity.RESULT_OK || data == null || data.getData() == null) return;
        Uri directory = data.getData();
        int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        if (flags != (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION)
                || (data.getFlags() & Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION) == 0
                || !ContentResolver.SCHEME_CONTENT.equals(directory.getScheme())
                || !DocumentsContract.isTreeUri(directory)) {
            lastState = "folder_unavailable";
            return;
        }
        try {
            activity.getContentResolver().takePersistableUriPermission(directory, flags);
            // A new explicit decision, even for the same URI, cannot adopt
            // an interrupted attempt made against a previous grant.
            needsReview = true;
            if (grantTime(activity, directory) > 0 &&
                    settings(activity).edit().putString(DIRECTORY, directory.toString())
                            .putString(SELECTION, java.util.UUID.randomUUID().toString()).commit() &&
                    directory.equals(writableDirectory(activity))) {
                needsReview = false;
                lastState = "folder_ready";
            } else lastState = "folder_unavailable";
        } catch (RuntimeException error) {
            lastState = "folder_unavailable";
        }
    }

    private static long grantTime(Context context, Uri directory) {
        if (directory == null || !ContentResolver.SCHEME_CONTENT.equals(directory.getScheme())
                || !DocumentsContract.isTreeUri(directory)) return -1;
        for (UriPermission grant : context.getContentResolver().getPersistedUriPermissions()) {
            if (grant.isReadPermission() && grant.isWritePermission() && directory.equals(grant.getUri()))
                return grant.getPersistedTime();
        }
        return -1;
    }

    private static Uri writableDirectory(Context context) {
        try {
            String selected = settings(context).getString(DIRECTORY, "");
            if (selected.isEmpty()) return null;
            Uri directory = Uri.parse(selected);
            return grantTime(context, directory) > 0 ? directory : null;
        } catch (RuntimeException unavailable) {
            return null;
        }
    }

    private static String scope(Context app) {
        // A pre-upgrade, explicitly persisted grant is still independently checked.
        return settings(app).getString(SELECTION, "legacy");
    }

    private static String pendingKey(Context app, Uri directory) {
        return "pending-v1:" + scope(app) + ":" + directory;
    }

    // A provider can return a different document ID on rename, or reuse an ID
    // later. A stored URI is not perpetual ownership of whatever it now names.
    private static String childId(Uri directory, Uri document) {
        try {
            if (document == null || !ContentResolver.SCHEME_CONTENT.equals(document.getScheme())
                    || !directory.getAuthority().equals(document.getAuthority())
                    || !DocumentsContract.isTreeUri(document)
                    || !DocumentsContract.getTreeDocumentId(directory).equals(
                            DocumentsContract.getTreeDocumentId(document))) {
                return "";
            }
            String id = DocumentsContract.getDocumentId(document);
            if (id.isEmpty() || id.equals(DocumentsContract.getTreeDocumentId(directory))
                    || !DocumentsContract.buildDocumentUriUsingTree(directory, id).equals(document)) {
                return "";
            }
            return id;
        } catch (RuntimeException invalid) {
            return "";
        }
    }

    private static boolean matchesBytes(ContentResolver resolver, Uri document,
                                        long length, String digest) throws Exception {
        if (length <= 0 || digest.isEmpty()) {
            return false;
        }
        MessageDigest actual = MessageDigest.getInstance("SHA-256");
        long remaining = length;
        try (InputStream in = resolver.openInputStream(document)) {
            if (in == null) {
                return false;
            }
            byte[] buffer = new byte[128 * 1024];
            for (int count; (count = in.read(buffer)) != -1; ) {
                if (count <= 0 || count > remaining) {
                    return false;
                }
                remaining -= count;
                actual.update(buffer, 0, count);
            }
        }
        return remaining == 0 && digest.equals(Base64.encodeToString(actual.digest(), Base64.NO_WRAP));
    }

    private static boolean matchesName(ContentResolver resolver, Uri document, String name) {
        if (name.isEmpty()) {
            return false;
        }
        try (Cursor cursor = resolver.query(document, new String[] {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE
        }, null, null, null)) {
            return cursor != null && cursor.moveToFirst()
                    && DocumentsContract.getDocumentId(document).equals(cursor.getString(0))
                    && name.equals(cursor.getString(1)) && !cursor.isNull(2)
                    && !DocumentsContract.Document.MIME_TYPE_DIR.equals(cursor.getString(2))
                    && !cursor.moveToNext();
        } catch (RuntimeException unavailable) {
            return false;
        }
    }

    static synchronized String state(Context context) {
        if (writing.get()) return "writing";
        Uri directory = writableDirectory(context);
        if (directory == null) return lastState.equals("folder_unavailable") ? lastState : "no_folder";
        if (needsReview) return "backup_failed";
        try {
            String pending = settings(context).getString(pendingKey(context, directory), "");
            if (!pending.isEmpty()) {
                JSONObject record = new JSONObject(pending);
                return resumable(record.optString("phase")) &&
                        record.optLong("grant") == grantTime(context, directory) ? "backup_pending" : "backup_failed";
            }
        } catch (Exception unreadable) { return "backup_failed"; }
        return lastState.isEmpty() ? "folder_ready" : lastState;
    }

    private static boolean resumable(String phase) {
        return "approved".equals(phase) || "writing".equals(phase) ||
                "renaming".equals(phase) || "published".equals(phase);
    }

    static synchronized boolean shouldQueue(Context context) {
        if (selecting || writing.get() || reserved != null || needsReview) return false;
        Uri directory = writableDirectory(context);
        if (directory == null) return false;
        try {
            String pending = settings(context).getString(pendingKey(context, directory), "");
            if (!pending.isEmpty()) {
                JSONObject record = new JSONObject(pending);
                return resumable(record.optString("phase")) && record.optLong("grant") == grantTime(context, directory);
            }
            return settings(context).getLong("last_day:" + directory, -1) < System.currentTimeMillis() / DAY_MS;
        } catch (Exception badReceipt) { return false; }
    }

    private static JSONArray ownedReceipts(Context context, Uri directory) throws Exception {
        // Never silently replace an unreadable history with a fresh one.
        JSONArray previous = new JSONArray(settings(context).getString("owned:" + directory, "[]"));
        Set<String> identities = new HashSet<>();
        for (int i = 0; i < previous.length(); ++i) {
            JSONObject entry = previous.getJSONObject(i);
            String id = childId(directory, Uri.parse(entry.getString("uri")));
            require(!id.isEmpty() && identities.add(id) && entry.getLong("utc") > 0);
        }
        return previous;
    }

    /**
     * One operation through native SQLite validation, the private byte
     * freeze and a selected SAF tree. The record is written BEFORE every
     * ambiguous remote effect. Never discover a replacement by listing a
     * folder, repeating a create/write/rename or guessing from a filename.
     */
    private static final class Job implements OGDocumentTransfer.TreeGrant {
        final Context app;
        final ContentResolver resolver;
        final SharedPreferences preferences;
        final Uri directory;
        final String key, token;
        final long permissionTime;
        final JSONObject record;
        final OGDocumentTransfer.AutomaticSlot slot;
        final boolean resume;
        OGDocumentTransfer source;
        String durable;
        Uri staged;
        JSONArray previous;

        Job(Context context, OGDocumentTransfer.AutomaticSlot next) throws Exception {
            app = context;
            resolver = app.getContentResolver();
            preferences = settings(app);
            directory = writableDirectory(app);
            permissionTime = grantTime(app, directory);
            require(permissionTime > 0);
            key = pendingKey(app, directory);
            durable = preferences.getString(key, "");
            resume = !durable.isEmpty();
            if (resume) {
                record = new JSONObject(durable);
                require(resumable(record.getString("phase")) &&
                        record.getLong("grant") == permissionTime &&
                        directory.toString().equals(record.getString("tree")) &&
                        record.getLong("utc") > 0 && record.getLong("bytes") > 0 &&
                        record.getString("sha").matches("[0-9a-f]{64}") &&
                        record.getString("witness").matches("[0-9a-f]{64}"));
                token = record.getString("token");
                require(token.matches("[0-9a-f]{32}"));
                slot = new OGDocumentTransfer.AutomaticSlot(app, record.getString("path"),
                        record.getString("name"), false);
                require(slot.file.getParentFile().equals(next.file.getParentFile()));
                source = slot.validated(record.getString("sha"));
            } else {
                token = java.util.UUID.randomUUID().toString().replace("-", "");
                slot = next;
                record = new JSONObject().put("token", token).put("grant", permissionTime)
                        .put("tree", directory.toString()).put("path", slot.path).put("name", slot.name)
                        .put("utc", System.currentTimeMillis());
                save("preparing");
            }
        }

        @Override public void requireCurrent() throws Exception {
            require(!needsReview && key.equals(pendingKey(app, directory)) &&
                    directory.toString().equals(preferences.getString(DIRECTORY, "")) &&
                    permissionTime == grantTime(app, directory));
        }

        void bound() throws Exception {
            requireCurrent();
            require(durable.equals(preferences.getString(key, "")));
        }

        void save(String phase) throws Exception {
            bound();
            String updated = record.put("phase", phase).toString();
            require(preferences.edit().putString(key, updated).commit());
            durable = updated;
        }

        private void unique(Uri uri) throws Exception {
            String id = childId(directory, uri);
            require(!id.isEmpty());
            for (int index = 0; index < previous.length(); ++index) {
                JSONObject entry = previous.optJSONObject(index);
                if (entry != null) require(!id.equals(childId(directory, Uri.parse(entry.optString("uri")))));
            }
        }

        @Override public Uri approveImage(String witness, long bytes, String sha) throws Exception {
            bound();
            require(bytes > 0 && sha.matches("[0-9a-f]{64}"));
            if (resume) {
                require(sha.equals(record.getString("sha")) && bytes == record.getLong("bytes") &&
                        witness.equals(record.getString("witness")));
            } else {
                require("preparing".equals(record.getString("phase")));
                record.put("bytes", bytes).put("sha", sha).put("witness", witness);
                save("approved");
            }
            previous = ownedReceipts(app, directory);
            if (!"approved".equals(record.getString("phase"))) return null; // inspect, never repeat
            require(!record.has("uri"));
            Uri root = DocumentsContract.buildDocumentUriUsingTree(
                    directory, DocumentsContract.getTreeDocumentId(directory));
            save("creating");
            bound();
            staged = DocumentsContract.createDocument(
                    resolver, root, "application/octet-stream", slot.name + ".partial");
            unique(staged);
            require(matchesName(resolver, staged, slot.name + ".partial"));
            return staged;
        }

        @Override public void approveWrite(Uri uri, String name, String node) throws Exception {
            bound();
            require(staged != null && staged.equals(uri) && (slot.name + ".partial").equals(name) &&
                    "creating".equals(record.getString("phase")) && !record.has("uri"));
            unique(uri);
            record.put("uri", uri.toString()).put("node", node);
            save("writing");
        }

        private String digest() throws Exception {
            String text = record.getString("sha");
            byte[] digest = new byte[32];
            for (int i = 0; i < digest.length; ++i)
                digest[i] = (byte) Integer.parseInt(text.substring(2 * i, 2 * i + 2), 16);
            return Base64.encodeToString(digest, Base64.NO_WRAP);
        }

        private void observe(Uri target, String name, long bytes, String digest) throws Exception {
            bound();
            unique(target);
            require(OGDocumentTransfer.sameProviderNode(app, target, record.getString("node"), bytes) &&
                    matchesName(resolver, target, name) && matchesBytes(resolver, target, bytes, digest) &&
                    OGDocumentTransfer.sameProviderNode(app, target, record.getString("node"), bytes) &&
                    matchesName(resolver, target, name));
            bound();
        }

        private void publish() throws Exception {
            source.exportAutomatic(this);
            long length = record.getLong("bytes");
            String digest = digest();
            Uri target = Uri.parse(record.getString("uri"));
            String phase = record.getString("phase");
            if ("writing".equals(phase)) {
                // If interrupted, only an already complete exact partial may
                // continue. A short or changed partial needs renewed review.
                observe(target, slot.name + ".partial", length, digest);
                save("renaming");
                bound();
                target = DocumentsContract.renameDocument(resolver, target, slot.name);
                unique(target);
                record.put("uri", target.toString());
                save("published");
            } else {
                // A completed rename may leave the document ID unchanged.
                // If it changed before we recorded it, we have no authority
                // to locate a presumed replacement or rename a second time.
                require("renaming".equals(phase) || "published".equals(phase));
            }
            observe(target, slot.name, length, digest);
            rememberAndRotate(this, target, length, digest);
            lastState = "backed_up";
            // Cleanup is separate. Leave the exact retained staging image
            // whenever consent, durable registration or file evidence is uncertain.
            try {
                requireCurrent();
                require(!preferences.contains(key) && matchesName(resolver, target, slot.name) &&
                        matchesBytes(resolver, target, length, digest));
                requireCurrent();
                source.retirePublished(record.getString("witness"), record.getString("sha"));
            } catch (Exception retained) { /* completed backup, cleanup deferred */ }
        }

        private void fail() {
            // Retain the receipt and all files. A fresh folder decision
            // issues a distinct scope; it does not transfer the old grant.
            try {
                if (preferences.contains(key) && durable.equals(preferences.getString(key, "")))
                    preferences.edit().putString(key, record.put("phase", "review").toString()).commit();
            } catch (Exception ignored) { /* no implicit discovery */ }
            needsReview = true;
            lastState = "backup_failed";
        }

        boolean start() {
            if (!writing.compareAndSet(false, true)) return false;
            try {
                io.execute(() -> {
                    try { publish(); }
                    catch (Exception lostCustody) { fail(); }
                    finally { writing.set(false); }
                });
                return true;
            } catch (RuntimeException unavailable) {
                writing.set(false);
                fail();
                return false;
            }
        }
    }

    static synchronized String reserve(Context activity, String sourcePath, String name) {
        Context app = activity.getApplicationContext();
        if (!shouldQueue(app)) return "";
        try {
            Job job = new Job(app, new OGDocumentTransfer.AutomaticSlot(app, sourcePath, name, true));
            if (job.resume) return job.start() ? "resumed" : "";
            reserved = job;
            return job.token;
        } catch (Exception invalid) {
            needsReview = true;
            lastState = "backup_failed";
            return "";
        }
    }

    static synchronized boolean pin(String token) {
        if (reserved == null || !reserved.token.equals(token)) return false;
        try {
            reserved.bound();
            reserved.slot.pinForValidation();
            return true;
        } catch (Exception changed) { return false; }
    }

    static synchronized void refuse(String token) {
        if (reserved != null && reserved.token.equals(token)) {
            reserved.fail();
            reserved = null;
        }
    }

    static synchronized boolean queue(Context activity, String sourcePath, String name, String token) {
        Job job = reserved;
        if (job == null || !job.token.equals(token)) return false;
        reserved = null;
        try {
            job.bound();
            require(job.app == activity.getApplicationContext() &&
                    job.slot.path.equals(sourcePath) && job.slot.name.equals(name));
            // Only the native post-validation path can upgrade this
            // unspent reservation to a sealed private image.
            job.source = job.slot.validated("");
            return job.start();
        } catch (Exception lost) {
            job.fail();
            return false;
        }
    }

    private static void rememberAndRotate(Job job, Uri published, long length, String digest) throws Exception {
        ContentResolver resolver = job.resolver;
        Uri directory = job.directory;
        long now = job.record.getLong("utc");
        String name = job.slot.name;
        JSONArray previous = job.previous;
        SharedPreferences preferences = job.preferences;
        String key = "owned:" + directory;
        JSONArray admitted = new JSONArray();
        admitted.put(new JSONObject().put("uri", published.toString()).put("utc", now)
                .put("name", name).put("bytes", length).put("sha256", digest));
        Set<String> seenUris = new HashSet<>();
        seenUris.add(published.toString());
        for (int index = 0; index < previous.length(); ++index) {
            JSONObject entry = previous.optJSONObject(index);
            if (entry == null || entry.optLong("utc") <= 0) {
                continue;
            }
            String uri = entry.optString("uri");
            if (uri.isEmpty() || !seenUris.add(uri) || childId(directory, Uri.parse(uri)).isEmpty()) {
                continue;
            }
            admitted.put(entry);
        }

        // Do not remove any known fallback until this replacement and the
        // previous owned documents are durably registered together.
        job.bound();
        if (!preferences.edit().putString(key, admitted.toString())
                .putLong("last_day:" + directory, now / DAY_MS).remove(job.key).commit()) {
            throw new IllegalStateException("Could not record completed backup ownership.");
        }

        JSONArray kept = new JSONArray();
        kept.put(admitted.getJSONObject(0));
        Set<Long> olderWeeks = new HashSet<>();
        for (int index = 1; index < admitted.length(); ++index) {
            JSONObject entry = admitted.getJSONObject(index);
            long week = entry.optLong("utc") / (7 * DAY_MS);
            boolean keep = index < DAILY_SNAPSHOTS
                    || (!olderWeeks.contains(week) && olderWeeks.size() < WEEKLY_SNAPSHOTS && olderWeeks.add(week));
            // Legacy receipts prove no byte identity. Keep their files intact.
            Uri old = Uri.parse(entry.optString("uri"));
            if (keep || !eligibleForRemoval(job, published, length, digest, old, entry)
                    || !deleteOwnedDocument(resolver, old)) {
                kept.put(entry);
            }
        }
        // A failed cleanup receipt cannot undo the prior durable admission.
        // Retaining stale entries is safer than losing ownership of a live backup.
        preferences.edit().putString(key, kept.toString()).commit();
    }

    private static boolean deleteOwnedDocument(ContentResolver resolver, Uri document) {
        try {
            return DocumentsContract.deleteDocument(resolver, document);
        } catch (Exception ignored) {
            return false;
        }
    }

    private static boolean eligibleForRemoval(Job job, Uri published, long length, String digest,
                                              Uri old, JSONObject entry) {
        try {
            job.requireCurrent();
            Uri directory = job.directory;
            ContentResolver resolver = job.resolver;
            String oldId = childId(directory, old);
            if (oldId.isEmpty() || oldId.equals(childId(directory, published)) ||
                    entry.optLong("bytes") <= 0 || entry.optString("sha256").isEmpty()) return false;
            require(matchesName(resolver, published, job.slot.name) && matchesBytes(resolver, published, length, digest)
                    && OGDocumentTransfer.sameProviderNode(job.app, published, job.record.getString("node"), length)
                    && matchesName(resolver, old, entry.optString("name"))
                    && matchesBytes(resolver, old, entry.optLong("bytes"), entry.optString("sha256"))
                    && matchesName(resolver, old, entry.optString("name")));
            job.requireCurrent();
            return true;
        } catch (Exception unavailable) {
            return false;
        }
    }
}
