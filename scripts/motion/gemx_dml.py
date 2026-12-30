"""DirectML adapter for the pinned GEM-X native77 DINOv3-Huge encoders.

Keep one eight-layer block resident at a time. All image batches pass through it
before loading the next. Attention uses FP32, including rotary Q and K. The
embedding, final norm, prediction heads and temporal network stay in PyTorch.
"""

import gc
from contextlib import contextmanager

import numpy as np
import onnxruntime as ort
import torch
from gem.common.detectors import YOLOXONNX
from onnx import TensorProto as T
from onnx import helper as H
from onnx import numpy_helper
from torch import nn


class DirectMLError(RuntimeError):
    pass


def session(file, adapter, strict=True):
    cfg = ort.SessionOptions()
    cfg.enable_mem_pattern = False
    cfg.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    cfg.intra_op_num_threads = 2
    cfg.log_severity_level = 3
    if strict:
        cfg.add_session_config_entry('session.disable_cpu_ep_fallback', '1')
    providers = [('DmlExecutionProvider', {'device_id': adapter})]
    # YOLOX has a few shape operators that run on the host.
    if not strict:
        providers.append('CPUExecutionProvider')
    try:
        sess = ort.InferenceSession(str(file), sess_options=cfg, providers=providers)
        if sess.get_providers()[0] != 'DmlExecutionProvider':
            raise RuntimeError('DirectML provider unavailable')
        sess.disable_fallback()
        return sess
    except Exception as exc:
        raise DirectMLError(f'DirectML adapter {adapter}, {file}: {exc}') from exc


class GpuYolo(YOLOXONNX):
    def __init__(self, path, adapter, **kwargs):
        self.input_size = (640, 640)
        self.score_thr = 0.5
        self.nms_thr = 0.45
        self.sess = session(path, adapter, False)
        self.execution_providers = self.sess.get_providers()

    def detect(self, img_bgr):
        try:
            return super().detect(img_bgr)
        except Exception as exc:
            raise DirectMLError(f'DirectML person detection: {exc}') from exc


def write_part(path, layers, cos, sin, batch, token_count):
    # Publish the graph last. Cancellation must never expose half-written weights.
    data = path.with_suffix('.bin')
    partial = data.with_suffix('.bin.tmp')
    graph = path.with_suffix('.onnx.tmp')
    path.unlink(missing_ok=True)
    with partial.open('wb') as stream:
        graph.write_bytes(make_graph(stream, data.name, layers, cos, sin, batch, token_count))
    partial.replace(data)
    graph.replace(path)


def make_graph(f, name, layers, cos, sin, batch, token_count):
    tensors = []
    nodes = []

    def const(val):
        key = 'c' + str(len(tensors))
        if isinstance(val, torch.Tensor):
            val = val.detach().to(torch.float32).contiguous().numpy()
        if isinstance(val, list):
            val = np.array(val, dtype=np.int64)
        if type(val) == float:
            val = np.array(val, dtype=np.float32)
        if val.nbytes < 65536:
            t = numpy_helper.from_array(val, name=key)
        else:
            pad = (-f.tell()) % 65536
            f.write(b'\0' * pad)
            t = T(name=key, data_type=T.FLOAT, dims=list(val.shape), data_location=T.EXTERNAL)
            for k, v in [('location', name), ('offset', f.tell()), ('length', val.nbytes)]:
                t.external_data.add(key=k, value=str(v))
            f.write(memoryview(val))
        tensors.append(t)
        return key

    def node(op, *args, **attrs):
        key = 'v' + str(len(nodes))
        nodes.append(
            H.make_node(op, [a if isinstance(a, str) else const(a) for a in args], [key], name=key, **attrs)
        )
        return key

    def mul(x, y):
        return node('Mul', x, y)

    def add(x, y):
        return node('Add', x, y)

    def linear(x, m):
        return node('Gemm', x, m.weight, *([m.bias] if m.bias is not None else []), transB=1)

    def norm(x, m):
        return node('LayerNormalization', x, m.weight, m.bias, axis=-1, epsilon=m.eps)

    def transpose(x, axes):
        return node('Transpose', x, perm=axes)

    def reshape(x, shape):
        return node('Reshape', x, shape)

    dims = [batch * token_count, 1280]
    heads = [batch, token_count, 20, 64]
    co = const(torch.cat([torch.ones(5, 64), cos.float()]))
    si = torch.cat([torch.zeros(5, 64), sin.float()])
    si[:, :32] *= -1
    si = const(si)

    def rope(x):
        l = node('Slice', x, [0], [32], [3])
        r = node('Slice', x, [32], [64], [3])
        return add(mul(x, co), mul(node('Concat', r, l, axis=3), si))

    def project(n, m):
        return transpose(reshape(linear(n, m), heads), [0, 2, 1, 3])

    x = 'x'
    for layer in layers:
        att = layer.attention
        n = norm(x, layer.norm1)

        q, k, v = project(n, att.q_proj), project(n, att.k_proj), project(n, att.v_proj)
        a = node('MatMul', mul(rope(q), 0.125), transpose(rope(k), [0, 1, 3, 2]))
        z = node('MatMul', node('Softmax', a, axis=-1), v)
        a = linear(reshape(transpose(z, [0, 2, 1, 3]), dims), att.o_proj)
        x = add(x, mul(a, layer.layer_scale1.lambda1))
        n = norm(x, layer.norm2)
        mlp = layer.mlp
        g = linear(n, mlp.gate_proj)
        h = mul(mul(g, node('Sigmoid', g)), linear(n, mlp.up_proj))
        x = add(x, mul(linear(h, mlp.down_proj), layer.layer_scale2.lambda1))
    io = lambda n: H.make_tensor_value_info(n, T.FLOAT, dims)
    graph = H.make_graph(nodes, 'dino', [io('x')], [io(x)], initializer=tensors)
    model = H.make_model(graph, opset_imports=[H.make_opsetid('', 17)], ir_version=9)
    return model.SerializeToString()


