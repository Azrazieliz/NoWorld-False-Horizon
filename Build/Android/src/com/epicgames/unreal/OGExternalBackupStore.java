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

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;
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

    static void pickFolder(Activity activity, int requestCode) {
        activity.runOnUiThread(() -> {
            try {
                Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                picker.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
                activity.startActivityForResult(picker, requestCode);
            } catch (RuntimeException error) {
                lastState = "folder_unavailable";
            }
        });
    }

    static void acceptFolder(Activity activity, int resultCode, Intent data) {
        if (resultCode != Activity.RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        Uri directory = data.getData();
        int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        if (flags != (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION)
                || !ContentResolver.SCHEME_CONTENT.equals(directory.getScheme())
                || !DocumentsContract.isTreeUri(directory)) {
            lastState = "folder_unavailable";
            return;
        }
        try {
            activity.getContentResolver().takePersistableUriPermission(directory, flags);
            lastState = settings(activity).edit().putString(DIRECTORY, directory.toString()).commit()
                    && directory.equals(writableDirectory(activity)) ? "folder_ready" : "folder_unavailable";
        } catch (RuntimeException error) {
            lastState = "folder_unavailable";
        }
    }

    private static Uri writableDirectory(Context context) {
        try {
            String selected = settings(context).getString(DIRECTORY, "");
            if (selected.isEmpty()) {
                return null;
            }
            Uri directory = Uri.parse(selected);
            if (!ContentResolver.SCHEME_CONTENT.equals(directory.getScheme())
                    || !DocumentsContract.isTreeUri(directory)) {
                return null;
            }
            for (UriPermission permission : context.getContentResolver().getPersistedUriPermissions()) {
                if (permission.isReadPermission() && permission.isWritePermission()
                        && directory.equals(permission.getUri())) {
                    return directory;
                }
            }
        } catch (RuntimeException unavailable) {
            return null; // A lost provider must not escape through a JNI state query.
        }
        return null;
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

    static String state(Context context) {
        if (writing.get()) {
            return "writing";
        }
        if (writableDirectory(context) == null) {
            return lastState.equals("folder_unavailable") ? lastState : "no_folder";
        }
        return lastState.isEmpty() ? "folder_ready" : lastState;
    }

    static boolean shouldQueue(Context context) {
        Uri directory = writableDirectory(context);
        return directory != null && !writing.get()
                && settings(context).getLong("last_day:" + directory, -1) < System.currentTimeMillis() / DAY_MS;
    }

    private static JSONArray ownedReceipts(Context context, Uri directory) {
        try {
            return new JSONArray(settings(context).getString("owned:" + directory, "[]"));
        } catch (Exception unreadable) {
            // Continue making new snapshots. Never try to reconstruct deletion
            // authority from filenames or a listing of the player's directory.
            return new JSONArray();
        }
    }

    static void queue(Context activity, String sourcePath, String name) {
        Context context = activity.getApplicationContext();
        File source = new File(sourcePath);
        Uri directory = writableDirectory(context);
        if (directory == null || !writing.compareAndSet(false, true)) {
            source.delete();
            return;
        }
        io.execute(() -> {
            ContentResolver resolver = context.getContentResolver();
            Uri staged = null;
            try {
                Uri root = DocumentsContract.buildDocumentUriUsingTree(
                        directory, DocumentsContract.getTreeDocumentId(directory));
                long length = source.length();
                if (length <= 0 || !directory.equals(writableDirectory(context))) {
                    throw new IllegalStateException("Backup source or selected folder unavailable.");
                }
                Uri created = DocumentsContract.createDocument(
                        resolver, root, "application/octet-stream", name + ".partial");
                String createdId = childId(directory, created);
                if (createdId.isEmpty()) {
                    throw new IllegalStateException("Could not create backup document.");
                }
                // Refuse to open an already-owned backup with the provider's
                // truncating write mode, even if it is presented as a new file.
                JSONArray previous = ownedReceipts(context, directory);
                for (int index = 0; index < previous.length(); ++index) {
                    JSONObject entry = previous.optJSONObject(index);
                    if (entry != null && createdId.equals(childId(directory, Uri.parse(entry.optString("uri"))))) {
                        throw new IllegalStateException("Provider reused an existing backup.");
                    }
                }
                staged = created;
                MessageDigest expected = MessageDigest.getInstance("SHA-256");
                try (InputStream in = new FileInputStream(source);
                     OutputStream out = resolver.openOutputStream(staged, "w")) {
                    if (out == null) {
                        throw new IllegalStateException("Could not open backup document.");
                    }
                    byte[] buffer = new byte[128 * 1024];
                    for (int count; (count = in.read(buffer)) != -1; ) {
                        out.write(buffer, 0, count);
                        expected.update(buffer, 0, count);
                    }
                    out.flush();
                }
                String digest = Base64.encodeToString(expected.digest(), Base64.NO_WRAP);
                if (!matchesBytes(resolver, staged, length, digest)) {
                    throw new IllegalStateException("Backup content was altered during transfer.");
                }
                // Once rename starts even an exception can mean publication
                // succeeded remotely. Never delete the old handle in that case.
                Uri ready = staged;
                staged = null;
                Uri published = DocumentsContract.renameDocument(resolver, ready, name);
                if (childId(directory, published).isEmpty()
                        || !matchesBytes(resolver, published, length, digest)
                        || !directory.equals(writableDirectory(context))) {
                    throw new IllegalStateException("Could not verify published backup document.");
                }
                long now = System.currentTimeMillis();
                rememberAndRotate(context, resolver, directory, published, now, name, length, digest, previous);
                if (directory.equals(writableDirectory(context))) {
                    lastState = "backed_up";
                }
            } catch (Exception error) {
                if (directory.equals(writableDirectory(context))) {
                    if (staged != null && matchesName(resolver, staged, name + ".partial")) {
                        deleteOwnedDocument(resolver, staged);
                    }
                    lastState = "backup_failed";
                }
            } finally {
                source.delete(); // Only the dedicated internal staging snapshot owned by this transfer.
                writing.set(false);
            }
        });
    }

    private static void rememberAndRotate(Context context, ContentResolver resolver,
                                          Uri directory, Uri published, long now, String name,
                                          long length, String digest, JSONArray previous) throws Exception {
        SharedPreferences preferences = settings(context);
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
        if (!preferences.edit().putString(key, admitted.toString()).commit()) {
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
            if (keep || !eligibleForRemoval(context, resolver, directory, published, old, entry)
                    || !deleteOwnedDocument(resolver, old)) {
                kept.put(entry);
            }
        }
        // A failed cleanup receipt cannot undo the prior durable admission.
        // Retaining stale entries is safer than losing ownership of a live backup.
        preferences.edit().putString(key, kept.toString()).putLong("last_day:" + directory, now / DAY_MS).commit();
    }

    private static boolean deleteOwnedDocument(ContentResolver resolver, Uri document) {
        try {
            return DocumentsContract.deleteDocument(resolver, document);
        } catch (Exception ignored) {
            return false;
        }
    }

    private static boolean eligibleForRemoval(Context context, ContentResolver resolver, Uri directory,
                                              Uri published, Uri old, JSONObject entry) {
        try {
            String oldId = childId(directory, old);
            return !oldId.isEmpty() && !oldId.equals(childId(directory, published))
                    && directory.equals(writableDirectory(context))
                    && matchesName(resolver, old, entry.optString("name"))
                    && matchesBytes(resolver, old, entry.optLong("bytes"), entry.optString("sha256"))
                    && directory.equals(writableDirectory(context));
        } catch (Exception unavailable) {
            return false;
        }
    }
}
