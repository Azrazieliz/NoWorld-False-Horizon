package com.epicgames.unreal;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.util.JsonReader;
import android.util.JsonToken;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.security.DigestInputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Read-only SAF staging of publish_signed_collection.py output.
 *
 * The unsigned index is a locator, not authorization. Nothing here mounts,
 * activates, installs, trusts a key, or writes to the selected tree. Native
 * review reopens staged bytes and authenticates each envelope independently.
 */
final class OGSignedDeliveryFolder {
    private static final String INDEX = "delivery_index.json";
    private static final String CATALOG = "distribution_catalog.json";
    private static final String ENVELOPE = "delivery.json";
    private static final String PAK = "content.pak";
    private final ContentResolver resolver;
    private final File root;
    private final long maximumDocument;
    private final String choice;
    private final Set<String> documents = new HashSet<>();
    private volatile boolean cancelled;
    private volatile int complete;
    private volatile int total;
    private volatile String stageId = "";
    private volatile String problem = "";
    private Uri tree;
    // Keep room for the native install copies while staging multiple Paks.
    // Count actual bytes instead of assuming every provider reports a size.
    private long requiredInstallBytes;

    OGSignedDeliveryFolder(ContentResolver resolver, File stagingRoot, long maximumDocument, String choice) {
        this.resolver = resolver;
        this.root = stagingRoot;
        this.maximumDocument = maximumDocument;
        this.choice = choice;
    }

    void cancel() { cancelled = true; }

    String status() {
        return (stageId.isEmpty() ? "-" : stageId) + "|" + complete + "|" + total + "|"
                + (problem.isEmpty() ? "-" : problem);
    }

    private static final class Entry {
        String ordinal;
        String envelopeHash;
        String archiveHash;
    }

    private void check(boolean allowed) throws IOException {
        if (cancelled) throw new IOException("cancelled");
        if (!allowed) throw new IOException("invalid delivery folder");
    }

    private static String hex(byte[] bytes) {
        StringBuilder text = new StringBuilder(2 * bytes.length);
        for (byte value : bytes) {
            text.append(Character.forDigit((value & 0xff) >>> 4, 16));
            text.append(Character.forDigit(value & 15, 16));
        }
        return text.toString();
    }

    private static String ordinal(int n) {
        return String.format(Locale.ROOT, "%04d", n);
    }

    private static boolean sha(String value) {
        return value != null && value.length() == 64 && value.matches("[0-9a-f]{64}");
    }

    private void reserve(File parent, long adding, boolean archive) throws IOException {
        long available = parent.getUsableSpace();
        if (available <= requiredInstallBytes || adding < 0 ||
                adding > (available - requiredInstallBytes) / (archive ? 2 : 1)) {
            problem = "space";
            throw new IOException("insufficient space");
        }
    }

    private File local(File parent, String leaf) throws IOException {
        File child = new File(parent, leaf);
        // Only locally generated numeric or fixed path components enter here.
        check(child.equals(child.getCanonicalFile()) && parent.equals(child.getParentFile()));
        return child;
    }

    private File directory(File parent, String leaf) throws IOException {
        File child = local(parent, leaf);
        check(child.isDirectory() || child.mkdir());
        return child;
    }

    private Map<String, Uri> children(Uri parent, Set<String> files, Set<String> directories) throws IOException {
        return children(parent, files, directories, false);
    }

    private Map<String, Uri> children(Uri parent, Set<String> files, Set<String> directories, boolean catalog)
            throws IOException {
        Uri listing = DocumentsContract.buildChildDocumentsUriUsingTree(
                tree, DocumentsContract.getDocumentId(parent));
        Map<String, Uri> selected = new HashMap<>();
        try (Cursor cursor = resolver.query(listing, new String[] {
                Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE
        }, null, null, null)) {
            check(cursor != null);
            while (cursor.moveToNext()) {
                check(true);
                String name = cursor.getString(1);
                boolean folder = directories.contains(name);
                if (!folder && !files.contains(name) && !(catalog && CATALOG.equals(name))) continue;
                String id = cursor.getString(0);
                check(id != null && !id.isEmpty() && !selected.containsKey(name) && documents.add(id)
                        && folder == Document.MIME_TYPE_DIR.equals(cursor.getString(2)));
                selected.put(name, DocumentsContract.buildDocumentUriUsingTree(tree, id));
            }
        }
        check(selected.keySet().containsAll(files) && selected.keySet().containsAll(directories));
        return selected;
    }

