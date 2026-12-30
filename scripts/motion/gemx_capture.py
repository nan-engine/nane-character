"""Single-use worker in the private GEM-X environment. No project access."""

import json
import os
import shutil
import sys
import traceback
from contextlib import nullcontext
from pathlib import Path
from time import perf_counter

HERE = Path(__file__).resolve().parent


def configure_ffmpeg(home):
    import imageio_ffmpeg

    binaries = Path(imageio_ffmpeg.__file__).parent / 'binaries'
    exe = next(binaries.glob('ffmpeg-*.exe'))
    target = home / 'ffmpeg.exe'
    if not target.exists() or target.stat().st_size != exe.stat().st_size:
        temp = target.with_suffix('.tmp')
        shutil.copyfile(exe, temp)
        temp.replace(target)
    os.environ['PATH'] = str(home) + os.pathsep + os.environ['PATH']


def verify(video, config, device, progress):
    import torch

    def verify_encoder(backbone, width):
        with torch.inference_mode():
            result = backbone(torch.zeros(1, 3, 256, width, device=device))
            if not torch.isfinite(result).all().item():
                raise RuntimeError('GEM-X encoder returned invalid image features')

    progress('Checking the person detector')
    video.YOLOXONNX(config['detector']['checkpoint'])
    progress('Checking the native77 observation network')
    obs = config['observations']
    detector = video.load_native77_detector(
        obs['checkpoint'], release_id=obs['release_id'], device=device, batch_size=obs['batch_size']
    )
    verify_encoder(detector.model.backbone, 192)
    del detector
    progress('Checking the body pose network')
    model = video.load_pose_checkpoint(
        config['pose']['checkpoint'], video.body_release(config), device=device
    )
    verify_encoder(model.backbone, 256)
    del model
    progress('Checking the temporal motion network')
    motion = config['motion']
    video.load_predictor(motion['checkpoint'], motion, stats_path=motion['stats'], device=device)


def capture(home, backend, job):
    import cv2
    import torch
    import warp
    from gem.inference import body_video as video
    from gem.motion.postprocess.api import SomaContactPostprocessor
    from kimodo_runtime import progress

    torch.set_num_threads(max(1, min(8, (os.cpu_count() or 2) - 1)))
    torch.set_num_interop_threads(1)
    cv2.setNumThreads(4)
    warp.config.kernel_cache_dir = str(home / 'warp')
    configure_ffmpeg(home)
    config = video.load_body_video_config(home / 'docs/configs/body_video_native77.yaml')
    report = {'device': backend}
    device = 'cpu'
    context = nullcontext()
    if backend == 'cuda':
        index = job['adapter']
        if not torch.cuda.is_available() or not 0 <= index < torch.cuda.device_count():
            raise RuntimeError('CUDA adapter unavailable. Check the NVIDIA driver or select CPU.')
        torch.cuda.set_device(index)
        device = f'cuda:{index}'
        torch.ones(1, device=device).sum().item()
        report.update(adapter=index, gpu=torch.cuda.get_device_name(index))
    elif backend == 'directml':
        import gemx_dml

        report.update(adapter=job['adapter'])
        context = gemx_dml.accelerated(video, home, job['adapter'], progress)
        config['observations']['batch_size'] = config['pose']['batch_size'] = 48

    with context:
        if job['action'] == 'gemx_setup':
            verify(video, config, device, progress)
            progress('Checking SOMA contact processing')
            SomaContactPostprocessor(str(home / 'soma'), device='cpu')
            return report

        config['camera']['mode'] = job['camera']
        start = job['start']
        duration = job['duration']
        if duration == 0:
            from gem.inference.video import VideoFrames

            with VideoFrames(job['source']) as frames:
                duration = min(60.0, len(frames) / frames.fps - start)
        if duration < 2 / 30:
            raise ValueError('Choose a video range with at least two frames at 30 fps.')
        raw = video.run_body_video(
            job['source'], config, device=device, start=start, duration=duration, progress=progress
        )

    progress('Solving SOMA ground contact and inverse kinematics')
    from gem.inference.postprocess import postprocess_motion_result

    with torch.inference_mode():
        processor = SomaContactPostprocessor(str(home / 'soma'), device='cpu')
        post = postprocess_motion_result(raw, soma_assets=str(home / 'soma'), processor=processor)
        report.update(store_take(raw, post, processor.body_model))
    return report


