"""Local single-subject video to a Nane animation. No source pixels or audio are saved."""
import os
from contextlib import contextmanager
from pathlib import Path
import struct
import time

# Only local container files. Disable nested protocols and playlist demuxers.
os.environ['OPENCV_FFMPEG_CAPTURE_OPTIONS'] = (
    'protocol_whitelist;file|format_whitelist;mov,mp4,m4a,3gp,3g2,mj2,avi,matroska,webm')
import cv2
import numpy as np
from face_fit import ExpressionFit, FaceDetector
from face_models import progress

EXTENSIONS = {'.mp4', '.mov', '.m4v', '.avi', '.mkv', '.webm'}
MAX_SECONDS = 600
MAX_SAMPLES = 18000


@contextmanager
def video_file(path):
    if path.suffix.lower() not in EXTENSIONS or not path.is_file():
        raise ValueError('Choose a local MP4, MOV, M4V, AVI, MKV or WebM file.')
    stream = cv2.VideoCapture(str(path.resolve()), cv2.CAP_FFMPEG)
    try:
        if not stream.isOpened():
            raise ValueError('Unable to decode this video. Try an H.264 MP4 file.')
        fps = stream.get(cv2.CAP_PROP_FPS)
        count = stream.get(cv2.CAP_PROP_FRAME_COUNT)
        if not 1 <= fps <= 480 or not np.isfinite(count):
            raise ValueError('Invalid video frame rate or frame count')
        if count / fps > MAX_SECONDS + .25:
            raise ValueError('Trim the video to 10 minutes or less.')
        if stream.get(cv2.CAP_PROP_FRAME_WIDTH) * stream.get(cv2.CAP_PROP_FRAME_HEIGHT) > 36_000_000:
            raise ValueError('Video resolution exceeds 36 megapixels')
        yield stream, fps, count
    finally:
        stream.release()


def read_portrait_frame(path, seconds, detector):
    with video_file(path) as (stream, fps, count):
        if not 0 <= seconds <= MAX_SECONDS or (count > 0 and seconds >= count / fps):
            raise ValueError('Choose a portrait time inside the video.')
        if seconds and not stream.set(cv2.CAP_PROP_POS_MSEC, seconds * 1000):
            raise ValueError('Cannot seek to the selected frame.')
        for _ in range(1 if seconds else int(5*fps)):
            ok, image = stream.read()
            if not ok:
                break
            located = detector.locate(image)
            if located is not None:
                return image, located
        raise ValueError('No face at the chosen time. Set Neutral at to a clear frontal frame.')


def read_video(path, detector):
    with video_file(path) as (stream, fps, count):
        # Preserve presentation times including variable frame rate. Thin very high rates
        # to the animation key budget without changing the playback duration.
        times, samples = [], []
        frame = 0
        next_report = 0
        previous = -1.
        while True:
            ok, bgr = stream.read()
            if not ok:
                break
            pts = stream.get(cv2.CAP_PROP_POS_MSEC) / 1000.
            if not frame:
                start = pts if np.isfinite(pts) else 0.
            t = pts - start
            if not np.isfinite(t) or t <= previous:
                t = previous + 1 / fps
            previous = t
            frame += 1
            if t > MAX_SECONDS + .1 or frame > MAX_SECONDS * 480:
                raise ValueError('Trim the video to 10 minutes or less.')
            if times and (count > MAX_SAMPLES or fps > 60) and t - times[-1] < 1 / 30 - .0005:
                continue
            if len(times) >= MAX_SAMPLES:
                raise ValueError('Too many samples. Trim the video to 10 minutes or less.')
            located = detector.locate(bgr)
            times.append(t)
            samples.append(None if located is None else located[1:3])
            if time.monotonic() >= next_report:
                total = f' / {int(count)}' if count > 0 else ''
                progress(f'GLR Small   {frame}{total} frames   {t:.1f} s   {detector.problem}')
                next_report = time.monotonic() + .3
        if frame < 2 or len(times) < 2:
            raise ValueError('The video must contain at least two usable frames.')
        if count > 0 and frame < count * .95 and previous < count / fps - .5:
            raise ValueError('Video ended early. Check the file or transcode it to MP4.')
        return np.asarray(times), samples


