# SPDX-License-Identifier: GPL-3.0-or-later
# Hallway Engine by LoreanXavier, modified for XStation UWP.
from pathlib import Path
import subprocess, concurrent.futures
b=Path('builds/pt-local')
dest=Path('uwp/shaders')
dest.mkdir(exist_ok=True)
required=set(Path(__file__).with_name('sm64-shaders.txt').read_text().splitlines())
def one(h):
    stage={'comp':'cs','vert':'vs','frag':'ps'}[h.stem.split('.')[-1]]
    out=dest/(h.stem+'.dxil')
    r=subprocess.run([b/'_deps/dxc-src/bin/x64/dxc.exe','-nologo','-T',stage+'_6_4','-E','main','-Fo',out,h],capture_output=True,text=True)
    r.check_returncode()
with concurrent.futures.ThreadPoolExecutor(8) as ex:list(ex.map(one,[b/'d3d12_work'/(s+'.hlsl') for s in sorted(required)]))
print(len(list(dest.glob('*.dxil'))),'compiled')
