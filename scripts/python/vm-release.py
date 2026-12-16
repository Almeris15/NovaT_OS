#!/usr/bin/env python3
"""Host-managed NovaT VM release bundle and stopped-VM lifecycle helpers."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
import platform
import shutil
import tempfile
import subprocess
import re
import sys
from pathlib import Path

MANIFEST = "manifest.json"
FORMAT = 2
DATA_FORMAT_NAME = "NVTALLOC"
# Keep in step with BTRFS_ALLOC_VERSION in kernel/include/fs/btrfs_alloc.h.
# A1 changed the allocator state to version 2 (coalesced free ranges).
DATA_FORMAT_VERSION = 2
DATA_ALLOCATOR_OFFSET = 0x230000
DATA_ALLOCATOR_SIZE = 4096


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def artifact(path, name, kind):
    return {"name": name, "size": path.stat().st_size, "sha256": digest(path),
            "format": kind}


def write_manifest(directory, version, records, kind="release", **metadata):
    doc = {"manifest_version": FORMAT, "kind": kind, "version": version,
           "profile": "q35-ovmf-tcg", "artifacts": records}
    doc.update(metadata)
    (directory / MANIFEST).write_text(json.dumps(doc, indent=2) + "\n")
    (directory / "SHA256SUMS").write_text("".join(
        f"{r['sha256']}  {r['name']}\n" for r in records))


def write_vm_release_metadata(directory, release_doc):
    """Write manifests for the installed boot.img, not a bundle-only filename."""
    if len(release_doc.get("artifacts", [])) != 1:
        raise ValueError("VM release bundles must contain exactly one boot artifact")
    source_record = release_doc["artifacts"][0]
    record = artifact(directory / "boot.img", "boot.img",
                      source_record.get("format", "raw"))
    doc = {key: value for key, value in release_doc.items() if key != "artifacts"}
    doc["artifacts"] = [record]
    encoded = json.dumps(doc, indent=2) + "\n"
    sums = f"{record['sha256']}  boot.img\n"
    (directory / MANIFEST).write_text(encoded)
    (directory / "release-manifest.json").write_text(encoded)
    (directory / "SHA256SUMS").write_text(sums)
    (directory / "release-SHA256SUMS").write_text(sums)


def verify(directory, expected_kind=None):
    directory = Path(directory)
    doc = json.loads((directory / MANIFEST).read_text())
    if doc.get("manifest_version") != FORMAT or not isinstance(doc.get("artifacts"), list):
        raise ValueError("unsupported or malformed manifest")
    if expected_kind and doc.get("kind") != expected_kind:
        raise ValueError("unexpected manifest kind")
    if doc.get("kind") == "release":
        data_format = doc.get("data_format")
        if (not isinstance(data_format, dict) or
                not isinstance(data_format.get("name"), str) or
                not isinstance(data_format.get("version"), int) or
                data_format["version"] <= 0):
            raise ValueError("missing or malformed persistent data format")
        provenance = doc.get("provenance")
        if (not isinstance(provenance, dict) or
                not re.fullmatch(r"[0-9a-f]{40,64}",
                                 str(provenance.get("source_commit", ""))) or
                not isinstance(provenance.get("source_dirty"), bool) or
                not isinstance(provenance.get("build_versions"), dict)):
            raise ValueError("release provenance is missing")
    for rec in doc["artifacts"]:
        name = rec.get("name", "")
        if not name or Path(name).name != name:
            raise ValueError("unsafe artifact path")
        path = directory / name
        if not path.is_file() or path.stat().st_size != rec["size"] or digest(path) != rec["sha256"]:
            raise ValueError(f"artifact verification failed: {name}")
    return doc


def read_data_format(path):
    """Read and checksum the allocator-format marker in the supported raw disk."""
    path = Path(path)
    with path.open("rb") as stream:
        stream.seek(DATA_ALLOCATOR_OFFSET)
        block = bytearray(stream.read(DATA_ALLOCATOR_SIZE))
    if len(block) != DATA_ALLOCATOR_SIZE or block[:8] != DATA_FORMAT_NAME.encode():
        raise ValueError(f"missing {DATA_FORMAT_NAME} allocator state: {path}")
    version = int.from_bytes(block[8:12], "little")
    stored = bytes(block[64:96])
    block[64:96] = b"\0" * 32
    actual = hashlib.blake2b(block, digest_size=32).digest()
    if actual != stored:
        raise ValueError(f"allocator state checksum mismatch: {path}")
    if version != DATA_FORMAT_VERSION:
        raise ValueError(
            f"unsupported {DATA_FORMAT_NAME} version {version} in {path}")
    return {"name": DATA_FORMAT_NAME, "version": version}


def release_provenance(provenance_file=None):
    root = Path(__file__).resolve().parents[2]
    try:
        commit = subprocess.run(
            ["git", "-C", str(root), "rev-parse", "HEAD"],
            check=True, capture_output=True, text=True).stdout.strip()
        dirty = bool(subprocess.run(
            ["git", "-C", str(root), "status", "--porcelain"],
            check=True, capture_output=True, text=True).stdout.strip())
    except (OSError, subprocess.CalledProcessError) as error:
        raise ValueError(f"cannot record source revision: {error}") from error

    build_versions = {}
    if provenance_file:
        for line in Path(provenance_file).read_text(
                encoding="utf-8", errors="replace").splitlines():
            if "=" in line and not line.startswith("#"):
                key, value = line.split("=", 1)
                build_versions[key] = value
    lock = root / "toolchain.lock"
    return {
        "source_commit": commit,
        "source_dirty": dirty,
        "created_utc": datetime.now(timezone.utc).isoformat(),
        "python": platform.python_version(),
        "toolchain_lock_sha256": digest(lock) if lock.is_file() else None,
        "build_versions": build_versions,
    }


def require_compatible_data(vm_dir, release_doc):
    current = read_data_format(Path(vm_dir) / "persist.raw")
    supported = release_doc.get("data_format")
    if supported != current:
        raise ValueError(
            f"release data format {supported!r} does not match installed "
            f"volume format {current!r}")


def copy_new(source, destination):
    destination = Path(destination)
    if destination.exists():
        raise FileExistsError(f"refusing to overwrite: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)


def atomic_replace(source, destination):
    destination = Path(destination)
    fd, temp_name = tempfile.mkstemp(prefix=".novatos-update-", dir=destination.parent)
    os.close(fd)
    try:
        shutil.copyfile(source, temp_name)
        with open(temp_name, "rb") as stream:
            os.fsync(stream.fileno())
        os.replace(temp_name, destination)
    finally:
        if os.path.exists(temp_name):
            os.unlink(temp_name)


def create_bundle(args):
    if not re.fullmatch(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)", args.version):
        raise ValueError("version must be semantic MAJOR.MINOR.PATCH")
    out = Path(args.output)
    if out.exists():
        raise FileExistsError(f"refusing to overwrite bundle: {out}")
    out.mkdir(parents=True)
    name = f"novatos-{args.version}-uefi.img"
    shutil.copyfile(args.image, out / name)
    try:
        provenance = release_provenance(args.provenance_file)
        write_manifest(
            out, args.version, [artifact(out / name, name, "uefi-fat16-64m")],
            data_format={"name": DATA_FORMAT_NAME,
                         "version": DATA_FORMAT_VERSION},
            provenance=provenance)
    except Exception:
        shutil.rmtree(out)
        raise
    print(f"[vm-release] bundle created: {out}")


def create_data(args):
    out = Path(args.output)
    if out.exists():
        raise FileExistsError(f"refusing to overwrite data volume: {out}")
    tool = Path(__file__).with_name("create-btrfs-fixture.py")
    subprocess.run([os.environ.get("PYTHON", "python3"), str(tool), "--output",
                    str(out), "--variant", "mutable", "--size-mb", "128",
                    "--label", "NOVATDATA"], check=True)
    if out.stat().st_size != 128 * 1024 * 1024:
        out.unlink()
        raise ValueError("data volume is not exactly 128 MiB")
    print(f"[vm-release] created 128 MiB data volume: {out}")


def install(args):
    source = Path(args.bundle)
    doc = verify(source, "release")
    if read_data_format(args.data) != doc["data_format"]:
        raise ValueError("data disk does not match release data-format requirement")
    out = Path(args.destination)
    if out.exists():
        raise FileExistsError(f"refusing to overwrite VM directory: {out}")
    temp = out.with_name(out.name + ".installing")
    if temp.exists():
        raise FileExistsError(f"refusing to overwrite staging directory: {temp}")
    temp.mkdir(parents=True)
    try:
        if len(doc["artifacts"]) != 1:
            raise ValueError("release manifest must contain exactly one boot artifact")
        copy_new(source / doc["artifacts"][0]["name"], temp / "boot.img")
        shutil.copyfile(args.data, temp / "persist.raw")
        shutil.copyfile(args.ovmf_vars, temp / "OVMF_VARS.fd")
        write_vm_release_metadata(temp, doc)
        (temp / "vm.json").write_text(json.dumps({
            "machine": "q35", "accel": "tcg", "memory": "128M",
            "boot_image": "boot.img",
            "data_image": "persist.raw", "ovmf_code": str(Path(args.ovmf_code).resolve()),
            "ovmf_code_sha256": digest(Path(args.ovmf_code)),
            "ovmf_vars": "OVMF_VARS.fd",
            "ovmf_vars_template_sha256": digest(Path(args.ovmf_vars))}, indent=2) + "\n")
        os.replace(temp, out)
    except Exception:
        shutil.rmtree(temp)
        raise
    print(f"[vm-release] installed {doc['version']} to {out}")


def upgrade(args):
    source = Path(args.bundle)
    doc = verify(source, "release")
    vm = Path(args.vm)
    require_compatible_data(vm, doc)
    active = vm / "boot.img"
    if len(doc["artifacts"]) != 1:
        raise ValueError("release manifest must contain exactly one boot artifact")
    record = doc["artifacts"][0]
    atomic_replace(source / record["name"], active)
    write_vm_release_metadata(vm, doc)
    print(f"[vm-release] upgraded to {doc['version']}")


def backup(args):
    vm, out = Path(args.vm), Path(args.destination)
    if out.exists():
        raise FileExistsError(f"refusing to overwrite backup: {out}")
    out.mkdir(parents=True)
    try:
        records = []
        for source_name in ("boot.img", "persist.raw", "OVMF_VARS.fd", "vm.json",
                            "release-manifest.json", "release-SHA256SUMS"):
            source = vm / source_name
            if not source.is_file():
                raise FileNotFoundError(source)
            shutil.copyfile(source, out / source_name)
            records.append(artifact(out / source_name, source_name, "vm-state"))
        write_manifest(out, "backup", records, "backup")
    except Exception:
        shutil.rmtree(out)
        raise
    verify(out, "backup")
    print(f"[vm-release] backup created: {out}")


def restore(args):
    source = Path(args.backup)
    verify(source, "backup")
    out = Path(args.destination)
    if out.exists():
        raise FileExistsError(f"refusing to overwrite restore destination: {out}")
    temp = out.with_name(out.name + ".restoring")
    if temp.exists():
        raise FileExistsError(f"refusing to overwrite staging directory: {temp}")
    temp.mkdir(parents=True)
    try:
        for rec in verify(source, "backup")["artifacts"]:
            copy_new(source / rec["name"], temp / rec["name"])
        shutil.copyfile(source / MANIFEST, temp / "backup-manifest.json")
        shutil.copyfile(source / "release-manifest.json", temp / MANIFEST)
        shutil.copyfile(source / "SHA256SUMS", temp / "backup-SHA256SUMS")
        os.replace(temp, out)
    except Exception:
        shutil.rmtree(temp)
        raise
    print(f"[vm-release] restored to {out}")


def rollback(args):
    source, vm = Path(args.backup), Path(args.vm)
    verify(source, "backup")
    release_doc = json.loads((source / "release-manifest.json").read_text())
    if release_doc.get("manifest_version") != FORMAT:
        raise ValueError("backup contains an unsupported release manifest")
    if read_data_format(vm / "persist.raw") != release_doc.get("data_format"):
        raise ValueError("backup release is incompatible with the current data disk")
    atomic_replace(source / "boot.img", vm / "boot.img")
    # Restore the matching firmware/config state but preserve current data disk;
    # format compatibility is the caller's explicit precondition.
    atomic_replace(source / "OVMF_VARS.fd", vm / "OVMF_VARS.fd")
    atomic_replace(source / "vm.json", vm / "vm.json")
    atomic_replace(source / "release-manifest.json", vm / "release-manifest.json")
    atomic_replace(source / "release-SHA256SUMS", vm / "release-SHA256SUMS")
    atomic_replace(source / "release-manifest.json", vm / MANIFEST)
    atomic_replace(source / "release-SHA256SUMS", vm / "SHA256SUMS")
    print("[vm-release] rolled back boot image and firmware/config state")


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("bundle")
    p.add_argument("--image", required=True)
    p.add_argument("--version", required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--provenance-file")
    p.set_defaults(run=create_bundle)
    p = sub.add_parser("verify")
    p.add_argument("directory")
    p.set_defaults(run=lambda a: (verify(a.directory), print("[vm-release] verified")))
    p = sub.add_parser("data")
    p.add_argument("--output", required=True)
    p.set_defaults(run=create_data)
    p = sub.add_parser("install")
    p.add_argument("--bundle", required=True)
    p.add_argument("--data", required=True)
    p.add_argument("--ovmf-code", required=True)
    p.add_argument("--ovmf-vars", required=True)
    p.add_argument("--destination", required=True)
    p.set_defaults(run=install)
    p = sub.add_parser("upgrade")
    p.add_argument("--bundle", required=True)
    p.add_argument("--vm", required=True)
    p.set_defaults(run=upgrade)
    p = sub.add_parser("backup")
    p.add_argument("--vm", required=True)
    p.add_argument("--destination", required=True)
    p.set_defaults(run=backup)
    p = sub.add_parser("restore")
    p.add_argument("--backup", required=True)
    p.add_argument("--destination", required=True)
    p.set_defaults(run=restore)
    p = sub.add_parser("rollback")
    p.add_argument("--backup", required=True)
    p.add_argument("--vm", required=True)
    p.set_defaults(run=rollback)
    args = parser.parse_args()
    try:
        args.run(args)
    except (OSError, ValueError, KeyError) as error:
        parser.exit(2, f"[vm-release] ERROR: {error}\n")


if __name__ == "__main__":
    main()
