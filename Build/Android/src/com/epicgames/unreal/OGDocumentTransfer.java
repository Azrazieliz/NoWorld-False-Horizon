package com.epicgames.unreal;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;

import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.UUID;

/**
 * One manual Android Files operation. Capture only the app-controlled
 * selection at launch. All streaming, verification and SAF operations run
 * on the serial document worker; the Activity is never retained.
 *
 * This is byte custody, not a World validation, signed-content admission,
 * canonical restore or grant to reuse the provider document.
 */
final class OGDocumentTransfer {
    private static final int NO_FOLLOW = OsConstants.O_CLOEXEC | OsConstants.O_NOFOLLOW;
    private static final int READ = Intent.FLAG_GRANT_READ_URI_PERMISSION;
    private static final int WRITE = Intent.FLAG_GRANT_WRITE_URI_PERMISSION;
    private final Context context;
    private final boolean exporting, archive, automatic;
    private final String expected;
    private final long maximum;
    private final File file, parent;
    private final StructStat parentId, original;
    private static final String[] SIDECARS = {"-wal", "-journal", "-shm"};
    private final StructStat[] sidecars = new StructStat[SIDECARS.length];
    final String requestedPath;
    String problem = "error";
    String detail = "";

    private static void check(boolean ok) throws IOException {
        if (!ok) throw new IOException("document changed or not verifiable");
    }

    private static boolean sameNode(StructStat a, StructStat b) {
        return a != null && b != null && a.st_ino != 0 && a.st_ino == b.st_ino &&
                a.st_dev == b.st_dev && a.st_mode == b.st_mode && a.st_uid == b.st_uid &&
                a.st_gid == b.st_gid;
    }

    private static boolean regular(StructStat file) {
        return file != null && file.st_ino != 0 && file.st_nlink == 1 &&
                OsConstants.S_ISREG(file.st_mode) && file.st_size >= 0;
    }

    private static boolean unchanged(StructStat a, StructStat b) {
        if (a == null || b == null) return a == b;
        if (!sameNode(a, b) || !regular(a) || !regular(b) || a.st_size != b.st_size ||
                a.st_mtime != b.st_mtime || a.st_ctime != b.st_ctime) return false;
        return android.os.Build.VERSION.SDK_INT < 30 ||
                (a.st_mtim.tv_nsec == b.st_mtim.tv_nsec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec);
    }

    private static StructStat present(File path) throws ErrnoException {
        try { return Os.lstat(path.getPath()); }
        catch (ErrnoException error) {
            if (error.errno == OsConstants.ENOENT) return null;
            throw error;
        }
    }

    private static File within(File root, String path) throws Exception {
        if (root == null) return null;
        File base = root.getCanonicalFile();
        String prefix = root.getAbsolutePath() + "/";
        if (!path.startsWith(prefix)) prefix = base.getPath() + "/";
        if (!path.startsWith(prefix)) return null;
        File child = new File(base, path.substring(prefix.length()));
        check(child.equals(child.getCanonicalFile()));
        // A missing leaf is allowed; every existing ancestor must be a
        // directory below the physical app root, not a redirect.
        for (File dir = child.getParentFile(); !base.equals(dir); dir = dir.getParentFile())
            check(dir != null && OsConstants.S_ISDIR(Os.lstat(dir.getPath()).st_mode));
        return child;
    }

    private static File appFile(Context context, String path) throws Exception {
        check(path != null && path.startsWith("/") && !path.contains("/../") &&
                !path.contains("/./") && !path.contains("//") && !path.contains("\\") &&
                path.indexOf('\0') < 0);
        File found = within(context.getFilesDir(), path);
        if (found == null) found = within(context.getNoBackupFilesDir(), path);
        if (found == null) for (File root : context.getExternalFilesDirs(null)) {
            found = within(root, path);
            if (found != null) break;
        }
        check(found != null);
        return found;
    }

