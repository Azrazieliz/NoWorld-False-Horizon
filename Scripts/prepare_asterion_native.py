#!/usr/bin/env python3
"""Materialize and qualify only the pinned NoWorld Asterion dependency.

A clean SDK checkout, a compiled library, ABI inspection, and execution of an
authored intelligence are separate evidence. Never replace existing binaries,
sign an APK, install an application, or modify upstream sources here.
"""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REL = "ThirdParty/AsterionFiles"
REVISION = "0fdb60ae13975f1c1f4b2d9d5e711a82123082fe"
TREE = "90f6bac78deae1861d5e96d285b9cf596e1a073e"
ABI = 1
SCHEMA = "noworld.asterion-native-build.v1"
PLATFORMS = {
    "Win64": ("x86_64-pc-windows-msvc", "asterion_store.dll"),
    "Android/arm64-v8a": ("aarch64-linux-android", "libasterion_store.so"),
}
EXPORTS = ("ast_abi_version", "ast_configure_process_memory",
           "ast_process_memory_usage", "ast_open", "ast_request",
           "ast_cancel", "ast_close", "ast_free")


def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args],
                                   text=True, encoding="utf-8").strip()


def sha256(stream):
    digest = hashlib.sha256()
    for block in iter(lambda: stream.read(1024 * 1024), b""):
        digest.update(block)
    return digest.hexdigest()


def file_digest(path):
    with path.open("rb") as stream:
        return sha256(stream)


def require_clean_pin(root, materialize=False, *, revision=REVISION, tree=TREE):
    # Check both committed and indexed gitlink, before fetching anything.
    expected = f"160000 commit {revision}\t{REL}"
    if git(root, "ls-tree", "HEAD", "--", REL) != expected:
        raise ValueError("NoWorld HEAD does not contain the exact required Asterion gitlink")
    if git(root, "ls-files", "--stage", "--", REL) != f"160000 {revision} 0\t{REL}":
        raise ValueError("Indexed Asterion dependency differs from the committed pin")
    source = root / REL
    if not (source / ".git").exists():
        if not materialize:
            raise ValueError("Pinned Asterion source is not materialized")
        if source.exists() and (not source.is_dir() or any(source.iterdir())):
            raise ValueError("Refusing to overwrite an existing unmaterialized Asterion directory")
        subprocess.run(["git", "-C", str(root), "submodule", "update",
                        "--init", "--checkout", "--", REL], check=True,
                       stdout=sys.stderr)
    if Path(git(source, "rev-parse", "--show-toplevel")).resolve() != source.resolve():
        raise ValueError("Asterion directory is not its own Git worktree")
    if git(source, "rev-parse", "HEAD") != revision or git(source, "rev-parse", "HEAD^{tree}") != tree:
        raise ValueError("Asterion checkout differs from the pinned revision/tree; no reset performed")
    if git(source, "status", "--porcelain", "--untracked-files=all"):
        raise ValueError("Asterion checkout contains local changes; no reset performed")
    for rel in ("native/include/asterion.h", "native/Cargo.toml", "native/Cargo.lock"):
        if not (source / rel).is_file():
            raise ValueError(f"Required pinned SDK input is absent: {rel}")
    return source


def binary_paths(root, platform):
    binary = root / "Binaries/ThirdParty/Asterion" / platform / PLATFORMS[platform][1]
    return binary, binary.with_name(binary.name + ".json")


def verify_binary_format(binary, platform):
    with binary.open("rb") as stream:
        header = stream.read(64)
        if platform == "Win64":
            if len(header) < 64 or header[:2] != b"MZ":
                raise ValueError("Asterion Win64 binary is not a PE image")
            stream.seek(struct.unpack_from("<I", header, 60)[0])
            pe = stream.read(26)
            if (len(pe) < 26 or pe[:4] != b"PE\0\0" or
                    struct.unpack_from("<H", pe, 4)[0] != 0x8664 or
                    not struct.unpack_from("<H", pe, 22)[0] & 0x2000 or
                    struct.unpack_from("<H", pe, 24)[0] != 0x20b):
                raise ValueError("Asterion binary is not an x86-64 PE32+ DLL")
        elif (len(header) < 64 or header[:6] != b"\x7fELF\x02\x01" or
              struct.unpack_from("<HH", header, 16) != (3, 183)):
            raise ValueError("Asterion binary is not an AArch64 ELF shared object")