def store_take(raw, post, body):
    import numpy as np
    from scipy.spatial.transform import Rotation

    params = post['pred_soma_params_global']
    joints = body(**params, return_joints_only=True)['joints'][0].numpy()
    angles = np.concatenate([params[key][0].numpy() for key in ('global_orient', 'body_pose')], axis=-1)
    matrices = Rotation.from_rotvec(angles.reshape(-1, 3)).as_matrix().reshape(-1, 77, 3, 3)
    logits = raw['static_conf_logits'][0].numpy()
    tracked = np.asarray(raw['tracking']['observed_primary'], dtype=bool).reshape(-1)
    original = {
        'gemx_raw_' + k: v.numpy() for k, v in raw['pred_soma_params_global'].items() if hasattr(v, 'numpy')
    }
    write_soma(body.runtime.public_joint_names, joints, matrices, logits, tracked, original)
    return {
        'frames': len(joints),
        'tracked': int(tracked.sum()),
        'fps': 30,
        'source_fps': raw['video']['source']['fps'],
    }


def write_soma(public_names, joints, matrices, logits, tracked, original):
    import numpy as np
    from soma_npz import BODY

    n = len(joints)
    if (
        not 2 <= n <= 1800
        or joints.shape != (n, 77, 3)
        or logits.shape != (n, 6)
        or matrices.shape != (n, 77, 3, 3)
        or tracked.shape != (n,)
        or not tracked.any()
        or not all(np.isfinite(a).all() for a in (joints, logits, matrices))
    ):
        raise ValueError('Incomplete GEM-X capture. Check that a single person is visible.')

    # SOMA-X has a virtual root above the 77 animated joints. The Studio
    # trajectory follows world-space hips, not the model-space translation.
    rig = json.loads((HERE / 'soma30.json').read_text())
    names = list(public_names)[1:]
    if len(names) != 77 or [names[i] for i in BODY] != rig['names']:
        raise ValueError('Incompatible SOMA-X joint order')
    pose = joints[:, BODY]
    scale = np.mean(
        [
            np.linalg.norm(pose[:, i] - pose[:, rig['parent'][i]], axis=-1).mean()
            / np.linalg.norm(rig['offsets'][i])
            for i in (23, 24, 27, 28)
        ]
    )
    if not 0.1 < scale < 10:
        raise ValueError('Invalid GEM-X leg lengths')
    root = joints[:, 0].copy()
    root[:, [0, 2]] -= root[0, [0, 2]]
    root /= scale
    # Logits 4 and 5 are wrists, not the duplicate toe channels of SOMA-77 NPZ.
    np.savez_compressed(
        'source.npz',
        root_positions=root,
        local_rot_mats=matrices.astype('<f4'),
        foot_contacts=logits[:, :4] > 0,
        looping=False,
        fps=30.0,
        gemx_contact_logits=logits,
        gemx_tracked=tracked,
        **original,
    )


def main():
    home, backend = Path(sys.argv[1]), sys.argv[2]
    sys.path[:0] = [str(HERE), str(home)]
    start = perf_counter()
    try:
        report = capture(home, backend, json.loads(Path('request.json').read_text(encoding='utf8')))
        report['seconds'] = round(perf_counter() - start, 2)
    except Exception as exc:  # noqa: BLE001 - return a structured worker failure to Studio
        traceback.print_exc()
        message = str(exc) or type(exc).__name__
        gpu = type(exc).__name__ == 'DirectMLError' or (backend == 'cuda' and 'cuda' in message.lower())
        report = {'error': message, 'accelerator_error': gpu}
    Path('gemx.json').write_text(json.dumps(report), encoding='utf8')


if __name__ == '__main__':
    main()
