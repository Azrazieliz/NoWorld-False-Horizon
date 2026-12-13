"""Admission of an already built, locally licensed, exact WP09 Android AAR.

This module never fetches QAIRT, accepts its licence, signs, deploys or uploads
an AAR. Its checks establish artifact custody, not execution or competence.
"""
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
import subprocess
import zipfile

LIBS = {"libasterion_store.so", "libasterion_accel.so", "libQnnHtp.so",
        "libQnnHtpPrepare.so", "libQnnSystem.so", "libQnnHtpV81Stub.so",
        "libQnnHtpV81CalculatorStub.so"}
OPTIONAL_LIBS = {"libc++_shared.so"}
DSP = {"libQnnHtpV81Skel.so", "libQnnHtpV81.so", "libQnnSystem.so"}
PREFIX = "assets/asterion/"
BUILD_RECEIPT = PREFIX + "native-build-receipt.json"
DSP_PREFIX = PREFIX + "qairt/v81/"
DSP_MANIFEST = DSP_PREFIX + "manifest.json"
ASSETS = {BUILD_RECEIPT, DSP_MANIFEST} | {DSP_PREFIX + name for name in DSP}
PUBLIC = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so",
          "libvulkan.so", "libz.so", "libOpenCL.so", "libcdsprpc.so",
          "libadsprpc.so", "libGLESv2.so", "libGLESv3.so", "libEGL.so",
          "libjnigraphics.so", "libmediandk.so", "libaaudio.so",
          "libnativewindow.so"}
ARCHIVE_HASH = "e821833cff67b0c55a413c920658cf9132a92e06309b6c26900149fd1a8809da"
JNI = "jni/arm64-v8a/"
MAX_BYTES = 512 << 20

def fail(message):
    raise ValueError(message)

def valid_hash(value):
    return isinstance(value, str) and re.fullmatch(r"[a-f0-9]{64}", value)