    /** Unique staging area claimed before SQLite creates the snapshot.
     * A resumed slot is accepted only with the recorded post-validation
     * stamp and SHA, never by directory enumeration or by file name alone. */
    static final class AutomaticSlot {
        final Context app;
        final String path, name;
        final File file;
        final StructStat parent;
        private final boolean fresh;
        private StructStat awaitingValidation;

        AutomaticSlot(Context context, String path, String name, boolean fresh) throws Exception {
            this.app = context;
            this.path = path;
            this.name = name;
            this.fresh = fresh;
            file = appFile(context, path);
            check(name.matches("NoWorld_Auto_[0-9]{8}T[0-9]{6}Z_[0-9a-fA-F]{32}\\.db") &&
                    name.equalsIgnoreCase(file.getName()) &&
                    file.getParentFile().getPath().toLowerCase(Locale.ROOT).endsWith("/offlinegame/autorecoverystaging"));
            parent = Os.lstat(file.getParent());
            check(OsConstants.S_ISDIR(parent.st_mode));
            if (fresh) {
                check(present(file) == null);
                for (String suffix : SIDECARS) check(present(new File(file.getPath() + suffix)) == null);
            }
        }

        void pinForValidation() throws Exception {
            check(fresh && awaitingValidation == null && file.equals(file.getCanonicalFile()) &&
                    sameNode(parent, Os.lstat(file.getParent())));
            StructStat found = present(file);
            check(regular(found) && found.st_size > 0);
            awaitingValidation = found;
        }

        OGDocumentTransfer validated(String pinnedDigest) throws Exception {
            OGDocumentTransfer selected = new OGDocumentTransfer(app, true, path, pinnedDigest, 0, this);
            // Native validation can checkpoint SQLite pages. It may not
            // replace the file we admitted to the validator.
            check(fresh ? pinnedDigest.isEmpty() && sameNode(awaitingValidation, selected.original)
                        : pinnedDigest.matches("[0-9a-f]{64}"));
            return selected;
        }
    }

    interface TreeGrant {
        Uri approveImage(String witness, long bytes, String sha) throws Exception;
        void approveWrite(Uri uri, String name, String providerNode) throws Exception;
        void requireCurrent() throws Exception;
    }

    private static String node(StructStat s) {
        return s.st_dev + ":" + s.st_ino + ":" + s.st_mode + ":" + s.st_uid + ":" + s.st_gid;
    }

    private static String stamp(StructStat s) {
        if (s == null) return "-";
        String times = android.os.Build.VERSION.SDK_INT < 30 ? "" : ":" + s.st_mtim.tv_nsec + ":" + s.st_ctim.tv_nsec;
        return node(s) + ":" + s.st_nlink + ":" + s.st_size + ":" + s.st_mtime + ":" + s.st_ctime + times;
    }

