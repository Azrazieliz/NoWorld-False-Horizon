package com.epicgames.unreal;

import android.content.Context;
import android.content.pm.ApplicationInfo;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.HashSet;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Bind the active process to the exact closure admitted by the build rule.
 * Called only by the native worker. No URI, content manifest, loose runtime,
 * remote location or optional package can select a code or DSP path. */
final class OGAsterionPackage {
    private static final String STORE = "libasterion_store.so";
    private static final String ABI = "lib/arm64-v8a/";

    private static void require(boolean value) {
        if (!value) throw new IllegalStateException("WP09 package differs from the admitted inventory");
    }

    private static void check(InputStream input, String expected) throws IOException, NoSuchAlgorithmException {
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        byte[] chunk = new byte[128 * 1024];
        boolean any = false;
        for (int count; (count = input.read(chunk)) != -1;) {
            require(count > 0);
            sha.update(chunk, 0, count);
            any = true;
        }
        byte[] digest = sha.digest();
        require(any && expected.length() == 2 * digest.length);
        for (int i = 0; i < digest.length; ++i) {
            require(Character.forDigit((digest[i] & 255) >>> 4, 16) == expected.charAt(i * 2)
                    && Character.forDigit(digest[i] & 15, 16) == expected.charAt(i * 2 + 1));
        }
    }

    static String resolve(Context context, String inventory) {
        try {
            ApplicationInfo info = context.getApplicationInfo();
            require(info != null && info.nativeLibraryDir != null && info.sourceDir != null &&
                    (info.splitSourceDirs == null || info.splitSourceDirs.length == 0));
            File apk = new File(info.sourceDir).getCanonicalFile();
            File nativeRoot = new File(info.nativeLibraryDir).getCanonicalFile();
            require(apk.isFile() && inventory != null && !inventory.isEmpty());
            final boolean extracted = (info.flags & ApplicationInfo.FLAG_EXTRACT_NATIVE_LIBS) != 0;
            Set<String> seen = new HashSet<>();
            try (ZipFile zip = new ZipFile(apk)) {
                for (String item : inventory.split(",", -1)) {
                    String[] pin = item.split(":", -1);
                    require(pin.length == 2 && seen.add(pin[0]));
                    String name = pin[0];
                    boolean asset = name.startsWith("assets/asterion/");
                    require((asset || (name.startsWith("lib") && name.endsWith(".so") && !name.contains("/")))
                            && !name.contains("..") && !name.contains("\\"));
                    ZipEntry record = zip.getEntry(asset ? name : ABI + name);
                    require(record != null && !record.isDirectory() && record.getSize() > 0);
                    // Match the bytes the OS loader and signed Java bridge
                    // actually see, not merely an unselected APK member.
                    if (asset) {
                        try (InputStream input = context.getAssets().open(name.substring("assets/".length()))) {
                            check(input, pin[1]);
                        }
                    } else if (extracted) {
                        File path = new File(nativeRoot, name);
                        require(path.equals(path.getCanonicalFile()) && path.isFile() && path.length() == record.getSize());
                        try (InputStream input = new FileInputStream(path)) {
                            check(input, pin[1]);
                        }
                    } else {
                        require(record.getMethod() == ZipEntry.STORED);
                        try (InputStream input = zip.getInputStream(record)) {
                            check(input, pin[1]);
                        }
                    }
                }
            }
            require(seen.contains(STORE) && seen.contains("libasterion_accel.so") &&
                    seen.contains("assets/asterion/native-build-receipt.json"));
            return extracted ? new File(nativeRoot, STORE).getAbsolutePath() :
                    apk.getAbsolutePath() + "!/" + ABI + STORE;
        } catch (IOException | NoSuchAlgorithmException | RuntimeException error) {
            // No retry using an unverified SONAME, a CPU substitute or an
            // optional content directory. Do not expose private paths.
            return "";
        }
    }
}