def digest_file(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def digest_stream(stream):
    return hashlib.file_digest(stream, "sha256").hexdigest()

def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            fail("Duplicate receipt field: " + key)
        result[key] = value
    return result

def decode(raw):
    return json.loads(raw, object_pairs_hook=unique_object)

def read_json(path):
    if path.stat().st_size > 1 << 20:
        fail("Android native receipt exceeds its size bound")
    return decode(path.read_bytes())

def verify_map(closure):
    if not isinstance(closure, dict):
        fail("Android native closure is missing")
    names = set(closure)
    if not LIBS | ASSETS <= names or not names <= LIBS | OPTIONAL_LIBS | ASSETS:
        fail("Android native closure is incomplete or contains unapproved files")
    if not all(valid_hash(value) for value in closure.values()):
        fail("Android native closure contains an invalid digest")
    return closure

def verify_staged(root, receipt):
    closure = verify_map(receipt.get("android_closure"))
    for name, expected in closure.items():
        path = root / name
        if not path.is_file() or path.is_symlink() or digest_file(path) != expected:
            fail("Staged Android native closure differs from receipt: " + name)
    return closure

def inspect_elf(path, readelf):
    header = subprocess.check_output([str(readelf), "-h", str(path)], text=True)
    dynamic = subprocess.check_output([str(readelf), "-d", str(path)], text=True)
    if not re.search(r"Machine:\s*AArch64\b", header) or not re.search(r"Type:\s*DYN\b", header):
        fail("AAR contains a non-AArch64 shared object: " + path.name)
    needed = re.findall(r"\(NEEDED\).*?\[([^]]+)\]", dynamic)
    if any(value != "$ORIGIN" for value in
           re.findall(r"\((?:RUNPATH|RPATH)\).*?\[([^]]+)\]", dynamic)):
        fail("AAR contains a nonportable native search path: " + path.name)
    return needed

def require_exports(path, readelf, required):
    symbols = subprocess.check_output([str(readelf), "-W", "--dyn-syms", str(path)], text=True)
    exports = {fields[7].split("@")[0] for line in symbols.splitlines()
               if len(fields := line.split()) >= 8 and fields[3] == "FUNC"
               and fields[4] in ("GLOBAL", "WEAK") and fields[6] != "UND"}
    if not set(required) <= exports:
        fail("AAR lacks required native exports: " + path.name)
    if any("PhoneNativeAccelerationFixture" in name or name.startswith("asterion_accel_fixture_")
           for name in exports):
        fail("AAR contains qualification-only fault injection exports")

def read_members(archive):
    members = {}
    for info in archive.infolist():
        name = info.filename
        if name in members or name.startswith("/") or "\\" in name or any(
                part in ("", ".", "..") for part in name.rstrip("/").split("/")) or ":" in name or stat.S_ISLNK(info.external_attr >> 16):
            fail("Unsafe or duplicate Android AAR member")
        members[name] = info
    return members

def unpack(aar, stage):
    """Extract only the explicit runtime closure, never the upstream manifest
    or exported Nexus services. Stage must be an empty disposable directory."""
    if not stage.is_dir() or any(stage.iterdir()):
        fail("AAR admission requires an empty disposable stage")
    with zipfile.ZipFile(aar) as archive:
        members = read_members(archive)
        actual = {name[len(JNI):] for name, info in members.items()
                  if name.startswith(JNI) and not info.is_dir()}
        if not LIBS <= actual or not actual <= LIBS | OPTIONAL_LIBS:
            fail("AAR is missing the complete WP09 Android native library closure")
        if any(name.startswith("jni/") and not name.startswith(JNI) and not info.is_dir()
               for name, info in members.items()):
            fail("NoWorld admits only the Android arm64-v8a native ABI")
        actual_assets = {name for name, info in members.items()
                         if name.startswith(PREFIX) and not info.is_dir()}
        if actual_assets != ASSETS:
            fail("AAR is missing the exact WP09 DSP and build-receipt assets")
        if "classes.jar" not in members or members["classes.jar"].file_size <= 0:
            fail("AAR is missing the upstream Java runtime")
        for name in sorted(actual | ASSETS):
            member = members[JNI + name if name in actual else name]
            if member.is_dir() or not 0 < member.file_size <= MAX_BYTES:
                fail("AAR member exceeds the admitted runtime size bound")
            dest = stage / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(member) as src, dest.open("xb") as out:
                shutil.copyfileobj(src, out, length=1 << 20)
            if dest.stat().st_size != member.file_size:
                fail("AAR member length changed")
    return actual

def validate(stage, libraries, source, revision, tree, readelf, exports):
    receipt = read_json(stage / BUILD_RECEIPT)
    checkpoint = receipt.get("sourceCheckpoint", {})
    if (receipt.get("schema") != "asterion.phone-native-build/1"
            or receipt.get("profile") not in ("ndk", "phone")
            or receipt.get("nativeApi") != 26
            or receipt.get("qualificationFixtures") is not False
            or receipt.get("sdkLicenseLocalPackagingAcknowledged") is not True
            or checkpoint.get("commit") != revision or checkpoint.get("gitTree") != tree
            or receipt.get("cargoLockSha256") != digest_file(source / "native/Cargo.lock")
            or not valid_hash(receipt.get("driverSourceDigest"))
            or not valid_hash(receipt.get("androidJavaPlatformSha256"))):
        fail("AAR does not identify the exact non-fixture WP09 source and Android API 26")
    rows = receipt.get("libraryReceipts")
    if not isinstance(rows, list) or len(rows) != len(libraries):
        fail("AAR library receipt inventory differs from its native bytes")
    seen = set()
    for row in rows:
        name = row.get("name")
        if name not in libraries or name in seen or row.get("abi") != "arm64-v8a":
            fail("Unexpected or duplicate Android library receipt")
        seen.add(name)
        path = stage / name
        if row.get("bytes") != path.stat().st_size or row.get("sha256") != digest_file(path):
            fail("AAR native library digest or size mismatch: " + name)
        needed = inspect_elf(path, readelf)
        if needed != row.get("needed") or set(needed) - libraries - PUBLIC:
            fail("AAR has unresolved or nonportable ELF dependencies: " + name)
        if name == "libasterion_store.so" and "libasterion_accel.so" not in needed:
            fail("WP09 runtime does not link the required native accelerator")
    require_exports(stage / "libasterion_store.so", readelf,
                    set(exports) | {"Java_org_asterion_runtime_NativeAcceleration_initialize0"})
    require_exports(stage / "libasterion_accel.so", readelf, {"asterion_accel_dispatch_v1"})
    manifest_file = stage / DSP_MANIFEST
    if receipt.get("qairtDspManifestSha256") != digest_file(manifest_file):
        fail("AAR DSP manifest differs from the native build receipt")
    manifest = read_json(manifest_file)
    if (manifest.get("schema") != "asterion.qairt-dsp-assets/1"
            or manifest.get("architecture") != "hexagon-v81"
            or manifest.get("sdk") != "2.50.40.260831"
            or manifest.get("archiveSha256") != ARCHIVE_HASH):
        fail("AAR DSP manifest does not identify the exact owner-observed QAIRT archive")
    rows = manifest.get("files")
    if not isinstance(rows, list) or len(rows) != len(DSP):
        fail("AAR DSP asset inventory differs")
    seen = set()
    for row in rows:
        name = row.get("name")
        if name not in DSP or name in seen:
            fail("Unexpected or duplicate DSP asset")
        seen.add(name)
        path = stage / DSP_PREFIX / name
        if row.get("bytes") != path.stat().st_size or row.get("sha256") != digest_file(path):
            fail("AAR DSP asset digest or size mismatch: " + name)
    return verify_map({name: digest_file(stage / name) for name in libraries | ASSETS})

def verify_apk_closure(apk, closure):
    """Check all staged native libraries and DSP assets against actual APK bytes.
    A UE-supplied libc++_shared is never overwritten; if the licensed AAR included
    its own libc++ the packaged bytes must agree before the APK is admitted."""
    expected = {} if closure is None else {
        ("lib/arm64-v8a/" + name if name in LIBS | OPTIONAL_LIBS else name): value
        for name, value in verify_map(closure).items()}
    with zipfile.ZipFile(apk) as archive:
        members = read_members(archive)
        relevant = {name for name, info in members.items() if not info.is_dir() and
                    (name.startswith(PREFIX) or
                     (name.startswith("lib/") and name.rsplit("/", 1)[-1] in LIBS))}
        required = set(expected) - {"lib/arm64-v8a/libc++_shared.so"}
        if relevant != required:
            fail("APK WP09 native or DSP closure differs from the admitted inventory")
        for name, digest in expected.items():
            if name not in members:
                fail("APK is missing admitted WP09 member: " + name)
            with archive.open(members[name]) as stream:
                if digest_stream(stream) != digest:
                    fail("APK WP09 member differs from admitted bytes: " + name)
    return "exact_android_native_closure_verified" if closure else "not_bundled"
