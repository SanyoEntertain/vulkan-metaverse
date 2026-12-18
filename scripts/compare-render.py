#!/usr/bin/env python3
"""Compare model groups against a matched background, then render paired videos."""
import argparse
import csv
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import numpy as np
from PIL import Image, ImageDraw


def summarize(rows):
    result = {}
    for key in rows[0]:
        if key == 'frame':
            continue
        values = np.array([float(row[key]) for row in rows])
        result[key] = dict(zip(('median', 'p95', 'p99'), np.percentile(values, [50, 95, 99]).tolist()))
    result['fps'] = 1000 / result['frame_ms']['median']
    return result


def cases(target, mixed):
    # Keep the same orbit even in the baseline where the focused group is hidden.
    focus = [] if target == 'all' else ['--focus', target]
    key = 'tests' if target == 'all' else target
    scene = focus if mixed or target == 'all' else ['--solo', target]
    return {'baseline': focus + ['--hide', key if mixed else 'tests'],
            'polygon': scene, 'gaussian': scene + ['--gaussian', key]}


def incremental(report, mode):
    result = {}
    for key in ('frame_ms', 'cpu_ms', 'gpu_ms', 'allocated_mib'):
        delta = report[mode][key]['median'] - report['baseline'][key]['median']
        result[key] = {'group': delta, 'per_placement': delta / report['placements']}
    return result


