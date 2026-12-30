"""Private Studio source archive. The game never opens this file."""
import json
import os
from pathlib import Path, PureWindowsPath
import shutil
import stat
import struct
import sys
import zipfile

MAGIC = b"nane.character.sources/1"
MAX_FILES = 100_000
MAX_BYTES = 32 << 30


def validate(name):
    path = PureWindowsPath(name)
    if (not name or path.anchor or "\0" in name or "\\" in name or
            any(part in ("", ".", "..") or part.endswith((" ", ".")) or ":" in part
                or PureWindowsPath(part).is_reserved() for part in name.split("/"))):
        raise ValueError(f"Unsafe Studio archive entry: {name!r}")


def check_path(path):
    for p in (path, *path.parents):
        try:
            info = p.lstat()
        except FileNotFoundError:
            continue
        if info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f"Refusing linked path: {p}")


def inventory(root):
    check_path(root)
    entries = {}
    size = 0

    def scan(folder):
        nonlocal size
        for file in sorted(folder.iterdir()):
            info = file.lstat()
            if info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                raise ValueError(f"Refusing linked path: {file}")
            name = file.relative_to(root).as_posix()
            validate(name)
            if file.is_dir():
                entries[name + "/"] = (0, info.st_mtime_ns)
                scan(file)
            elif file.is_file():
                size += info.st_size
                entries[name] = (info.st_size, info.st_mtime_ns)
            else:
                raise ValueError(f"Unsupported character source: {file}")
            if size > MAX_BYTES or len(entries) > MAX_FILES:
                raise ValueError("Studio source archive exceeds 32 GiB or 100000 entries")

    scan(root)
    return entries


def pack(root, archive):
    entries = inventory(root)
    check_path(archive)
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=1,
                         strict_timestamps=False) as output:
        output.comment = MAGIC
        for name, (size, stamp) in entries.items():
            item = zipfile.ZipInfo.from_file(root / name, name, strict_timestamps=False)
            # Preserve timestamps used by Studio's wardrobe input stamps.
            item.extra = struct.pack("<HHq", 0x4E41, 8, stamp)
            if item.is_dir():
                output.writestr(item, b"")
                continue
            item.compress_type = zipfile.ZIP_STORED if name.lower().endswith(".png") else zipfile.ZIP_DEFLATED
            item._compresslevel = 1
            with (root / name).open("rb") as source, output.open(item, "w") as dest:
                shutil.copyfileobj(source, dest, 1 << 20)
    with zipfile.ZipFile(archive) as result:
        if result.namelist() != list(entries) or result.testzip() is not None or inventory(root) != entries:
            raise ValueError("Source changed or archive failed verification. Close Studio and retry.")
    return entries


def unpack(root, archive):
    check_path(archive)
    check_path(root)
    with zipfile.ZipFile(archive) as source:
        items = source.infolist()
        if (source.comment != MAGIC or len(items) > MAX_FILES or
                sum(i.file_size for i in items) > MAX_BYTES):
            raise ValueError("Invalid or oversized Studio source archive")
        root.mkdir(parents=True, exist_ok=False)
        for item in items:
            name = item.orig_filename.removesuffix("/")
            validate(name)
            path = root / name
            if item.is_dir():
                path.mkdir()
                continue
            with source.open(item) as data, path.open("xb") as out:
                shutil.copyfileobj(data, out, 1 << 20)
            if item.extra.startswith(b"AN\x08\x00"):
                stamp = struct.unpack_from("<q", item.extra, 4)[0]
                os.utime(path, ns=(stamp, stamp))


if __name__ == "__main__":
    request = json.loads(Path("archive-request.json").read_bytes())
    try:
        operation = {"pack": pack, "unpack": unpack}[request["action"]]
        operation(Path(request["root"]), Path(request["archive"]))
    except Exception as exc:
        Path("archive-error.txt").write_text(str(exc), encoding="utf-8")
        sys.exit(1)