    private ArrayList<Entry> parse(File index) throws IOException {
        ArrayList<Entry> entries = new ArrayList<>();
        String schema = "", operation = "";
        Set<String> seen = new HashSet<>();
        try (JsonReader reader = new JsonReader(new InputStreamReader(
                new FileInputStream(index), StandardCharsets.UTF_8))) {
            reader.setLenient(false);
            reader.beginObject();
            while (reader.hasNext()) {
                String name = reader.nextName();
                check(seen.add(name));
                if ("schema".equals(name)) schema = reader.nextString();
                else if ("operation".equals(name)) operation = reader.nextString();
                else if ("packages".equals(name)) {
                    reader.beginArray();
                    while (reader.hasNext()) {
                        Entry row = new Entry();
                        row.ordinal = ordinal(entries.size() + 1);
                        String folder = "packages/" + row.ordinal;
                        Set<String> keys = new HashSet<>();
                        reader.beginObject();
                        while (reader.hasNext()) {
                            String key = reader.nextName();
                            check(keys.add(key));
                            if ("folder".equals(key)) check(folder.equals(reader.nextString()));
                            else if ("delivery".equals(key)) check((folder + "/" + ENVELOPE).equals(reader.nextString()));
                            else if ("pak".equals(key)) check((folder + "/" + PAK).equals(reader.nextString()));
                            else if ("delivery_sha256".equals(key)) row.envelopeHash = reader.nextString();
                            else if ("pak_sha256".equals(key)) row.archiveHash = reader.nextString();
                            else reader.skipValue();
                        }
                        reader.endObject();
                        check(keys.containsAll(Arrays.asList("folder", "pak", "delivery"))
                                && sha(row.envelopeHash) && sha(row.archiveHash));
                        entries.add(row);
                    }
                    reader.endArray();
                } else reader.skipValue();
            }
            reader.endObject();
            check(reader.peek() == JsonToken.END_DOCUMENT);
        }
        check("noworld.signed-collection.v1".equals(schema) && !entries.isEmpty()
                && ("initial_collection".equals(operation)
                || ("compatible_single_package_change".equals(operation) && entries.size() == 1)));
        return entries;
    }

