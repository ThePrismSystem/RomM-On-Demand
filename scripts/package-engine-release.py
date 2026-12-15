#!/usr/bin/env python3
"""Package validated native engine libraries and sign the release manifest.

Run only after native build and runtime validation. No publishing is performed.
"""
import argparse
import hashlib
import json
import pathlib
import re
import subprocess
import tarfile
import tempfile
import struct

PLATFORMS = {
    "linux-amd64": "libromm.so.1",
    "linux-arm64": "libromm.so.1",
    "windows-amd64": "romm.dll",
    "windows-arm64": "romm.dll",
    "macos-universal2": "libromm.1.dylib",
}



def file_identity(path):
    with path.open("rb") as stream:
        return {"sha256": hashlib.file_digest(stream, "sha256").hexdigest(),
                "size": path.stat().st_size}


def stable_version(value):
    if (not re.fullmatch(r"(0|[1-9][0-9]*)([.](0|[1-9][0-9]*)){2}", value) or
            any(len(part) > 10 or int(part) > 2147483647 for part in value.split("."))):
        raise argparse.ArgumentTypeError("expected canonical stable version")
    return value


def source_commit(value):
    if not re.fullmatch(r"[a-f0-9]{40}", value):
        raise argparse.ArgumentTypeError("expected immutable source commit")
    return value


def verify_architecture(binary, platform):
    with binary.open("rb") as stream:
        header = stream.read(64)
        if platform.startswith("linux-") and header[:6] == b"\x7fELF\x02\x01":
            kind, machine = struct.unpack_from("<HH", header, 16)
            if kind == 3 and machine == (183 if platform.endswith("arm64") else 62):
                return
        if platform.startswith("windows-") and header[:2] == b"MZ":
            stream.seek(struct.unpack_from("<I", header, 60)[0])
            pe = stream.read(26)
            if pe[:4] == b"PE\0\0" and len(pe) == 26:
                machine = struct.unpack_from("<H", pe, 4)[0]
                flags, magic = struct.unpack_from("<HH", pe, 22)
                if flags & 0x2000 and magic == 0x20B and machine == (
                        0xAA64 if platform.endswith("arm64") else 0x8664):
                    return
        if platform == "macos-universal2" and header[:4] in (b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
            stride = 20 if header[3] == 0xBE else 32
            stream.seek(0)
            fat = stream.read(8 + stride * 2)
            if len(fat) == 8 + stride * 2 and struct.unpack_from(">I", fat, 4)[0] == 2:
                cpus = {struct.unpack_from(">I", fat, offset)[0] for offset in (8, 8 + stride)}
                if cpus == {0x01000007, 0x0100000C}:
                    return
    raise SystemExit(f"Incorrect library architecture for {platform}: {binary}")


def write_signed_release(output, document, signing_key, trust_anchor):
    manifest = output / "manifest.json"
    manifest.write_text(json.dumps(document, sort_keys=True, indent=2) + "\n")
    signature = output / "manifest.sig"
    subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey",
                    str(signing_key), "-in", str(manifest), "-out", str(signature)], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        public = pathlib.Path(tmp) / "public.pem"
        subprocess.run(["openssl", "pkey", "-in", str(signing_key),
                        "-pubout", "-out", str(public)], check=True)
        der = subprocess.check_output(["openssl", "pkey", "-pubin", "-in", str(public), "-outform", "DER"])
        ed25519_header = bytes.fromhex("302a300506032b6570032100")
        if len(der) != 44 or not der.startswith(ed25519_header) or der[12:].hex() != trust_anchor.lower():
            raise SystemExit("Signing key does not match the configured Ed25519 trust anchor")
        subprocess.run(["openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-inkey", str(public),
                        "-in", str(manifest), "-sigfile", str(signature)], check=True)
    files = sorted(output.iterdir())
    (output / "SHA256SUMS").write_text("".join(
        f"{file_identity(path)['sha256']}  {path.name}\n" for path in files if path.is_file()))


def add_arguments(parser):
    parser.add_argument("--version", required=True, type=stable_version)
    parser.add_argument("--commit", required=True, type=source_commit)
    parser.add_argument("--input", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    parser.add_argument("--signing-key", type=pathlib.Path, required=True)
    parser.add_argument("--trust-anchor", required=True)
    parser.add_argument("--platform", action="append", choices=PLATFORMS,
                        help="Select validated targets. Defaults to all five targets.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_arguments(parser)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    base = f"https://github.com/joonboi/RomM-On-Demand/releases/download/v{args.version}/"
    packages = {}
    for platform in dict.fromkeys(args.platform or PLATFORMS):
        library = PLATFORMS[platform]
        source = args.input / platform
        binary = source / library
        licenses = source / "licenses"
        if not binary.is_file() or binary.is_symlink() or not (licenses / "RomM-Engine.txt").is_file():
            raise SystemExit(f"Missing validated binary or licenses: {platform}")
        verify_architecture(binary, platform)
        filename = f"RomM-Engine-{args.version}-{platform}.tar.gz"
        archive = args.output / filename
        with tarfile.open(archive, "w:gz") as tar:
            tar.add(binary, arcname=library, recursive=False)
            for license_file in sorted(licenses.iterdir()):
                if license_file.is_file() and not license_file.is_symlink():
                    tar.add(license_file, arcname=f"licenses/{license_file.name}", recursive=False)
            with tempfile.TemporaryDirectory() as tmp:
                metadata = pathlib.Path(tmp) / "engine.json"
                metadata.write_text(json.dumps({"version": args.version, "abi": 1,
                    "source_commit": args.commit, "platform": platform}) + "\n")
                tar.add(metadata, arcname="engine.json", recursive=False)
        identity = file_identity(binary)
        packages[platform] = {
            "url": base + filename, "format": "tar.gz", **file_identity(archive),
            "library": library, "library_sha256": identity["sha256"],
            "library_size": identity["size"],
        }
    write_signed_release(args.output, {"schema": 1, "engine": {
        "version": args.version, "abi": 1, "source_commit": args.commit, "packages": packages}},
        args.signing_key, args.trust_anchor)


if __name__ == "__main__":
    main()
