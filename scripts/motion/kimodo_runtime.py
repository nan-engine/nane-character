"""Isolated Windows workers. Models and credentials never go into Studio packages."""
import ctypes as c
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import urllib.request
import zipfile

HERE = Path(__file__).resolve().parent
LOCAL = Path(os.environ['LOCALAPPDATA']) / 'Kimodo'
HOME = Path(os.environ.get('KIMODO_HOME') or LOCAL / '75ed52d2')
NATIVE = LOCAL / 'nvidia-e1c219c9'
NATIVE_PYTHON = NATIVE / 'venv/Scripts/python.exe'
TEXT = 'Llama-3-Kimodo-Q8_0.gguf'
CPP = {
    'rp': ('65f8b8ab34ee7524161cc87b20ae4cb4f5d3a12d',
           '3bf1229f4c1eff1d28f5196a854113da2df9a11a5e21c60694630903bf948ee4'),
    'seed': ('4d88f95fb21a1ff00001b495a330fbaab05cf7bb',
             '14395a62d9c52f40fc63574e62395613760678ecfd0fc136fc73f57f1ff723dc')
}
TEXT_URL = 'https://huggingface.co/LocalAI-io/Llama-3-Kimodo-GGML/resolve/f583f3ee2b093f6d9ec524463b4152622abf11a6/'
UV_URL = ('https://files.pythonhosted.org/packages/11/0b/50e13ebc1eedb36d88524b7740f78351be33213073e3faf81ac8925d0c6e/'
          'uv-0.9.18-py3-none-win_amd64.whl')


def progress(message):
    print(message, flush=True)
    Path('progress.txt').write_text(message, encoding='utf8')


def download(url, path, digest):
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        progress('Verifying ' + path.name)
        with path.open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() == digest:
                return
        raise ValueError('Unexpected checksum. Existing file kept: ' + str(path))
    partial = path.with_suffix(path.suffix + '.part')
    # Only the signed, pinned bytes are published. Interrupted transfers can resume.
    start = partial.stat().st_size if partial.exists() else 0
    req = urllib.request.Request(url, headers={'Range': f'bytes={start}-'} if start else {})
    progress('Downloading ' + path.name)
    with urllib.request.urlopen(req, timeout=120) as response:
        if response.status != 206:
            start = 0
        size = int(response.headers.get('Content-Length', 0)) + start
        with partial.open('ab' if start else 'wb') as f:
            while data := response.read(4 << 20):
                f.write(data)
                if size:
                    progress(f'{path.name}   {f.tell() * 100 // size}%')
    with partial.open('rb') as f:
        ok = hashlib.file_digest(f, 'sha256').hexdigest() == digest
    if not ok:
        partial.unlink()
        raise ValueError('Download integrity check failed for ' + path.name)
    partial.rename(path)


def cpp_files(tag):
    revision, digest = CPP[tag]
    name = f'kimodo-soma-{tag}-v1.1-f32.gguf'
    url = f'https://huggingface.co/LocalAI-io/Kimodo-SOMA-{tag.upper()}-v1.1-GGML/resolve/{revision}/models/'
    return [(name, url + name, digest),
            (TEXT, TEXT_URL + TEXT, 'b26d0e74b115b33a7f2df5aca04426548365e99217cd590986f8abc4172e4c5c'),
            ('tokenizer.gguf', TEXT_URL + 'tokenizer.gguf', '81614aca62a98846c02b72cc2e5378e5bdce8b4d507b88f96eb1faa90dae607e')]


def cpp_library():
    for folder in (HOME, HERE / 'cpp'):
        if (folder / 'kimodo.dll').is_file():
            return c.CDLL(str(folder / 'kimodo.dll'))
    raise FileNotFoundError('Missing kimodo.dll. Install the complete Studio distribution or set KIMODO_HOME.')


def install_cpp(tag, weights_dir=None):
    cpp_library()
    folder = Path(weights_dir) if weights_dir else HOME / 'weights'
    for name, url, digest in cpp_files(tag):
        download(url, folder / name, digest)
    return folder / cpp_files(tag)[0][0]