def solve(fit, times, samples, neutral):
    valid = np.array([i for i, s in enumerate(samples) if s is not None])
    if len(valid) < 2:
        raise ValueError('No trackable face. Use one well-lit, unobstructed face.')
    if not 0 <= neutral <= times[-1]:
        raise ValueError('Choose a neutral time inside the video.')
    index = valid[np.argmin(abs(times[valid] - neutral))]
    if neutral and abs(times[index] - neutral) > .25:
        raise ValueError('No face at the chosen neutral time.')
    nearby = valid[abs(times[valid] - times[index]) <= .07]
    fit.calibrate([samples[i] for i in nearby])
    weights = np.zeros((len(times), len(fit.names)))
    previous = None
    report = 0
    for i in valid:
        gap = 1. if previous is None else times[i] - times[previous]
        if gap > .25:
            fit.weights.fill(0.)
        try:
            weights[i] = fit.solve(*samples[i], gap)
        except (ValueError, np.linalg.LinAlgError):
            samples[i] = None
            continue
        # Interpolate brief detection gaps. For a cut or long occlusion fade to rest.
        if previous is not None and i > previous + 1:
            t = (times[previous+1:i] - times[previous])[:, None]
            fade = min(gap, .14) if gap > .25 else gap
            weights[previous+1:i] = (weights[previous] * np.maximum(0., 1 - t / fade)
                                     + weights[i] * np.maximum(0., 1 - (gap - t) / fade))
        previous = i
        if time.monotonic() >= report:
            progress(f'Fitting OpenXR expressions   {i+1} / {len(times)}')
            report = time.monotonic() + .4
    if previous is None or len(samples) - samples.count(None) < 2:
        raise ValueError('Insufficient confident landmarks to solve expressions.')
    if previous + 1 < len(times):
        dt = times[previous+1:] - times[previous]
        weights[previous+1:] = weights[previous] * np.maximum(0., 1 - dt[:, None] / .14)
    return weights


def write_morphs(name, channels, times, weights):
    def string(s):
        data = s.encode('utf8')
        return struct.pack('<I', len(data)) + data

    if (not name.strip() or len(name.encode('utf8')) > 120 or '\x00' in name
            or not 2 <= len(times) <= MAX_SAMPLES or times[0] != 0 or times[-1] > MAX_SECONDS
            or not np.all(np.diff(times) > 0) or not np.isfinite(weights).all()
            or weights.shape != (len(times), len(channels)) or np.max(abs(weights)) > 1):
        raise ValueError('Invalid face take name or samples.')
    fps = (len(times)-1) / times[-1]
    with Path('take.naneanim').open('wb') as stream:
        stream.write(struct.pack('<8sIffIIII', b'VCRANIM', 1, times[-1], fps, 0, len(channels), 0, 0))
        stream.write(string(name))
        keys = np.zeros((len(times), 4), '<f4')
        keys[:, 0] = times
        for channel, values in zip(channels, weights.T):
            stream.write(string('morph:' + channel))
            stream.write(struct.pack('<iIII', -1, len(times), 0, 0))
            keys[:, 1] = values
            keys.tofile(stream)


def animate(job):
    gain = float(job.get('gain', 1))
    if not .25 <= gain <= 2:
        raise ValueError('Use a face intensity between 0.25 and 2.')
    progress('Loading GLR Small and GNM OpenXR')
    detector = FaceDetector()
    fit = ExpressionFit(detector.indices, gain)
    times, samples = read_video(Path(job['source']), detector)
    weights = solve(fit, times, samples, float(job.get('neutral_seconds', 0)))
    write_morphs(job['name'], fit.names, times, weights)
    return {'samples': len(times), 'missed': samples.count(None), 'duration': float(times[-1])}
