"""Studio's pinned Google v4 portrait and performance models."""
import hashlib
import json
import os
from pathlib import Path
from kimodo_runtime import download, progress

HOME = Path(os.environ.get('NANE_FACE_HOME') or Path.home() / '.nane/CharacterStudio/face-v4')
GNM = 'google/gnm-v4/resolve/8d61589a34a9d2edbaf29a36bf280421f3aab632/v4_0/'
GLR = 'google/glr-v4/resolve/e7139c988ea7c1c6f0fc481fc0a5d7198f0f217a/v4_0/tflite/glr_head_small/'
GMR = 'google/gmr-v4/resolve/d035e2875e132e7b82924862c5e05974b041364c/v4_0/tflite/gmr_head/'
YUNET = 'opencv/face_detection_yunet/resolve/3cc26e7f1014a5ee5d74a42acee58bafc9d0a310/'
FILES = {
    'gnm_body.npz': (GNM + 'gnm_body.npz', '262c7a3ff1a3b28926b3b251324a58c465eace7a8d1950c9da28f41db3556353'),
    'gnm_head.npz': (GNM + 'gnm_head.npz', '89bfb586614cf9baf7afbbe552877d6e96ea9d1877117fb8d01ebca0b0a2fc44'),
    'gnm_openxr_head.npz': (GNM + 'gnm_openxr_head.npz', '92b12b276fa9612c529ff58ff68847691ba31ec3551f498f8f7e32a5dc544229'),
    'yunet.onnx': (YUNET + 'face_detection_yunet_2023mar.onnx', '8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4'),
    'glr.json': (GLR + 'metadata.json', '6e3426d4e9d84eeef0fc6fd29b00ed01ce7ea57d7da85e729a00c16bf41102b2'),
    'glr.tflite': (GLR + 'model.tflite', '3bc19356b095dd4973e9781c771eb0838787f7dc5c3e1544b56c7670d01cb174'),
    'gmr.json': (GMR + 'metadata.json', '2f5a27643cbf29a6d534668f2228aa8b86e2d701e61c9c78d19225025dad15e8'),
    'gmr.tflite': (GMR + 'model.tflite', '6ad55f8ce0404940b7ac1da758ec7a663f7b433de20f6d3146c41506ddf7e877'),
}


def install(names=None):
    import msvcrt
    HOME.mkdir(parents=True, exist_ok=True)
    with (HOME / 'setup.lock').open('a+b') as lock:
        try:
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        except OSError:
            raise RuntimeError('Face model installation is already running.')
        for name, (url, digest) in FILES.items():
            if names is not None and name not in names:
                continue
            download('https://huggingface.co/' + url, HOME / name, digest)
    return {}


def verified(name):
    path = HOME / name
    if not path.is_file():
        raise ValueError('Install face models first. Missing ' + name)
    with path.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != FILES[name][1]:
            raise ValueError('Corrupt model. Move this file aside, then install again: ' + str(path))
    return path


def predictor(name):
    from ai_edge_litert.interpreter import Interpreter
    metadata = json.loads(verified(name + '.json').read_bytes())
    model = Interpreter(model_path=str(verified(name + '.tflite')), num_threads=min(os.cpu_count() or 1, 6))
    return metadata, model.get_signature_runner(metadata['default_signature'])