class GpuDino(nn.Module):
    def __init__(self, backbone, tag, batch, width, cache, adapter, progress):
        super().__init__()
        enc = backbone.encoder
        self.emb = enc.embeddings
        self.norm = enc.norm
        self.batch = batch
        self.width = width
        self.embed_dim = 1280
        self.paths = []
        self.tokens = 5 + width
        self.adapter = adapter
        self.progress = progress
        self.tag = tag
        if len(enc.layer) != 32:
            raise ValueError('Unsupported GEM-X image encoder')
        with torch.no_grad():
            cs = enc.rope_embeddings(torch.zeros((1, 3, 256, width)))
        chunk = 8
        for start in range(0, 32, chunk):
            path = cache / f'{tag}_{batch}_{start}.onnx'
            data = path.with_suffix('.bin')
            # The two pinned encoders have different aligned tensor sizes.
            expected_bytes = {'ViTPose': 838860800, 'Body': 839122944}[tag]
            if not path.is_file() or not data.is_file() or data.stat().st_size != expected_bytes:
                progress(f'Preparing DirectML {tag}, layers {start + 1}-{start + chunk}')
                write_part(path, enc.layer[start : start + chunk], *cs, batch, self.tokens)
            self.paths.append(path)
        del enc.layer
        gc.collect()

    @torch.inference_mode()
    def forward(self, images):
        b, _, h, w = images.shape
        if h != 256 or w != self.width:
            raise ValueError('Unexpected GEM-X image dimensions')
        x = self.emb(images).contiguous().numpy()
        # Only pad independent image features. Tracking, contacts and the
        # temporal network must see exactly the original number of samples.
        if b % self.batch:
            x = np.pad(x, ((0, -b % self.batch), (0, 0), (0, 0)))
        x = x.reshape(-1, self.batch * self.tokens, 1280)
        for index, path in enumerate(self.paths):
            self.progress(f'DirectML {self.tag}, block {index + 1}/{len(self.paths)}')
            sess = session(path, self.adapter)
            try:
                for i in range(len(x)):
                    x[i] = sess.run(None, {'x': x[i]})[0]
            except Exception as exc:
                raise DirectMLError(f'DirectML {self.tag}: {exc}') from exc
            finally:
                del sess
        tokens = torch.from_numpy(x).view(-1, self.tokens, 1280)[:b]
        y = self.norm(tokens)[:, 5:]
        return y.transpose(1, 2).reshape(b, 1280, h // 16, w // 16).contiguous()


@contextmanager
def accelerated(video, home, adapter, progress):
    # GEM-X resolves these factories on its body_video module. Only the
    # single-use worker sees the substitutions. The installed files stay intact.
    cache = home / 'directml-v1'
    cache.mkdir(exist_ok=True)
    saved = video.YOLOXONNX, video.load_native77_detector, video.load_pose_checkpoint

    def yolo(path, **kwargs):
        return GpuYolo(path, adapter, **kwargs)

    def observations(*args, **kwargs):
        model = saved[1](*args, **kwargs)
        model.model.backbone = GpuDino(model.model.backbone, 'ViTPose', 8, 192, cache, adapter, progress)
        return model

    def pose(*args, **kwargs):
        model = saved[2](*args, **kwargs)
        model.backbone = GpuDino(model.backbone, 'Body', 4, 256, cache, adapter, progress)
        return model

    try:
        video.YOLOXONNX, video.load_native77_detector, video.load_pose_checkpoint = yolo, observations, pose
        yield
    finally:
        video.YOLOXONNX, video.load_native77_detector, video.load_pose_checkpoint = saved
