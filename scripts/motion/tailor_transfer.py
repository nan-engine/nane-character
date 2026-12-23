"""Publish a wardrobe on an existing bind without changing its bone palette."""
from copy import deepcopy
from pathlib import Path
import json
import shutil
import struct
import numpy as np

from face_files import child, document, dependencies, check_destinations, copy_body_material
from face_graft import Model, MESH, PART, SKIN, link
from tailor_fit import compare_bind, section, fit, compatible, same_cut, validate_weights


def by_name(m, name):
    matches = [i for i, p in enumerate(m.doc['submeshes']) if p['name'] == name]
    if len(matches) > 1:
        raise ValueError('Ambiguous mesh section: ' + name)
    return matches[0] if matches else None


def match(m, garment, mode):
    same = by_name(m, garment.name)
    if same is not None:
        return same
    found = [i for i in range(len(m.parts)) if m.tris(i).shape == garment.faces.shape
             and compatible(garment, section(m, i))]
    if len(found) > 1:
        raise ValueError(garment.name + ': choose one of several sections with this cut.')
    if not found and mode == 'calibrated':
        raise ValueError(garment.name + ': no matching fitted section. Choose a reference cut or fit to bones.')
    return found[0] if found else None


def save_json(file, data):
    file.write_text(json.dumps(data, indent=2, ensure_ascii=False, allow_nan=False)+'\n', encoding='utf8')


def morph_data(m):
    if 'morphs' not in m.doc:
        return b'', 0
    data = child(m.root, m.doc['morphs'], '.nanemorph', 96 << 20).read_bytes()
    tag, prefix, count, first = struct.unpack_from('<4sIII', data)
    if (tag != b'NMR1' or prefix > len(m.v) or count+first != len(m.names)
            or 16+prefix*12*count != len(data)):
        raise ValueError('Unsupported target morph layout.')
    return data, prefix


def same_bind(a, b):
    # A portrait may be attached or removed between fittings. Only an
    # unweighted NMR1 suffix may differ. All deforming records, including
    # unweighted rig helpers, must still be identical and in the same order.
    if a.records == b.records:
        return True

    def deforming(m):
        data, _ = morph_data(m)
        if not data:
            return m.records
        first = struct.unpack_from('<I', data, 12)[0]
        if (not all(n.startswith('morph:') for n in m.names[first:]) or
                np.any((m.weights['j'] >= first) & (m.weights['w'] > 0))):
            raise ValueError('A face control is used as a skin joint in ' + m.doc['name'])
        return m.records[:first]
    return deforming(a) == deforming(b)


def full_surface(m, part):
    """An optimized Studio body still owns the complete, pre-mask index stream."""
    if part.name != 'surface' or 'gnm_body' not in m.doc or 'studio_tailoring' not in m.doc:
        return part
    if m.doc['studio_tailoring'] != 'tailoring.json':
        raise ValueError('Invalid Studio body recipe path.')
    recipe = json.loads(child(m.root, 'tailoring.json', '.json', 64 << 20).read_bytes())
    if not recipe or 'body_surface' not in recipe[0]:
        return part
    stream = recipe[0]['body_surface']
    if not isinstance(stream, list) or not part.faces.size <= len(stream) <= 3_000_000 or len(stream) % 3:
        raise ValueError('Invalid complete body index stream.')
    ids = np.asarray(stream)
    if ids.ndim != 1 or ids.dtype.kind not in 'iu' or ids.min() < 0 or ids.max() >= len(m.v):
        raise ValueError('Invalid complete body vertex.')
    return section(m, part.part, ids.reshape(-1, 3))


def trimmed_cut(part, target):
    """Retain a target's intentional openings. Never invent correspondence
    from proximity alone or weld overlapping islands of a repeated texture.
    """
    if compatible(part, target):
        return part
    if len(target.ids) > len(part.ids) or len(target.faces) > len(part.faces):
        raise ValueError(part.name + ': target is not a subset of the source cut.')
    _, order, inverse, counts = np.unique(np.vstack([part.v[:, 6:8], target.v[:, 6:8]]), axis=0,
                                          return_index=True, return_inverse=True, return_counts=True)
    uv = inverse.ravel()[len(part.ids):]
    select = order[uv]
    if np.any(select >= len(part.ids)) or np.any(counts[uv] != 2) or len(np.unique(uv)) != len(uv):
        raise ValueError(part.name + ': missing or ambiguous UV correspondence to the fitted surface.')
    # Require the very same oriented triangles, including winding. Starting
    # at another corner or using a compacted index stream is immaterial.
    def oriented(tris):
        corners = tris.argmin(1)[:, None]
        return np.take_along_axis(tris, (corners+np.arange(3)) % 3, 1)
    faces = oriented(part.faces)
    requested = oriented(select[target.faces])
    def keys(f):
        packed = np.ascontiguousarray(f, '<u4')
        return packed.view('V12').ravel()
    if not np.isin(keys(requested), keys(faces)).all():
        raise ValueError(part.name + ': target faces do not match the source surface.')
    return type(part)(part.name, part.part, part.ids[select], target.faces, part.v[select], part.skin[select])