def quality(a, b):
    # Local luminance SSIM over 8x8 blocks; compare the unencoded, display-referred frames.
    def blocks(image):
        h, w = image.shape[:2]
        y = image @ np.array([.299, .587, .114], dtype=np.float32)
        return y[:h//8*8, :w//8*8].reshape(h//8, 8, w//8, 8).transpose(0, 2, 1, 3).reshape(-1, 64)
    x, y = blocks(a), blocks(b)
    u, v = x.mean(1), y.mean(1)
    x, y = x-u[:, None], y-v[:, None]
    ssim = ((2*u*v+2.55**2) * (2*(x*y).mean(1)+7.65**2) /
            ((u*u+v*v+2.55**2)*((x*x+y*y).mean(1)+7.65**2)))
    diff = np.abs(a-b)
    return [float(diff.mean()), float((diff*diff).mean()), float(ssim.mean())]


def encode(args, dest, path, other=None):
    cmd = ['ffmpeg', '-loglevel', 'error', '-y']
    for folder in [path, other] if other else [path]:
        cmd += ['-framerate', str(args.fps), '-i', str(folder/'%06d.bmp')]
    pad = 'pad=ceil(iw/2)*2:ceil(ih/2)*2'
    cmd += ['-filter_complex', 'hstack,'+pad] if other else ['-vf', pad]
    subprocess.run(cmd + ['-c:v', 'libx264', '-crf', '16', '-pix_fmt', 'yuv420p', str(dest)], check=True)


def visuals(args, folder, a, b):
    errors, temporal = [], []
    previous = None
    for i in range(args.frames):
        def load(path):
            with Image.open(path/f'{i:06d}.bmp') as frame:
                return np.asarray(frame.convert('RGB'), dtype=np.float32)
        x, y = load(a), load(b)
        if x.shape != y.shape or min(x.shape[:2]) < 8:
            raise RuntimeError('Invalid or mismatched frame dimensions')
        errors.append(quality(x, y))
        delta = x-y
        if previous is not None:
            temporal.append(float(np.abs(delta-previous).mean()))
        previous = delta
        if i == args.frames//2:
            heat = np.clip(np.abs(delta).mean(2)*4, 0, 255).astype('uint8')
            Image.fromarray(heat).save(folder/'difference.png')
    for label, path in [('polygon', a), ('gaussian', b)]:
        encode(args, folder/f'{label}.mp4', path)
    encode(args, folder/'comparison.mp4', a, b)
    mae, mse, ssim = np.mean(errors, axis=0).tolist()
    return dict(mae=mae, ssim=ssim, psnr=10*math.log10(255**2/mse) if mse else 'inf',
                temporal_delta_mae=float(np.mean(temporal)) if temporal else None)


def chart(dest, reports, key):
    values = [(name, *(v[mode][key]['median'] for mode in ('polygon', 'gaussian'))) for name, v in reports.items()]
    scale = 540/max(1.e-6, max(max(p, g) for _, p, g in values))
    img = Image.new('RGB', (830, 40+len(values)*46), '#121c27')
    draw = ImageDraw.Draw(img)
    draw.text((10, 10), f'{key} median     Polygon (blue) / Gaussian (orange)')
    for i, (name, p, g) in enumerate(values):
        y = 35+i*46
        draw.text((10, y), name)
        for val, color in [(p, '#52aaff'), (g, '#ffab55')]:
            end = 145+val*scale
            draw.rectangle((145, y, end, y+12), fill=color)
            draw.text((end+5, y), f'{val:.3f}')
            y += 17
    img.save(dest)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('output', type=Path, help='new output directory')
    p.add_argument('--model', action='append', dest='models', help='test model ID or all; repeatable, default: each type separately')
    p.add_argument('--mixed', action='store_true', help='keep other test models visible in Polygon mode')
    p.add_argument('--frames', type=int, default=180)
    p.add_argument('--fps', type=int, default=30)
    p.add_argument('--runs', type=int, default=3)
    p.add_argument('--visual-only', action='store_true')
    p.add_argument('--no-video', action='store_true')
    import sys
    if '--' not in sys.argv:
        p.error('append -- VIEWER SCENE [scene options]')
    cut = sys.argv.index('--')
    args, cmd = p.parse_args(sys.argv[1:cut]), sys.argv[cut+1:]
    controlled = {'--gaussian', '--solo', '--focus', '--hide', '--frames', '--sequence', '--sweep', '--metrics',
                  '--benchmark', '--capture', '--list-models', '--bake-gi', '--cook-splats', '--cook-assets'}
    if not cmd or controlled.intersection(cmd) or args.runs < 1 or args.fps < 1 or args.frames < (1 if args.visual_only else 17):
        p.error('invalid parameters or conflicting viewer options')
    if not args.no_video and not shutil.which('ffmpeg'):
        p.error('ffmpeg is required for video')
    if args.visual_only and args.no_video:
        p.error('nothing to run')
    out = args.output
    listing = subprocess.check_output(cmd+['--list-models'], text=True)
    models = {}
    for line in listing.splitlines():
        if line.startswith('Model\t'):
            _, key, count, draws, name = line.split('\t', 4)
            if not re.fullmatch(r'[a-zA-Z0-9_-]+', key) or key in models or int(count) <= 0:
                p.error('invalid model list')
            if int(draws):
                models[key] = dict(name=name, placements=int(count), draws=int(draws))
    targets = args.models or list(models)
    if not models or len(set(targets)) != len(targets) or any(k not in models and k != 'all' for k in targets):
        p.error('unknown or duplicate test model; see --list-models')
    out.mkdir(parents=True, exist_ok=False)
    rev = subprocess.run(['git', 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
    manifest = dict(command=cmd, viewer=os.getenv('GLTF_VIEWER'), revision=rev, models=models, targets=targets,
                    settings=vars(args), runs=[])
    reports, rows = {}, []
    signature = None
    for target in targets:
        folder = out/'models'/target
        folder.mkdir(parents=True)
        modes = cases(target, args.mixed)
        samples = {mode: [] for mode in modes}

        def run(mode, *extra):
            nonlocal signature
            command = cmd+modes[mode]+['--frames', str(args.frames), *map(str, extra)]
            result = subprocess.run(command, capture_output=True, text=True)
            if result.returncode:
                raise RuntimeError(result.stdout+result.stderr)
            env = sorted(set(re.findall(r'^(?:Vulkan device|Driver version|Framebuffer): .+$', result.stdout, re.M)))
            if len(env) != 3 or signature not in (None, env) or 'missing/stale probe' in result.stderr:
                raise RuntimeError('Unstable framebuffer/device or stale probes: '+result.stdout+result.stderr)
            signature = env
            manifest['runs'].append(dict(command=command, stdout=result.stdout, stderr=result.stderr))
            (out/'manifest.json').write_text(json.dumps(manifest, default=str, indent=2))

        count = sum(m['placements'] for m in models.values()) if target == 'all' else models[target]['placements']
        report = {'placements': count}
        if not args.visual_only:
            for r in range(args.runs):
                order = list(modes)
                shift = r % len(order)
                for mode in order[shift:]+order[:shift]:
                    path = folder/f'{mode}-{r}.csv'
                    run(mode, '--metrics', path)
                    with path.open() as f:
                        batch = list(csv.DictReader(f))
                    if len(batch) != args.frames-16 or not any(float(row['gpu_ms']) for row in batch):
                        raise RuntimeError('Incomplete samples or GPU timestamps unavailable')
                    if mode == 'gaussian' and not any(int(row['splats']) for row in batch):
                        raise RuntimeError(f'No Gaussian submissions for {target}')
                    if ('--probes' in cmd or '--reflections' in cmd) and any(row['probe_valid'] != '1' for row in batch):
                        raise RuntimeError('Requested probes not active; check cache and visibility')
                    samples[mode].extend(batch)
                    rows.extend(dict(model=target, placements=count, mode=mode, run=r, **row) for row in batch)
            report.update({mode: summarize(batch) for mode, batch in samples.items()})
            report['incremental'] = {mode: incremental(report, mode) for mode in ('polygon', 'gaussian')}
        if not args.no_video:
            with tempfile.TemporaryDirectory(dir=folder) as tmp:
                a, b = Path(tmp)/'polygon', Path(tmp)/'gaussian'
                run('polygon', '--sequence', a)
                run('gaussian', '--sequence', b)
                report['quality'] = visuals(args, folder, a, b)
        (folder/'metrics.json').write_text(json.dumps(report, indent=2))
        reports[target] = report
    if rows:
        with (out/'metrics.csv').open('w', newline='') as f:
            writer = csv.DictWriter(f, fieldnames=rows[0].keys())
            writer.writeheader()
            writer.writerows(rows)
        (out/'charts').mkdir()
        for key in ['gpu_ms', 'frame_ms', 'allocated_mib']:
            chart(out/'charts'/f'{key}.png', reports, key)
    with (out/'summary.md').open('w') as f:
        print('# Polygon / Gaussian\n\n', *signature, sep='\n', file=f)
        print('\nBaseline: '+('other models + environment' if args.mixed else 'environment only')+
              '. Delta = median minus baseline median. Per placement includes off-screen copies.', file=f)
        print('\n| Model | N | Mode | Frame ms | GPU ms median / p95 / p99 | GPU Δ ms | Δ ms / placement | Alloc MiB | MAE | SSIM | PSNR |\n'
              '|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|', file=f)
        for target, report in reports.items():
            q = report.get('quality', {})
            for mode in (('polygon', 'gaussian') if args.visual_only else ('baseline', 'polygon', 'gaussian')):
                stats = report.get(mode, {})
                gpu = ' / '.join(f'{v:.3f}' for v in stats.get('gpu_ms', {}).values())
                delta = report.get('incremental', {}).get(mode, {}).get('gpu_ms', {})
                fields = [target, report['placements'], mode, stats.get('frame_ms', {}).get('median'), gpu,
                          delta.get('group'), delta.get('per_placement'), stats.get('allocated_mib', {}).get('median')]
                fields += [q.get(k) if mode == 'gaussian' else None for k in ('mae', 'ssim', 'psnr')]
                print('| '+' | '.join(f'{v:.4f}' if isinstance(v, float) else str(v or '-') for v in fields)+' |', file=f)


if __name__ == '__main__':
    main()