    private String hash(File file) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        try (InputStream stream = new DigestInputStream(new FileInputStream(file), digest)) {
            byte[] buffer = new byte[128 * 1024];
            for (int count; (count = stream.read(buffer)) != -1; ) check(count > 0);
        }
        return hex(digest.digest());
    }

    private String copy(Uri source, File target, String expected, boolean archive, long extent) throws Exception {
        if (target.exists()) {
            check(target.isFile() && target.length() > 0 && (archive || target.length() <= maximumDocument));
            check(extent == 0 || target.length() == extent);
            check(expected != null && expected.equals(hash(target)));
            if (archive) {
                reserve(target.getParentFile(), target.length(), false);
                requiredInstallBytes += target.length();
            }
            return expected;
        }
        File parent = target.getParentFile();
        File partial = local(parent, target.getName() + ".pending");
        // No other transfer can claim this app-private draft while the picker
        // is busy. Restart only the interrupted member, not the complete set.
        if (partial.exists()) check(partial.isFile() && partial.delete());
        check(partial.createNewFile());
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            long length = 0;
            try (InputStream input = resolver.openInputStream(source);
                 FileOutputStream output = new FileOutputStream(partial)) {
                check(input != null);
                byte[] buffer = new byte[1024 * 1024];
                for (int count; (count = input.read(buffer)) != -1; ) {
                    check(count > 0 && (archive || count <= maximumDocument - length)
                            && (extent == 0 || count <= extent - length));
                    reserve(parent, count, archive);
                    output.write(buffer, 0, count);
                    digest.update(buffer, 0, count);
                    if (archive) requiredInstallBytes += count;
                    length += count;
                }
                check(length > 0 && (extent == 0 || length == extent));
                output.flush();
                output.getFD().sync();
            }
            String actual = hex(digest.digest());
            check((expected == null || actual.equals(expected)) && length == partial.length()
                    && actual.equals(hash(partial)) && !target.exists());
            android.system.Os.rename(partial.getAbsolutePath(), target.getAbsolutePath());
            return actual;
        } finally {
            if (partial.isFile()) partial.delete();
        }
    }

    boolean stage(Uri selected) {
        File scratch = null;
        File inputIndex = null;
        File inputCatalog = null;
        try {
            tree = selected;
            check(tree != null && ContentResolver.SCHEME_CONTENT.equals(tree.getScheme())
                    && DocumentsContract.isTreeUri(tree) && maximumDocument > 0);
            String top = DocumentsContract.getTreeDocumentId(tree);
            check(top != null && !top.isEmpty() && documents.add(top));
            Map<String, Uri> topFiles = children(DocumentsContract.buildDocumentUriUsingTree(tree, top),
                    Collections.singleton(INDEX), Collections.singleton("packages"), true);
            File staging = root.getCanonicalFile();
            check(root.getParentFile() != null &&
                    new File(root.getParentFile().getCanonicalFile(), root.getName()).equals(staging));
            check(staging.isDirectory() || staging.mkdirs());
            scratch = local(staging, "reading-index");
            check(scratch.isDirectory() || scratch.mkdir());
            inputIndex = local(scratch, INDEX);
            if (inputIndex.exists()) check(inputIndex.isFile() && inputIndex.delete());
            String indexHash = copy(topFiles.get(INDEX), inputIndex, null, false, 0);
            ArrayList<Entry> rows = parse(inputIndex);
            String catalogHash = "";
            Map<String, Long> extents = new HashMap<>();
            check(choice != null);
            if (topFiles.containsKey(CATALOG)) {
                inputCatalog = local(scratch, CATALOG);
                if (inputCatalog.exists()) check(inputCatalog.isFile() && inputCatalog.delete());
                catalogHash = copy(topFiles.get(CATALOG), inputCatalog, null, false, 0);
                if (!choice.isEmpty()) {
                    // This is a bounded copy request from the native review,
                    // never a list of paths supplied by an outside document.
                    String[] fields = choice.split(":", -1);
                    check(fields.length > 2 && fields.length - 2 <= rows.size() &&
                            indexHash.equals(fields[0]) && catalogHash.equals(fields[1]));
                    ArrayList<Entry> selectedRows = new ArrayList<>();
                    int previous = 0;
                    for (int i = 2; i < fields.length; ++i) {
                        String[] pair = fields[i].split("@", -1);
                        check(pair.length == 2);
                        int number = Integer.parseInt(pair[0]);
                        long size = Long.parseLong(pair[1]);
                        check(number > previous && number <= rows.size() && size > 0
                                && rows.get(number - 1).ordinal.equals(pair[0]) && Long.toString(size).equals(pair[1]));
                        previous = number;
                        selectedRows.add(rows.get(number - 1));
                        extents.put(pair[0], size);
                    }
                    rows = selectedRows;
                }
            } else check(choice.isEmpty());
            String id = indexHash.substring(0, 32);
            File destination = local(staging, id);
            boolean existing = destination.isDirectory();
            check(existing || destination.mkdir());
            File finalIndex = local(destination, INDEX);
            File finalCatalog = local(destination, CATALOG);
            if (finalCatalog.exists()) {
                check(!catalogHash.isEmpty() && finalCatalog.isFile() && finalCatalog.length() <= maximumDocument &&
                        catalogHash.equals(hash(finalCatalog)));
            }
            if (finalIndex.exists()) {
                check(finalIndex.isFile() && finalIndex.length() <= maximumDocument && hash(finalIndex).equals(indexHash));
            } else {
                // A GUID collision must not turn a single delivery into a set.
                String[] prior = destination.list();
                check(prior != null && (prior.length == 0 || (prior.length == 1 && CATALOG.equals(prior[0]))));
            }
            // Catalog first: an interrupted discovery may not expose it as
            // a finished unsigned set. Keep earlier pinned metadata intact.
            if (inputCatalog != null && !finalCatalog.exists()) {
                android.system.Os.rename(inputCatalog.getAbsolutePath(), finalCatalog.getAbsolutePath());
            }
            if (!finalIndex.exists()) {
                android.system.Os.rename(inputIndex.getAbsolutePath(), finalIndex.getAbsolutePath());
            }
            stageId = id;
            if (inputCatalog != null && choice.isEmpty()) {
                check(true);
                return true; // No Paks opened. Native code must verify the catalog before rendering choices.
            }
            total = rows.size();
            Set<String> names = new HashSet<>();
            for (Entry row : rows) names.add(row.ordinal);
            Map<String, Uri> folders = children(topFiles.get("packages"), Collections.emptySet(), names);
            for (Entry row : rows) {
                Map<String, Uri> pair = children(folders.get(row.ordinal),
                        new HashSet<>(Arrays.asList(ENVELOPE, PAK)), Collections.emptySet());
                File member = directory(destination, row.ordinal);
                copy(pair.get(ENVELOPE), local(member, ENVELOPE), row.envelopeHash, false, 0);
                copy(pair.get(PAK), local(member, PAK), row.archiveHash, true,
                        extents.containsKey(row.ordinal) ? extents.get(row.ordinal) : 0L);
                ++complete;
            }
            check(true);
            return true;
        } catch (Exception failure) {
            if (cancelled) problem = "cancelled";
            else if (problem.isEmpty()) problem = "incomplete";
            return false;
        } finally {
            if (inputIndex != null && inputIndex.isFile()) inputIndex.delete();
            if (inputCatalog != null && inputCatalog.isFile()) inputCatalog.delete();
            if (scratch != null) scratch.delete(); // Empty only.
            tree = null;
            documents.clear();
        }
    }
}