def prepare(job, src, dst):
    mode = job.get('mode', 'calibrated')
    if mode not in ('calibrated', 'bones'):
        raise ValueError('Choose calibrated transfer or fit to bones.')
    items = job.get('sections') or {p['name']: None for p in src.doc['submeshes']
                                    if p['name'].startswith('cloth_')}
    if not isinstance(items, dict) or not 1 <= len(items) <= 64:
        raise ValueError('Select source sections or bake some clothing before transferring.')
    reference = calibration = None
    if mode == 'calibrated':
        reference = Model(Path(job['reference'])) if job.get('reference') else src
        calibration = Model(Path(job['calibration'])) if job.get('calibration') else dst
        if not same_bind(src, reference):
            raise ValueError('The source bind changed since calibration. Fit to bones or select a new reference.')
        if not same_bind(dst, calibration):
            raise ValueError('The target bind changed since calibration. Select a new fitted reference.')
    planned, names, results = [], set(), []
    for name, destination in items.items():
        i = by_name(src, name)
        if i is None:
            raise ValueError('Missing source section: ' + name)
        s = section(src, i)
        base = target = None
        if reference is not None:
            j = by_name(reference, name)
            if j is None:
                raise ValueError('Not in the source reference: ' + name)
            base = section(reference, j)
        existing = dst if calibration is None else calibration
        k = match(existing, base or s, mode) if destination is None else by_name(existing, destination)
        if k is None and (destination or mode == 'calibrated'):
            raise ValueError('Missing target section: ' + str(destination or name))
        if k is not None:
            destination = existing.doc['submeshes'][k]['name']
            if calibration is not None:
                target = section(calibration, k)
        else:
            destination = name
            if by_name(existing, name) is not None:
                raise ValueError('Section already exists: ' + name)
        if destination in names:
            raise ValueError('Several source sections would replace ' + destination)
        names.add(destination)
        trimmed = False
        if target is not None and (not compatible(base, target) or not same_cut(s, base)):
            base = trimmed_cut(full_surface(reference, base), target)
            s = trimmed_cut(full_surface(src, s), target)
            trimmed = True
        v, weights, row = fit(src, dst, s, base, target, job.get('keep_weights', True))
        row['matched_subset'] = trimmed
        replace_material = job.get('source_materials', False) or k is None
        if not replace_material and (not same_cut(s, section(existing, k)) or
                not np.allclose(s.v[:, 6:8], section(existing, k).v[:, 6:8], atol=1.e-5)):
            raise ValueError(name + ': UVs changed. Enable source materials before transferring.')
        row.update(target=destination, source_materials=replace_material)
        results.append(row)
        planned.append((s, destination, target, v, weights, replace_material))
    return planned, results


