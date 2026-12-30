"""Install GEM-X on demand, outside projects and the redistributable Studio."""

import hashlib
import json
import math
import msvcrt
import os
import shutil
import zipfile
from contextlib import contextmanager
from pathlib import Path

from kimodo_runtime import HERE, UV_URL, download, progress, run_command

HOME = Path(os.environ.get('NANE_GEMX_HOME') or Path.home() / '.nane/CharacterStudio/gem-x') / 'v1'
REVISION = '4aef1452e5df171deff4f293c08e643eb450981e'
GEM = 'https://huggingface.co/nvidia/GEM-X/resolve/b111f2dcf3ebcf57965fd53499cb645dfa5ba25c/'
SOMA = 'https://huggingface.co/nvidia/SOMA-X/resolve/d281db2d01553f7230c56e764cec00fe27ef23f7/'
FILES = {
    'yolox.zip': (
        (
            'https://download.openmmlab.com/mmpose/v1/projects/rtmposev1/onnx_sdk/'
            'yolox_x_8xb8-300e_humanart-a39d44ed.zip'
        ),
        '1c6fccc5cd450eb563b1fe4eba13c9bdf9ea8263b6ae1cb3ada765aa4ebea2c7',
    ),
    'gem.zip': (
        'https://codeload.github.com/NVlabs/GEM-X/zip/' + REVISION,
        'd8eead6c9c3fbbeff644f00b8cebe9d0882b70ca10775dca81ea2f2a50fbb120',
    ),
    'weights/body_s240000.ckpt': (
        GEM + 'body_s240000.ckpt',
        'e244d27f2834eb6382c5f6b9cbf2a38681b685514a1b2e86f8f3d2592d614959',
    ),
    'weights/vitpose.pth': (
        GEM + 'vitpose.pth',
        '8e3eec71dbd6bb745eba8c6debe3e4b97bcfd1d01f300099f2eedf50b9a80c8e',
    ),
    'weights/motion_native77_e774_s292175.ckpt': (
        GEM + 'motion_native77_e774_s292175.ckpt',
        'c7790f4587e518bcea40cb8281c9be2233d37f6caa668835462542760dcf82aa',
    ),
    'weights/motion_stats_raw.npz': (
        GEM + 'motion_stats_raw.npz',
        'b7719b634e0fc1f001005605d117d77448c8d4a110923149df58529c68112ed6',
    ),
    'soma/SOMA_neutral.npz': (
        SOMA + 'SOMA_neutral.npz',
        '5829af4a5333abdba5ad449360b868faacee99d395971e62f35c0e7169432b63',
    ),
    'soma/SOMA_template_rig.usda': (
        SOMA + 'SOMA_template_rig.usda',
        'a952cb7bdf4ccd801e355d53122d395b985b69d0d9181439edad5081bb171856',
    ),
    'soma/SOMA_procedural_transforms.json': (
        SOMA + 'SOMA_procedural_transforms.json',
        '9853e19ab51625ffaa7d9e7ccf0e443272c2740837604e6bacd66604e8edf509',
    ),
}
BACKENDS = ('auto', 'cpu', 'directml', 'cuda')


@contextmanager
def exclusive():
    if not HOME.is_absolute():
        raise ValueError('Set NANE_GEMX_HOME to an absolute directory.')
    HOME.mkdir(exist_ok=True, parents=True)
    with (HOME / 'worker.lock').open('a+b') as lock:
        lock.seek(0)
        try:
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        except OSError as error:
            raise RuntimeError('Another Studio is already preparing or running GEM-X.') from error
        yield


def unpack(archive, member, target):
    target.parent.mkdir(exist_ok=True, parents=True)
    partial = target.with_suffix(target.suffix + '.tmp')
    with archive.open(member) as source, partial.open('wb') as output:
        shutil.copyfileobj(source, output, 4 << 20)
    partial.replace(target)


def models(verify):
    for name, (url, digest) in FILES.items():
        target = HOME / name
        # GEM loads Python checkpoints. Authenticate those before every use,
        # including captures made after a previous successful installation.
        # Cancellation during verification can leave an already complete .part.
        partial = target.with_suffix(target.suffix + '.part')
        if not target.exists() and partial.is_file():
            with partial.open('rb') as f:
                complete = hashlib.file_digest(f, 'sha256').hexdigest() == digest
            if complete:
                partial.rename(target)
                continue
        download(url, target, digest)
    detector = HOME / 'weights/yolox_humanart.onnx'
    if verify or not detector.is_file():
        with zipfile.ZipFile(HOME / 'yolox.zip') as archive:
            unpack(archive, next(n for n in archive.namelist() if n.endswith('/end2end.onnx')), detector)
    config = HOME / 'docs/configs/body_video_native77.yaml'
    if verify or not config.is_file() or not (HOME / 'gem/inference/body_video.py').is_file():
        prefix = 'GEM-X-' + REVISION + '/'
        with zipfile.ZipFile(HOME / 'gem.zip') as archive:
            for name in archive.namelist():
                rel = name.removeprefix(prefix)
                if not name.endswith('/') and (
                    rel.startswith(('gem/', 'LICENSES/')) or rel in ('ATTRIBUTIONS.md', 'LICENSE')
                ):
                    unpack(archive, name, HOME / rel)
            unpack(archive, prefix + 'docs/configs/' + config.name, config)


