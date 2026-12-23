"""Resolve and copy only the local dependencies declared by a Studio model."""
import json
from pathlib import Path
import shutil

IMAGE_TYPES = ('.nanetex', '.png', '.jpg', '.jpeg', '.bmp', '.tga', '.webp')


def child(root, item, suffix, limit=256 << 20):
    ref = Path(item)
    if ref.anchor or '..' in ref.parts or ':' in str(ref) or not ref.name.lower().endswith(suffix):
        raise ValueError('Expected a local ' + str(suffix) + ' reference.')
    p = (root / ref).resolve(strict=True)
    if not p.is_relative_to(root.resolve()) or not p.is_file() or p.stat().st_size > limit:
        raise ValueError('Unsupported model dependency: ' + ref.name)
    return p


def document(root, ref, ext):
    return json.loads(child(root, ref, ext, 4 << 20).read_bytes())


def pixels(descriptor, source):
    # Match load_cooked_texture_asset for both loose and packaged textures.
    folder = Path(descriptor).parent
    return (folder.parent if folder.name == 'textures' else folder) / source


def check_destinations(dest, references):
    """Reject the complete set before copying the first dependency."""
    names = set()
    for ref in references:
        path = dest / ref
        key = str(path).casefold()
        if key in names or path.exists() or path.is_symlink():
            raise ValueError('Conflicting model file: ' + str(ref))
        names.add(key)


def copy_body_material(root, dest, material, name):
    """Repackage old body maps without claiming any of the portrait's names."""
    original = document(root, material, '.nanematerial.json')
    original['name'] = name
    output = name + '.nanematerial.json'
    plans = []
    references = [output]
    for usage, ref in original.get('textures', {}).items():
        if not usage.isascii() or not usage.isidentifier() or len(usage) > 64:
            raise ValueError('Invalid body material texture slot.')
        desc = document(root, ref, '.nanetexture.json')
        source = child(root, pixels(ref, desc['source']), IMAGE_TYPES)
        key = name + '_' + usage
        descriptor = key + '.nanetexture.json'
        image = key + source.suffix.lower()
        references.extend((descriptor, image))
        desc.update(name=key, source=image)
        original['textures'][usage] = descriptor
        plans.append((source, image, desc, descriptor))
    if len(plans) > 64 or sum(p.stat().st_size for p, *_ in plans) > 2 << 30:
        raise ValueError('Body material exceeds the Studio revision limit.')
    check_destinations(dest, references)
    for source, image, desc, descriptor in plans:
        shutil.copyfile(source, dest / image)
        (dest / descriptor).write_text(json.dumps(desc, indent=2), encoding='utf8')
    (dest / output).write_text(json.dumps(original, indent=2), encoding='utf8')
    return output


def dependencies(root, dest, doc):
    """Texture descriptors are relative to the model, pixels to the texture package."""
    files = set()

    def keep(ref, ext):
        path = child(root, ref, ext)
        files.add(Path(ref))
        return path

    for name in doc['materials']:
        mat = json.loads(keep(name, '.nanematerial.json').read_bytes())
        for tex in mat.get('textures', {}).values():
            ref = Path(tex)
            desc = json.loads(keep(ref, '.nanetexture.json').read_bytes())
            keep(pixels(ref, desc['source']), IMAGE_TYPES)
    for clip in doc.get('animations', []):
        keep(clip['path'], '.naneanim')
    if len(files) > 4096 or sum((root / f).stat().st_size for f in files) > 2 << 30:
        raise ValueError('Model dependencies exceed the Studio revision limit.')
    check_destinations(dest, files)
    for ref in files:
        (dest / ref).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / ref, dest / ref)