    private String witness() throws Exception {
        StringBuilder selected = new StringBuilder(node(parentId)).append('|').append(stamp(original));
        for (StructStat sidecar : sidecars) selected.append('|').append(stamp(sidecar));
        return hex(MessageDigest.getInstance("SHA-256").digest(
                selected.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8)));
    }

    static boolean sameProviderNode(Context app, Uri uri, String expected, long bytes) throws Exception {
        try (ParcelFileDescriptor fd = app.getContentResolver().openFileDescriptor(uri, "r")) {
            if (fd == null) return false;
            StructStat actual = Os.fstat(fd.getFileDescriptor());
            return regular(actual) && expected.equals(node(actual)) && actual.st_size == bytes;
        }
    }

    OGDocumentTransfer(Context app, boolean out, String path, String digest, long limit) throws Exception {
        this(app, out, path, digest, limit, null);
    }

    private OGDocumentTransfer(Context app, boolean out, String path, String digest, long limit,
                               AutomaticSlot slot) throws Exception {
        check(app != null && limit >= 0 && digest != null);
        exporting = out;
        automatic = slot != null;
        context = app;
        requestedPath = path;
        maximum = limit;
        file = appFile(context, path);
        parent = file.getParentFile();
        parentId = Os.lstat(parent.getPath());
        original = present(file);
        check(OsConstants.S_ISDIR(parentId.st_mode) && (original == null || regular(original)));
        String local = file.getPath().toLowerCase(Locale.ROOT);
        if (automatic) {
            check(out && limit == 0 && original != null && original.st_size > 0 &&
                    slot.file.equals(file) && sameNode(slot.parent, parentId) &&
                    (digest.isEmpty() || digest.matches("[0-9a-f]{64}")));
            archive = false;
            expected = digest;
        } else if (out) {
            check(original != null && original.st_size > 0 && limit == 0);
            archive = digest.startsWith("sha256:");
            if (archive) {
                check(digest.matches("sha256:[0-9a-fA-F]{64}") && local.endsWith("/content.pak") &&
                        (local.contains("/offlinegameoptionalpackages/artifacts/") ||
                         local.contains("/offlinegame/packages/artifacts/")));
            } else {
                // Native recovery owns the exact entry, generated ID and
                // validation state. Never accept the live database here.
                check(digest.matches("[0-9a-fA-F]{32}") && local.matches(
                        ".*/offlinegame/(snapshots|manualbackups|migrationrecovery|exportstaging|import|importrecovery)/[^/]+\\.db"));
            }
            expected = (archive ? digest.substring(7) : digest).toLowerCase(Locale.ROOT);
        } else {
            archive = !digest.isEmpty();
            expected = digest;
            if (archive) {
                check(limit == 0 && digest.matches("[0-9a-f]{64}") &&
                        (local.matches(".*/offlinegame/deliverystaging/[0-9a-f]{32}/content\\.pak") ||
                         (original == null && local.matches(".*/offlinegame/packageintake/repair-[0-9a-f]{64}/[0-9a-f]{32}/content\\.pak"))));
            } else if (limit > 0) {
                check(local.matches(".*/offlinegame/deliverystaging/[0-9a-f]{32}/chosen\\.json"));
            } else {
                check(original == null && local.matches(".*/offlinegame/import/[0-9a-f]{32}\\.db"));
            }
        }
        // Same standalone-image rule as OGRecoveryImageCustody. SQLite's
        // NO_CKPT_ON_CLOSE may leave a shared-memory index and an empty
        // WAL after a successful TRUNCATE checkpoint. Neither supplies pages.
        if (exporting && !archive) for (int i = 0; i < SIDECARS.length; ++i) {
            StructStat item = present(new File(file.getPath() + SIDECARS[i]));
            check(item == null || (regular(item) && (i == 2 || item.st_size == 0)));
            sidecars[i] = item;
        }
        current();
    }

    private void current() throws Exception {
        check(parent.equals(parent.getCanonicalFile()) && sameNode(parentId, Os.lstat(parent.getPath())) &&
                unchanged(original, present(file)));
        if (exporting && !archive) {
            for (int i = 0; i < SIDECARS.length; ++i)
                check(unchanged(sidecars[i], present(new File(file.getPath() + SIDECARS[i]))));
        }
    }

    /** The URI stays in this request. A name is not an identity. */
    private final class Pick {
        final Uri uri;
        final String id, name, mime;
        final long size;
        Pick(Uri selected, int grants) throws Exception {
            uri = selected;
            int need = exporting ? READ | WRITE : READ;
            check(uri != null && "content".equals(uri.getScheme()) && DocumentsContract.isDocumentUri(context, uri) &&
                    (grants & need) == need && context.checkUriPermission(uri, android.os.Process.myPid(),
                        android.os.Process.myUid(), need) == PackageManager.PERMISSION_GRANTED);
            String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
                    Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE, Document.COLUMN_FLAGS};
            try (Cursor row = context.getContentResolver().query(uri, columns, null, null, null)) {
                check(row != null && row.moveToFirst());
                id = row.getString(row.getColumnIndexOrThrow(columns[0]));
                name = row.getString(row.getColumnIndexOrThrow(columns[1]));
                mime = row.getString(row.getColumnIndexOrThrow(columns[2]));
                int sizeColumn = row.getColumnIndexOrThrow(columns[3]);
                size = row.isNull(sizeColumn) ? -1 : row.getLong(sizeColumn);
                int flags = row.getInt(row.getColumnIndexOrThrow(columns[4]));
                check(id != null && !id.isEmpty() && id.equals(DocumentsContract.getDocumentId(uri)) &&
                        name != null && !name.isEmpty() && mime != null && !mime.isEmpty() &&
                        !Document.MIME_TYPE_DIR.equals(mime) && size >= -1 &&
                        (!exporting || (flags & Document.FLAG_SUPPORTS_WRITE) != 0) && !row.moveToNext());
            }
        }

        void recheck(int grants, long length) throws Exception {
            Pick now = new Pick(uri, grants);
            check(id.equals(now.id) && name.equals(now.name) && mime.equals(now.mime) &&
                    (now.size == -1 || now.size == length));
        }
    }

    private static final class Image {
        long length;
        byte[] sha;
    }

    private static String hex(byte[] digest) {
        StringBuilder text = new StringBuilder(digest.length * 2);
        for (byte b : digest) {
            text.append(Character.forDigit((b >>> 4) & 15, 16));
            text.append(Character.forDigit(b & 15, 16));
        }
        return text.toString();
    }

    // One bounded buffer for every pass. Calculate the sidecar-catalog
    // identity separately from end-to-end SHA-256 and never let a provider
    // extend a readback past the expected image length.
    private Image copy(InputStream picker, FileDescriptor in, FileDescriptor out,
                       File volume, long length, Image prior, byte[] block) throws Exception {
        return copy(picker, in, out, volume, length, prior, block, null);
    }

    private Image copy(InputStream picker, FileDescriptor in, FileDescriptor out, File volume,
                       long length, Image prior, byte[] block, TreeGrant authority) throws Exception {
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        MessageDigest md5 = exporting && !archive && !automatic ? MessageDigest.getInstance("MD5") : null;
        long available = volume == null ? 0 : volume.getUsableSpace();
        long leave = available / 16;
        boolean reserveInstall = !exporting && archive;
        if (volume != null && length > 0)
            check(length < (available - leave) / (reserveInstall ? 2 : 1));
        Image image = new Image();
        while (true) {
            int n = picker == null ? Os.read(in, block, 0, block.length) : picker.read(block);
            if (picker == null ? n == 0 : n == -1) break;
            if (n <= 0 || n > Long.MAX_VALUE - image.length ||
                    (maximum > 0 && n > maximum - image.length) ||
                    (length >= 0 && n > length - image.length)) {
                problem = "invalid_document";
                throw new IOException("document length");
            }
            image.length += n;
            if (volume != null) {
                long free = volume.getUsableSpace();
                // Include the eventual installed archive without assuming
                // the provider can or will predict its final byte count.
                check(free > leave && n < free - leave &&
                        (!reserveInstall || image.length < free - leave - n));
            }
            sha.update(block, 0, n);
            if (md5 != null) md5.update(block, 0, n);
            if (out != null) {
                if (authority != null) authority.requireCurrent();
                for (int done = 0; done < n; ) {
                    int wrote = Os.write(out, block, done, n - done);
                    check(wrote > 0);
                    done += wrote;
                }
            }
        }
        if (image.length == 0 || (length >= 0 && image.length != length)) {
            problem = "invalid_document";
            throw new IOException("document truncated or empty");
        }
        image.sha = sha.digest();
        if (!expected.isEmpty() && !expected.equals(hex(md5 == null ? image.sha : md5.digest()))) {
            problem = "wrong_revision";
            throw new IOException("unapproved revision");
        }
        check(prior == null || (prior.length == image.length && MessageDigest.isEqual(prior.sha, image.sha)));
        if (out != null) Os.fsync(out);
        return image;
    }

    private static void rewind(FileDescriptor fd) throws Exception {
        check(Os.lseek(fd, 0, OsConstants.SEEK_SET) == 0);
    }

    /** A temp is exclusively ours only while its descriptor and name agree.
     * Preserve uncertain copies. Never clean a user-selected provider URI. */
    private static final class Temporary implements AutoCloseable {
        final File path;
        final FileDescriptor fd;
        private boolean named = true;

        Temporary(File directory) throws Exception {
            check(directory.equals(directory.getCanonicalFile()) &&
                    OsConstants.S_ISDIR(Os.lstat(directory.getPath()).st_mode));
            path = new File(directory, "og-pick-" + UUID.randomUUID() + ".pending");
            fd = Os.open(path.getPath(), NO_FOLLOW | OsConstants.O_RDWR |
                    OsConstants.O_CREAT | OsConstants.O_EXCL, 0600);
        }

        StructStat verify() throws Exception {
            StructStat current = Os.fstat(fd);
            check(named && regular(current) && path.equals(path.getCanonicalFile()) &&
                    unchanged(current, present(path)));
            return current;
        }

        void detach() throws Exception {
            verify();
            Os.unlink(path.getPath());
            named = false;
        }

        void publish(File target) throws Exception {
            Os.rename(path.getPath(), target.getPath());
            named = false;
        }

        @Override public void close() {
            if (named) try { detach(); } catch (Exception ignored) { /* no path-only cleanup */ }
            try { Os.close(fd); } catch (Exception ignored) { /* already flushed and read back */ }
        }
    }

    private void importDocument(Pick pick, int grants, byte[] block) throws Exception {
        if (pick.size == 0 || (maximum > 0 && pick.size > maximum)) {
            problem = "invalid_document";
            throw new IOException("unsupported length");
        }
        current();
        try (Temporary staged = new Temporary(parent)) {
            staged.verify();
            Image incoming;
            try (InputStream in = context.getContentResolver().openInputStream(pick.uri)) {
                check(in != null);
                incoming = copy(in, null, staged.fd, parent, pick.size, null, block);
            }
            StructStat saved = staged.verify();
            check(saved.st_size == incoming.length);
            FileDescriptor readback = Os.open(staged.path.getPath(), NO_FOLLOW | OsConstants.O_RDONLY, 0);
            try {
                check(unchanged(saved, Os.fstat(readback)));
                copy(null, readback, null, null, incoming.length, incoming, block);
                check(unchanged(saved, Os.fstat(readback)));
            } finally { Os.close(readback); }
            pick.recheck(grants, incoming.length);
            // No old selection or draft is displaced by an incomplete
            // read, low-space failure, changed slot or unverifiable image.
            current();
            check(unchanged(saved, staged.verify()));
            staged.publish(file);
            StructStat published = present(file);
            check(regular(published) && sameNode(saved, published) &&
                    published.st_size == saved.st_size && unchanged(published, Os.fstat(staged.fd)) &&
                    sameNode(parentId, Os.lstat(parent.getPath())));
        }
    }

    private void exportDocument(Pick pick, int grants, byte[] block, TreeGrant tree) throws Exception {
        current();
        Image image;
        StructStat target = null;
        ParcelFileDescriptor output = null;
        try (Temporary staging = new Temporary(context.getCacheDir().getCanonicalFile())) {
            staging.detach();
            if (tree == null) {
                // Manual selection: hold the original empty destination
                // throughout staging, not a second lookup by name.
                check(pick != null && pick.size <= 0);
                output = context.getContentResolver().openFileDescriptor(pick.uri, "rw");
                check(output != null);
                target = Os.fstat(output.getFileDescriptor());
                check(regular(target) && target.st_size == 0);
            }
            FileDescriptor source = Os.open(file.getPath(), NO_FOLLOW | OsConstants.O_RDONLY, 0);
            try {
                check(unchanged(original, Os.fstat(source)));
                image = copy(null, source, staging.fd, staging.path.getParentFile(), original.st_size, null, block);
                check(unchanged(original, Os.fstat(source)));
            } finally { Os.close(source); }
            rewind(staging.fd);
            copy(null, staging.fd, null, null, image.length, image, block);
            rewind(staging.fd);
            current();

            if (tree != null) {
                Uri automaticTarget = tree.approveImage(witness(), image.length, hex(image.sha));
                if (automaticTarget == null) return; // existing attempt: confirm only, never write twice
                pick = new Pick(automaticTarget, grants);
                check(pick.size <= 0);
                output = context.getContentResolver().openFileDescriptor(pick.uri, "rw");
                check(output != null);
                target = Os.fstat(output.getFileDescriptor());
                check(regular(target) && target.st_size == 0);
                tree.approveWrite(pick.uri, pick.name, node(target));
            }

            // "rw" is non-truncating. Verify the selected document, held
            // handle and an independent open just before first disclosure.
            FileDescriptor out = output.getFileDescriptor();
            try (ParcelFileDescriptor fresh = context.getContentResolver().openFileDescriptor(pick.uri, "r")) {
                check(fresh != null && unchanged(target, Os.fstat(fresh.getFileDescriptor())));
            }
            pick.recheck(grants, 0);
            if (tree != null) tree.requireCurrent();
            current();
            check(unchanged(target, Os.fstat(out)));
            rewind(out);
            copy(null, staging.fd, out, null, image.length, image, block, tree);
            StructStat written = Os.fstat(out);
            check(regular(written) && sameNode(target, written) && written.st_size == image.length);
            target = written;
        } finally {
            if (output != null) output.close();
        }
        pick.recheck(grants, image.length);
        if (tree != null) tree.requireCurrent();
        try (ParcelFileDescriptor verify = context.getContentResolver().openFileDescriptor(pick.uri, "r")) {
            check(verify != null);
            FileDescriptor readback = verify.getFileDescriptor();
            StructStat opened = Os.fstat(readback);
            check(regular(opened) && sameNode(target, opened) && opened.st_size == image.length);
            rewind(readback);
            copy(null, readback, null, null, image.length, image, block);
            check(unchanged(opened, Os.fstat(readback)));
        }
        pick.recheck(grants, image.length);
    }

    void exportAutomatic(TreeGrant authority) throws Exception {
        check(automatic && authority != null);
        exportDocument(null, READ | WRITE, new byte[256 * 1024], authority);
    }

    // Only an exclusively reserved staging snapshot, never a manual,
    // catalogued or canonical World. Call after durable provider admission.
    void retirePublished(String approvedWitness, String approvedSha) throws Exception {
        check(automatic && approvedWitness.equals(witness()));
        current();
        FileDescriptor source = Os.open(file.getPath(), NO_FOLLOW | OsConstants.O_RDONLY, 0);
        try {
            check(unchanged(original, Os.fstat(source)));
            Image actual = copy(null, source, null, null, original.st_size, null, new byte[256 * 1024]);
            check(approvedSha.equals(hex(actual.sha)) && unchanged(original, Os.fstat(source)));
            current();
            // These are our previously absent, uniquely generated sidecars,
            // not a wildcard. Never touch a newly appeared or changed one.
            for (int i = 0; i < SIDECARS.length; ++i) {
                File item = new File(file.getPath() + SIDECARS[i]);
                check(sameNode(parentId, Os.lstat(parent.getPath())) &&
                        unchanged(sidecars[i], present(item)) && unchanged(original, present(file)));
                if (sidecars[i] != null) Os.unlink(item.getPath());
            }
            check(sameNode(parentId, Os.lstat(parent.getPath())) && unchanged(original, present(file)) &&
                    unchanged(original, Os.fstat(source)));
            for (String tail : SIDECARS) check(present(new File(file.getPath() + tail)) == null);
            Os.unlink(file.getPath());
        } finally { Os.close(source); }
    }

    boolean transfer(Uri uri, int grants) {
        try {
            Pick pick = new Pick(uri, grants);
            byte[] block = new byte[256 * 1024];
            check(!automatic);
            if (exporting) exportDocument(pick, grants, block, null);
            else importDocument(pick, grants, block);
            return true;
        } catch (Exception failure) {
            detail = exporting ?
                    "Could not verify the export. Keep the local copy and choose a new writable document in Android Files." :
                    "Could not verify the selection. Check the file and free space, then choose it again.";
            return false;
        }
    }
}