def environment(cuda):
    folder = HOME / ('cuda' if cuda else 'local')
    python = folder / 'Scripts/python.exe'
    marker = folder / 'packages.txt'
    torch = (
        'https://download-r2.pytorch.org/whl/cu128/'
        'torch-2.10.0%2Bcu128-cp311-cp311-win_amd64.whl'
        '#sha256=3523fda6e2cfab2b04ae09b1424681358e508bb3faa11ceb67004113d5e7acad'
        if cuda
        else 'torch==2.10.0'
    )
    packages = [
        torch,
        'py-soma-x==0.3.3',
        'transformers==5.3.0',
        'warp-lang==1.20.1',
        'numpy>=1.26,<3',
        'scipy>=1.11,<2',
        'einops>=0.8,<1',
        'pillow>=10,<13',
        'opencv-python-headless>=4.10,<5',
        'omegaconf>=2.3,<2.4',
        'imageio-ffmpeg==0.6.0',
        'onnxruntime-directml==1.24.4',
        'onnx>=1.17,<2',
    ]
    stamp = '\n'.join(packages)
    if python.is_file() and marker.is_file() and marker.read_text() == stamp:
        return python
    wheel, uv = HOME / 'uv.whl', HOME / 'uv.exe'
    download(UV_URL, wheel, 'c82b0e2e36b33e2146fba5f0ae6906b9679b3b5fe6a712e5d624e45e441e58e9')
    with zipfile.ZipFile(wheel) as archive:
        unpack(archive, next(n for n in archive.namelist() if n.endswith('/uv.exe')), uv)
    progress('Preparing private GEM-X Python 3.11')
    env = dict(os.environ, UV_HTTP_TIMEOUT='180', UV_NO_PROGRESS='1', UV_LINK_MODE='copy')
    if not python.is_file():
        run_command([uv, '--no-config', 'venv', '--python', '3.11', folder], env)
    progress('Installing GEM-X and PyTorch ' + ('CUDA 12.8' if cuda else 'CPU / DirectML'))
    run_command([uv, '--no-config', 'pip', 'install', '--python', python, *packages], env)
    marker.write_text(stamp)
    return python


def validate(job):
    if job['backend'] not in BACKENDS or job['device'] not in BACKENDS[1:]:
        raise ValueError('Choose Auto, CPU, DirectML or CUDA.')
    if job['backend'] not in ('auto', job['device']):
        raise ValueError('The selected GEM-X device is unavailable.')
    if job['action'] == 'gemx_setup':
        return
    if job['camera'] not in ('static', 'background'):
        raise ValueError('Choose a static camera or estimate rotation from the background.')
    video = Path(job['source'])
    if not video.is_absolute() or not video.is_file():
        raise ValueError('Choose an existing local video.')
    start, duration = job['start'], job['duration']
    if not (math.isfinite(start) and start >= 0 and (duration == 0 or 2 / 30 <= duration <= 60)):
        raise ValueError('Use a nonnegative start and 0 or 0.067 to 60 seconds of video.')


def run(job):
    validate(job)
    with exclusive():
        setup = job['action'] == 'gemx_setup'
        device = job['device']
        marker = HOME / (device + '.ready')
        if setup:
            marker.unlink(missing_ok=True)
        models(setup or not marker.is_file())
        python = environment(device == 'cuda')
        progress('Loading GEM-X on ' + device.upper())
        env = dict(
            os.environ,
            HF_HUB_OFFLINE='1',
            TRANSFORMERS_OFFLINE='1',
            WARP_CACHE_PATH=str(HOME / 'warp'),
            PYTHONUTF8='1',
            TMP=str(Path.cwd()),
            TEMP=str(Path.cwd()),
        )

        def attempt(target):
            Path('gemx.json').unlink(missing_ok=True)
            run_command([python, '-I', '-B', '-X', 'utf8', HERE / 'gemx_capture.py', HOME, target], env)
            return json.loads(Path('gemx.json').read_text(encoding='utf8'))

        report = attempt(device)
        if report.get('accelerator_error') and job['backend'] == 'auto':
            reason = report['error']
            progress('GEM-X accelerator unavailable. Retrying on CPU.')
            report = attempt('cpu')
            report['fallback'] = reason[:300]
        if 'error' in report:
            raise RuntimeError(report['error'])
        report.update(home=str(HOME), revision=REVISION)
        (HOME / (report['device'] + '.ready')).write_text(REVISION)
        return report
