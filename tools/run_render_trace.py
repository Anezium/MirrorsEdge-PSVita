#!/usr/bin/env python3
"""Host GXM command-contract test. No emulator or console; needs VitaSDK headers.
Extracts the unmodified production submission methods, stubs GXM command sinks,
and checks program/uniform ownership at each draw (not GPU rasterization).
"""
import argparse
import os
from pathlib import Path
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--build', default='build/host-aq')
p.add_argument('--sdk', default=os.environ.get('VITASDK', '/Users/anezium/vitasdk'))
a = p.parse_args()
root = Path(__file__).resolve().parents[1]
build = (root / a.build).resolve()
build.mkdir(parents=True, exist_ok=True)
s = (root / 'src/vita/render.cpp').read_text()
names = ['wait_previous_frame', 'set_vertex_matrix', 'set_fragment_tint', 'set_fragment_tints',
         'set_identity_wvp', 'set_ui_wvp', 'draw_text', 'draw_frame']
parts = []
for name in names:
    start = s.index('void Renderer::' + name + '(')
    body = s.index('{', start)
    depth, end = 1, body + 1
    while depth:
        depth += (s[end] == '{') - (s[end] == '}')
        end += 1
    parts.append(s[start:end])
(build / 'render_methods.inc').write_text('\n'.join(parts))
subprocess.run(['clang++', '-std=c++17', '-Isrc', '-I' + str(build), '-idirafter',
                a.sdk + '/arm-vita-eabi/include', 'tests/render/trace.cpp',
                'src/vita/camera.cpp', '-o', str(build / 'render_trace')], cwd=root, check=True)
subprocess.run([str(build / 'render_trace')], cwd=root, check=True)