def run_cpp(job):
    import numpy as np
    model_path = Path(job['model_path']).resolve()
    folder = model_path.parent
    if not (folder / TEXT).is_file():
        folder = Path(job.get('weights_dir') or HOME / 'weights')
    for path in (model_path, folder / TEXT, folder / 'tokenizer.gguf'):
        with path.open('rb') as f:
            if f.read(4) != b'GGUF':
                raise ValueError('Invalid GGUF: ' + str(path))
    os.environ['KIMODO_BACKEND'] = 'cpu'
    os.environ.setdefault('KIMODO_THREADS', str(max(1, min(8, (os.cpu_count() or 2) - 1))))
    dll = cpp_library()
    ptr, buf, u32 = c.c_void_p, c.c_char_p, c.c_uint32

    class Options(c.Structure):
        _fields_ = [('size', u32), ('seed', c.c_uint64), ('frames', u32),
                    ('steps', u32), ('text', c.c_float), ('cond', c.c_float)]

    def api(name, result, *args):
        fn = getattr(dll, 'kimodo_' + name)
        fn.argtypes, fn.restype = args, result
        return fn

    load = api('model_load', ptr, buf, buf, buf, ptr, buf, u32)
    generate = api('generate', ptr, ptr, buf, c.POINTER(Options), buf, u32)
    free_model = api('model_free', None, ptr)
    free_motion = api('motion_free', None, ptr)
    err = c.create_string_buffer(2048)
    progress('Loading ' + model_path.name)
    model = load(str(model_path).encode(), str(folder / TEXT).encode(), None, None, err, len(err))
    if not model:
        raise RuntimeError(err.value.decode(errors='replace'))
    try:
        opts = Options(c.sizeof(Options), job['seed'], job['frames'], job['steps'], 2., 2.)
        progress(f"Generating {opts.frames} frames with kimodo.cpp")
        motion = generate(model, job['prompt'].encode(), c.byref(opts), err, len(err))
        if not motion:
            raise RuntimeError(err.value.decode(errors='replace'))
        try:
            joints = api('motion_joints', c.c_int, ptr)(motion)
            if api('motion_frames', c.c_int, ptr)(motion) != opts.frames or joints not in (30, 77):
                raise ValueError('Expected SOMA-30 or SOMA-77 output at the requested frame count')

            def read(name, *shape):
                data = api('motion_' + name, c.POINTER(c.c_float), ptr)(motion)
                if not data:
                    raise ValueError('Missing motion data')
                return np.ctypeslib.as_array(data, (opts.frames, *shape)).copy()
            return read('root_positions', 3), read('local_rotations_xyzw', joints, 4)
        finally:
            free_motion(motion)
    finally:
        free_model(model)


def run_command(args, env=None):
    with open('worker.log', 'ab') as log:
        status = subprocess.run(args, stdout=log, stderr=subprocess.STDOUT, env=env,
                                creationflags=subprocess.CREATE_NO_WINDOW)
    if status.returncode:
        tail = Path('worker.log').read_bytes()[-1800:].decode('utf8', errors='replace')
        raise RuntimeError(tail.strip() or f'Process exited with code {status.returncode}')


def native(job, installing):
    name = 'Kimodo-SOMA-' + job['model'].upper() + '-' + job['version']
    target = NATIVE / 'models' / name if installing else Path(job['model_path']).resolve()
    env = dict(os.environ, CUDA_VISIBLE_DEVICES=str(job['gpu']), TEXT_ENCODER_MODE='local',
               CHECKPOINT_DIR=str(target.parent), LOCAL_CACHE='True', PYTHONUTF8='1')
    if installing:
        NATIVE.mkdir(exist_ok=True, parents=True)
        uv = NATIVE / 'uv.exe'
        wheel = NATIVE / 'uv.whl'
        download(UV_URL, wheel, 'c82b0e2e36b33e2146fba5f0ae6906b9679b3b5fe6a712e5d624e45e441e58e9')
        if not uv.exists():
            with zipfile.ZipFile(wheel) as z:
                uv.write_bytes(z.read(next(n for n in z.namelist() if n.endswith('/uv.exe'))))
        if not NATIVE_PYTHON.exists():
            progress('Preparing private Python for NVIDIA')
            run_command([uv, 'venv', '--python', '3.11', NATIVE / 'venv'], env)
        pip = [uv, 'pip', 'install', '--python', NATIVE_PYTHON]
        progress('Installing PyTorch with CUDA')
        run_command([*pip, '--index-url', 'https://download.pytorch.org/whl/cu128', 'torch==2.9.1'], env)
        progress('Installing NVIDIA Kimodo')
        run_command([*pip, 'https://github.com/nv-tlabs/kimodo/archive/e1c219c99b4b94ba48be1fb6a1cbc64ecee4c954.zip'], env)
        progress('Downloading SOMA and checking Hugging Face access to Llama 3')
    elif not NATIVE_PYTHON.is_file():
        raise ValueError('Click Download to install the native NVIDIA runtime first.')
    else:
        env.update(HF_HUB_OFFLINE='1', TRANSFORMERS_OFFLINE='1')
        progress('Generating with NVIDIA Kimodo')
    run_command([NATIVE_PYTHON, '-I', '-B', HERE / 'native.py', name, target, 'install' if installing else 'generate'], env)
    return target
