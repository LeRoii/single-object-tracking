#!/usr/bin/env python3
"""Recreate the deployment-only adapter substitutions from the compiled commit."""
import hashlib
from pathlib import Path
import subprocess
import sys
source='7f9f5598fc5bb99d1dd34460cfd43841d30ddbe4'
out=Path(sys.argv[1]);out.mkdir(parents=True,exist_ok=True)
s=subprocess.check_output(['git','show',source+':rk3566/nanotrack_v3/adapters/a8/native-lib_impl.cpp'],text=True)
base='/app/nanotrack_rk3588_a8_camera_seed_20261129'
s=s.replace(base+'/config/production-deployment.conf','/app/nanotrack_rk3588_fused4_20261209/config/production-deployment.conf').replace(base+'/log/frames.csv','/app/nanotrack_rk3588_4eea404_20261119/log/frames.csv').replace('nanotrack-a8-camera-seed-v1','nanotrack-a8-fused4-v1').replace('core_base=69edd22 adapter=a8-camera-seed-v1','source='+source+' adapter=a8-fused4-v1')
(out/'native-lib_impl.cpp').write_text(s)
trace=subprocess.check_output(['git','show',source+':docs/deployments/rk3588-a8-recognized-three-vote-20261127/diagnostic_trace.cpp'])
assert hashlib.sha256(trace).hexdigest()=='2e10606d5e565afc7522b30a1c984d642a8cb2f85f46d07f5bc57b76dbbbce98'
(out/'diagnostic_trace.cpp').write_bytes(trace)