def build_model(m, src, planned, folder, game=None, *, uncut=False):
    """Keep non-replaced sections, all morph-prefix indices and every target bone record."""
    editor = bool(m.doc.get('studio_gnm'))
    if editor != (game is not None):
        raise ValueError('Missing runtime counterpart of the fitted portrait.')
    if m.doc.get('lods') or m.doc.get('impostors'):
        raise ValueError('Fit on the source model before generating external LODs.')
    if any(k in m.doc for k in ('studio_groom', 'studio_tailoring', 'gnm_body')):
        raise ValueError('This target has its own body, groom or cloth recipe. Open a separate game rig.')
    validate_weights(m.weights, m, m.doc['name'])
    if game is not None and (m.doc['mesh'] != game.doc['mesh'] or
            game.records != m.records[:len(game.records)] or
            m.doc['submeshes'] != game.doc['submeshes'] or
            m.doc.get('animations', []) != game.doc.get('animations', []) or
            not np.array_equal(m.weights, game.weights)):
        raise ValueError('The editable and game versions have different meshes, skin or animations.')
    morphs, prefix = morph_data(m)
    vertices, skin = m.v.copy(), m.weights.copy()
    parts = deepcopy(m.doc['submeshes'])
    order = list(range(len(parts)))
    # A fitted GNM head occupies the five final material sections. Keep
    # inserts adjacent to the body so the next face edit can reattach it.
    insert = len(parts)-5 if editor else len(parts)
    if insert < 0:
        raise ValueError('Invalid GNM portrait sections.')
    incoming, remesh, additions = {}, {}, []
    changed = np.zeros(len(vertices), bool)
    drop = np.zeros(len(vertices), bool)
    reserved = np.zeros(len(vertices), bool)
    for s, name, target, v, w, use_source in planned:
        idx = by_name(m, name)
        if idx is not None:
            if editor and idx >= len(parts)-5:
                raise ValueError('The portrait is protected: ' + name)
            old = section(m, idx)
            if old.ids.min() < prefix:
                raise ValueError('Cannot replace vertices in the target morph prefix: ' + name)
            if target is not None and not same_cut(old, target):
                raise ValueError('The fitted target topology has changed: ' + name)
            if changed[old.ids].any():
                raise ValueError('Overlapping target vertex ranges at ' + name)
            changed[old.ids] = True
            if same_cut(s, old):
                vertices[old.ids], skin[old.ids] = v, w
            else:
                drop[old.ids] = True
                remesh[idx] = (s.faces, v, w)
        else:
            if target is not None:
                raise ValueError('Missing calibrated section on the target: ' + name)
            idx = len(parts)
            order.insert(insert, idx)
            insert += 1
            parts.append(dict(name=name))
            remesh[idx] = (s.faces, v, w)
        if use_source:
            material = src.doc['submeshes'][s.part]['material']
            prior = parts[idx].get('material')
            # The link serializes a map. Its key order can change on reload,
            # and later updates may include just one of the original parts.
            key = 'transfer_' + str(order.index(idx))
            incoming[key+'.nanematerial.json'] = (material, key, prior)
            parts[idx]['material'] = key+'.nanematerial.json'
    kept_materials = set()
    for k, p in enumerate(parts):
        if p['material'] not in incoming:
            kept_materials.add(p['material'])
        elif p['name'] not in {name for _, name, _, _, _, flag in planned if flag}:
            raise ValueError('Transfer material collides with a retained material: ' + p['material'])
        if k < len(m.parts):
            for level in range(m.levels):
                ids = m.tris(k, level)
                if k not in remesh:
                    reserved[ids] = True
                if p['name'] not in {name for _, name, *_ in planned} and changed[ids].any():
                    raise ValueError('Section shares vertices with a protected section: ' + p['name'])
    if (drop & reserved).any():
        raise ValueError('The cut shares vertices with another section.')
    keep = ~drop
    remap = np.cumsum(keep)-1
    size = int(keep.sum())
    for k, (faces, v, w) in remesh.items():
        remesh[k] = (faces+size).ravel()
        additions.append((v, w))
        size += len(v)
    if size > 2_000_000 or len(parts) > 512:
        raise ValueError('Transfer exceeds Studio mesh limits.')
    vertices = np.vstack([vertices[keep], *(v for v, _ in additions)]).astype('<f4')
    skin = np.concatenate([skin[keep], *(w for _, w in additions)]).astype(SKIN)
    if game is not None:
        validate_weights(skin, game, 'Game rig')
    # Preserve the exact authored offsets and index bytes on an unchanged cut.
    if not remesh:
        indices, slices = m.indices, m.parts
    else:
        chunks, count, slices = [], 0, [[] for _ in parts]
        for level in range(m.levels):
            for k in order:
                if k in remesh and level:
                    slices[k].append(slices[k][0])
                    continue
                chunk = remesh[k] if k in remesh else remap[m.tris(k, level)].ravel()
                if count+len(chunk) > 12_000_000:
                    raise ValueError('Transfer exceeds Studio index limits.')
                chunks.append(chunk)
                slices[k].append(slice(count, count+len(chunk)))
                count += len(chunk)
        indices = np.concatenate(chunks).astype('<u4')
    folder.mkdir()
    dependencies(m.root, folder, dict(materials=sorted(kept_materials), animations=m.doc.get('animations', [])))
    for ref, (source, key, prior) in incoming.items():
        copy_body_material(src.root, folder, source, key)
        if prior:
            material = document(folder, ref, '.nanematerial.json')
            original = document(m.root, prior, '.nanematerial.json')
            if 'surface_layer' in original:
                material['surface_layer'] = original['surface_layer']
                save_json(folder/ref, material)
    doc = deepcopy(m.doc)
    # The continuous neck is a separate input for the next portrait graft.
    # Keep its mesh and skin distinguishable from the fitted portrait pair.
    doc.update(mesh='uncut.nanemesh' if uncut else 'body.nanemesh',
               skeleton='uncut.naneskin' if uncut else 'studio.naneskin', materials=[], submeshes=[])
    doc['geometry'].update(vertex_count=len(vertices), index_count=len(indices))
    if morphs:
        doc['morphs'] = 'face.nanemorph'
    check_destinations(folder, ['studio.naneasset.json', doc['mesh'], doc['skeleton'],
                                'face.nanemorph', 'game.naneasset.json', 'game.naneskin'])
    with (folder/doc['mesh']).open('xb') as f:
        f.write(MESH.pack(b'VCRMESH', m.version, 48, len(vertices), len(indices), len(parts), 0))
        for k in order:
            part = parts[k]
            if part['material'] not in doc['materials']:
                doc['materials'].append(part['material'])
            index = doc['materials'].index(part['material'])
            first = [s.start for s in slices[k]]
            length = [s.stop-s.start for s in slices[k]]
            part.update(material_index=index, first_index=int(first[0]), index_count=int(length[0]))
            doc['submeshes'].append(part)
            f.write(PART.pack(first[0], length[0], index, 0))
            if m.levels > 1:
                errors = [0.]*m.levels if k in remesh else m.errors[k]
                f.write(struct.pack(f'<{m.levels}I{m.levels}I{m.levels}f', *first, *length, *errors))
        vertices.tofile(f)
        indices.tofile(f)
    if morphs:
        (folder/'face.nanemorph').write_bytes(morphs)
    for stem, original in (('studio', m), ('game', game)):
        if original is None:
            continue
        skin_path = doc['skeleton'] if stem == 'studio' else 'game.naneskin'
        header = bytearray(original.header)
        struct.pack_into('<I', header, 16, len(vertices))
        with (folder/skin_path).open('xb') as stream:
            stream.write(header)
            stream.write(b''.join(original.records))
            skin.tofile(stream)
        output = doc if stem == 'studio' else dict(doc, skeleton=skin_path)
        if stem == 'game':
            for key in ('studio_gnm', 'morphs', 'gnm_source', 'studio_transfer'):
                output.pop(key, None)
        path = folder/(stem+'.naneasset.json')
        save_json(path, output)
        verified = Model(path)
        if verified.records != original.records or not np.array_equal(verified.weights, skin):
            raise ValueError('The fitted model did not round-trip its target palette.')
    return doc


