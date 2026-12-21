"""This entry point runs only in the private CUDA environment."""
import json
import os
from pathlib import Path
import sys
import numpy as np
from scipy.spatial.transform import Rotation
import torch
from huggingface_hub import snapshot_download, hf_hub_download
from kimodo import load_model
from kimodo.tools import seed_everything

name, folder, action = sys.argv[1:]
if not torch.cuda.is_available():
    raise RuntimeError('CUDA is unavailable. Check the NVIDIA driver or choose kimodo.cpp.')
if action == 'install':
    # Fail before downloading the much larger weights if Llama access is missing.
    hf_hub_download('meta-llama/Meta-Llama-3-8B-Instruct', 'config.json')
    snapshot_download('nvidia/' + name, local_dir=folder)
if not (Path(folder) / 'config.yaml').is_file() or Path(folder).name != name:
    raise ValueError('Select config.yaml inside the ' + name + ' checkpoint directory')
model = load_model(name, device='cuda:0', default_family='Kimodo')
if action == 'install':
    sys.exit(0)
job = json.loads(Path('request.json').read_text(encoding='utf8'))
seed_everything(job['seed'])
with torch.inference_mode():
    output = model([job['prompt']], [job['frames']], num_denoising_steps=job['steps'],
                   num_samples=1, multi_prompt=True, post_processing=False, return_numpy=True)
p = output['root_positions'][0]
r = output['local_rot_mats'][0]
if r.shape[1] == 77:
    r = model.skeleton.from_SOMASkeleton77(torch.from_numpy(r)).cpu().numpy()
q = Rotation.from_matrix(r.reshape(-1, 3, 3)).as_quat().reshape(len(p), 30, 4)
np.savez_compressed('source.npz', root_positions=p, local_rotations_xyzw=q)
