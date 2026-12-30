"""Convert one legacy Studio character to an editable Dev archive without deleting sources."""
import argparse
import json
from pathlib import Path
import sys
import tempfile
import uuid
import zipfile

sys.path.insert(0, str(Path(__file__).parent / "motion"))
from character_archive import check_path, inventory, pack, validate


def migrate(args):
    root = args.project.absolute()
    slug = args.slug
    validate(slug)
    if "/" in slug or not (root / "assets/store.nane/catalog.naneidx").is_file():
        raise ValueError("Pass a Dev V2 project and one character folder name.")
    legacy = root / "assets/characters" / slug
    folder = args.source.absolute() if args.source else legacy
    dest = root / "art/studio/characters" / (slug + ".nanestudio")
    for p in (root, folder, dest, legacy):
        check_path(p)
    if dest.exists() or list(dest.parent.glob(dest.name + ".pending-*")):
        raise ValueError(f"An archive or pending publication already exists. Open it in Studio: {dest}")
    if args.source and (folder.resolve().is_relative_to(root.resolve()) or legacy.exists()):
        raise ValueError("--source must be an external backup with no conflicting live folder.")
    model = folder / (slug + ".naneasset.json")
    profile = folder / (slug + ".studio.json")
    contents = inventory(folder)
    if not model.is_file() or not (profile.is_file() or "gnm_body" in json.loads(model.read_bytes())
                                   or (folder / "source.json").is_file()):
        raise ValueError("Expected a Studio model with its profile or original GNM/Blender sources.")
    if profile.is_file():
        data = json.loads(profile.read_bytes())
        for item in [data.get("original_model"), data.get("active"), *data.get("history", [])]:
            if item:
                item = item.replace("\\", "/")
                validate(item)
                if item not in contents:
                    raise ValueError(f"Missing Studio revision: {item}")
    backup = (args.backup or root.parent / (root.name + "-studio-backups") / slug).absolute()
    if not args.source:
        check_path(backup)
        if (backup.resolve().is_relative_to(root.resolve()) or backup.drive != root.drive or backup.exists()):
            raise ValueError("Choose an unused --backup folder outside the project on the same volume.")
    print(f"{len(contents)} entries: {folder} -> {dest}")
    if not args.source:
        print(f"Original folder retained at {backup}")
    if not args.apply:
        print("Dry run. Close Studio and add --apply to proceed.")
        return
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not args.source:
        backup.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="archive-", dir=dest.parent) as tmp:
        candidate = Path(tmp) / uuid.uuid4().hex
        if pack(folder, candidate) != contents:
            raise ValueError("Sources changed during migration.")
        # Verify bytes, not just the ZIP CRC, before moving the original.
        with zipfile.ZipFile(candidate) as archive:
            for name in contents:
                if name.endswith("/"):
                    continue
                with archive.open(name) as packed, (folder / name).open("rb") as raw:
                    while True:
                        block = raw.read(1 << 20)
                        if block != packed.read(1 << 20):
                            raise ValueError(f"Archive/source mismatch: {name}")
                        if not block:
                            break
        if inventory(folder) != contents:
            raise ValueError("Sources changed during verification.")
        # Windows rename is same-volume and never overwrites an existing destination.
        if not args.source:
            folder.rename(backup)
        try:
            candidate.rename(dest)
        except Exception:
            if not args.source:
                backup.rename(folder)
            raise
    print(f"Archive verified. Store unchanged. Open {model.name} in Studio via {legacy / model.name}.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("slug")
    parser.add_argument("--apply", action="store_true")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--source", type=Path, help="Read an already rescued external folder in place")
    mode.add_argument("--backup", type=Path, help="Unused external destination for the complete original folder")
    try:
        migrate(parser.parse_args())
    except (OSError, ValueError, zipfile.BadZipFile) as exc:
        parser.exit(1, f"Migration refused: {exc}\n")
