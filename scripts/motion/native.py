"""This entry point runs only in the private CUDA environment."""
import json
import os
from pathlib import Path
import sys
import numpy as np
import torch
from huggingface_hub import snapshot_download, hf_hub_download
from kimodo import load_model
from kimodo.tools import seed_everything

sys.path.insert(0, str(Path(__file__).resolve().parent))
import soma_npz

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
# Preserve the model's full output. Only the compatibility quaternion array
# follows the reduced body order used by previous Studio releases.
if r.shape not in ((len(p), 30, 3, 3), (len(p), 77, 3, 3)):
    raise ValueError('Expected SOMA-30 or SOMA-77 output')
q = soma_npz.matrices_to_xyzw(r[:, soma_npz.BODY] if r.shape[1] == 77 else r)
details = {key: output[key][0] for key in ('foot_contacts', 'global_rot_mats', 'posed_joints',
           'smooth_root_pos', 'global_root_heading') if output.get(key) is not None}
np.savez_compressed('source.npz', root_positions=p, local_rot_mats=r, local_rotations_xyzw=q, **details)