def read_receipt(root, platform):
    binary, receipt = binary_paths(root, platform)
    if binary.exists() != receipt.exists():
        raise ValueError("Asterion binary and its build receipt must be supplied together")
    if not binary.exists():
        return None
    data = json.loads(receipt.read_text(encoding="utf-8-sig"))
    expected = {"schema": SCHEMA, "source_revision": REVISION, "source_tree": TREE,
                "abi_version": ABI, "platform": platform, "sha256": file_digest(binary)}
    if any(data.get(k) != v for k, v in expected.items()):
        raise ValueError("Asterion receipt does not match the pinned source, platform and actual bytes")
    verify_binary_format(binary, platform)
    return expected["sha256"]


def inspect_win64_abi(binary):
    if os.name != "nt":
        raise ValueError("Actual Win64 ABI invocation requires a Windows host")
    library = ctypes.CDLL(str(binary.resolve()))
    for name in EXPORTS:
        getattr(library, name)
    version = library.ast_abi_version
    version.argtypes = []
    version.restype = ctypes.c_uint32
    if version() != ABI:
        raise ValueError("Loaded Asterion DLL returned a different ABI version")
    return "actual_win64_abi_version_and_exports"


def android_tools(ndk_root):
    if not ndk_root:
        raise ValueError("Specify the existing Android NDK r27c root with --ndk-root or NDKROOT")
    ndk = Path(ndk_root).resolve()
    properties = ndk / "source.properties"
    if not properties.is_file() or not re.search(
            r"(?m)^\s*Pkg\.Revision\s*=\s*27\.2\.12479018\s*$",
            properties.read_text(encoding="utf-8")):
        raise ValueError("Android build requires the existing pinned NDK 27.2.12479018 (r27c)")
    host = "windows-x86_64" if os.name == "nt" else "linux-x86_64"
    tools = ndk / "toolchains/llvm/prebuilt" / host / "bin"
    suffix = ".exe" if os.name == "nt" else ""
    result = {name: tools / (name + suffix) for name in
              ("clang", "clang++", "llvm-ar", "llvm-readelf", "llvm-strip")}
    if not all(path.is_file() for path in result.values()):
        raise ValueError("Existing NDK is missing its native LLVM tools")
    return result


def inspect_android_exports(binary, tools):
    symbols = subprocess.check_output([str(tools["llvm-readelf"]), "-W", "--dyn-syms",
                                       str(binary)], text=True, encoding="utf-8")
    defined = {line.split()[-1].split("@")[0] for line in symbols.splitlines()
               if re.search(r"\b(?:GLOBAL|WEAK)\s+DEFAULT\s+(?!UND\b)\S+\s+\S+", line)}
    if not set(EXPORTS) <= defined:
        raise ValueError("Android Asterion shared object is missing required defined ABI exports")
    return "android_elf_exports_only_device_abi_not_invoked"