def transfer(job):
    src = Model(Path(job['source']))
    path = Path(job['target'])
    dst = Model(path)
    game = Model(path.with_name('game.naneasset.json')) if dst.doc.get('studio_gnm') else None
    target = game or dst
    report = compare_bind(src, target)
    plan, rows = prepare(job, src, dst)
    if job.get('fold_poses'):
        from tailor_pose_fit import fit_poses
        fit_poses(src, dst, plan, rows, job['fold_poses'])
    report.update(sections=rows, target_morphs=len(dst.names)-report['target_bones'],
                  preserved=[p['name'] for p in dst.doc['submeshes']
                             if p['name'] not in {row['target'] for row in rows}])
    folder = Path('graft')
    meta = build_model(dst, src, plan, folder, game)
    if game is not None:
        # A portrait edit reopens the intact neck. Update that bind as
        # well, or the next face change would resurrect an older outfit.
        base = Model(Path(job['uncut']))
        if base.records != game.records:
            raise ValueError('The intact body and the game use different bind poses.')
        uncut = build_model(base, src, plan, folder/'base', uncut=True)
        if any(row['target'] not in {p['name'] for p in uncut['submeshes']} for row in rows):
            raise ValueError('An outfit section is missing from the intact body.')
        link(path.parent/'portrait/head.naneasset.json', folder/'portrait')
        meta.pop('gnm_source', None)
    meta['studio_transfer'] = dict(job.get('link', {}), sections={r['source']: r['target'] for r in rows},
                                   mode=job.get('mode', 'calibrated'),
                                   source_materials=job.get('source_materials', False),
                                   keep_weights=job.get('keep_weights', True))
    if job.get('fold_poses'):
        meta['studio_transfer']['fold_poses'] = job['fold_poses']
    save_json(folder/'studio.naneasset.json', meta)
    return report
