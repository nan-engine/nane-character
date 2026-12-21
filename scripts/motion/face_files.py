"""Resolve and copy only the local dependencies declared by a Studio model."""
import json
from pathlib import Path
import shutil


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
            keep(pixels(ref, desc['source']), ('.nanetex', '.png', '.jpg', '.jpeg', '.bmp', '.tga', '.webp'))
    for clip in doc.get('animations', []):
        keep(clip['path'], '.naneanim')
    if len(files) > 4096 or sum((root / f).stat().st_size for f in files) > 2 << 30:
        raise ValueError('Model dependencies exceed the Studio revision limit.')
    for ref in files:
        if (dest / ref).exists():
            raise ValueError('Conflicting model file: ' + str(ref))
        (dest / ref).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / ref, dest / ref)