def build(root, source, platform, ndk_root):
    binary, receipt = binary_paths(root, platform)
    # Never overwrite an existing valid, invalid or incomplete pair.
    if binary.exists() or receipt.exists():
        raise ValueError("Existing staged Asterion files retained; use an isolated clean checkout to build")
    cargo = shutil.which("cargo")
    if not cargo:
        raise ValueError("The existing Rust Cargo toolchain is required; no toolchain installed")
    target, name = PLATFORMS[platform]
    if platform == "Win64" and os.name != "nt":
        raise ValueError("Win64 MSVC native dependency must be built on Windows")
    env = os.environ.copy()
    # Ignore ambient Rust compiler flag overrides for this recorded build.
    for key in ("RUSTFLAGS", "CARGO_ENCODED_RUSTFLAGS"):
        env.pop(key, None)
    if platform == "Android/arm64-v8a":
        tools = android_tools(ndk_root)
        # Match NoWorld's Android MinSDKVersion=26. Rust links through the
        # actual LLVM driver; bundled C dependencies use the same target/API.
        target_flag = "--target=aarch64-linux-android26"
        env["CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER"] = str(tools["clang"])
        env["CARGO_TARGET_AARCH64_LINUX_ANDROID_RUSTFLAGS"] = "-C link-arg=" + target_flag
        env["CC_aarch64_linux_android"] = str(tools["clang"])
        env["CXX_aarch64_linux_android"] = str(tools["clang++"])
        env["AR_aarch64_linux_android"] = str(tools["llvm-ar"])
        env["CFLAGS_aarch64_linux_android"] = target_flag
        env["CXXFLAGS_aarch64_linux_android"] = target_flag
    scratch = root / "Saved/AsterionNativeBuild"
    scratch.mkdir(parents=True, exist_ok=True)
    target_dir = Path(tempfile.mkdtemp(prefix="build-", dir=scratch))
    env["CARGO_TARGET_DIR"] = str(target_dir)
    subprocess.run([cargo, "build", "--locked", "--release", "--lib",
                    "--manifest-path", str(source / "native/Cargo.toml"),
                    "--target", target], cwd=source / "native", env=env,
                   check=True, stdout=sys.stderr)
    output = target_dir / target / "release" / name
    if not output.is_file():
        raise ValueError("Cargo did not produce the expected fresh native library")
    require_clean_pin(root)
    if platform == "Android/arm64-v8a":
        # Record the stripped release bytes that Android's native packaging
        # consumes, not a pre-strip library that Gradle may subsequently change.
        subprocess.run([str(tools["llvm-strip"]), "--strip-unneeded", str(output)],
                       check=True, stdout=sys.stderr)
    verify_binary_format(output, platform)
    evidence = (inspect_win64_abi(output) if platform == "Win64"
                else inspect_android_exports(output, tools))
    data = {"schema": SCHEMA, "source_revision": REVISION, "source_tree": TREE,
            "abi_version": ABI, "platform": platform, "sha256": file_digest(output),
            "cargo_target": target, "cargo_lock_sha256": file_digest(source / "native/Cargo.lock"),
            "abi_evidence": evidence, "native_game_invocation_verified": False}
    binary.parent.mkdir(parents=True, exist_ok=True)
    made_binary = made_receipt = False
    try:
        # Exclusive creation protects existing binaries even with another build
        # worker. A partial pair is never accepted by the consumer.
        with binary.open("xb") as dest:
            made_binary = True
            with output.open("rb") as src:
                shutil.copyfileobj(src, dest)
        if file_digest(binary) != data["sha256"]:
            raise ValueError("Staged library differs from the fresh Cargo output")
        with receipt.open("x", encoding="utf-8") as dest:
            made_receipt = True
            json.dump(data, dest, indent=2)
            dest.write("\n")
    except Exception:
        if made_receipt:
            receipt.unlink()
        if made_binary:
            binary.unlink()
        raise
    return data


def verify_apk(apk, expected):
    target = "lib/arm64-v8a/libasterion_store.so"
    with zipfile.ZipFile(apk) as archive:
        entries = [item for item in archive.infolist()
                   if item.filename.startswith("lib/") and
                   item.filename.rsplit("/", 1)[-1] == "libasterion_store.so"]
        if expected is None:
            if entries:
                raise ValueError("Unbundled build contains stale Asterion native APK entries")
            return "not_bundled"
        if len(entries) != 1 or entries[0].filename != target:
            raise ValueError("APK must contain exactly one admitted arm64 Asterion library")
        with archive.open(entries[0]) as stream:
            if sha256(stream) != expected:
                raise ValueError("APK embedded Asterion library differs from the admitted staged bytes")
    return "exact_embedded_bytes_verified"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", required=True, choices=PLATFORMS)
    parser.add_argument("--materialize", action="store_true")
    parser.add_argument("--build", action="store_true", help="explicitly compile the pinned native SDK")
    parser.add_argument("--ndk-root", default=os.environ.get("NDKROOT"))
    parser.add_argument("--apk", type=Path, help="verify the actual packaged native library bytes")
    args = parser.parse_args()
    if args.apk and args.platform != "Android/arm64-v8a":
        parser.error("--apk requires Android/arm64-v8a")
    try:
        source = require_clean_pin(ROOT, args.materialize)
        if args.build:
            build(ROOT, source, args.platform, args.ndk_root)
        digest = read_receipt(ROOT, args.platform)
        evidence = "not_bundled"
        if digest:
            binary, _ = binary_paths(ROOT, args.platform)
            if args.platform == "Win64":
                evidence = inspect_win64_abi(binary)
            elif args.ndk_root:
                evidence = inspect_android_exports(binary, android_tools(args.ndk_root))
            else:
                evidence = "architecture_and_receipt_verified_abi_not_invoked"
        result = {"source_revision": REVISION, "source_tree": TREE,
                  "source_materialized": True, "platform": args.platform,
                  "binary_sha256": digest, "binary_evidence": evidence,
                  "native_game_invocation_verified": False}
        if args.apk:
            result["apk_evidence"] = verify_apk(args.apk, digest)
        print(json.dumps(result, sort_keys=True))
    except (OSError, ValueError, subprocess.CalledProcessError, AttributeError) as error:
        print(f"Asterion dependency qualification failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
