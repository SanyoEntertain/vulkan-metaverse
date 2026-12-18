#!/usr/bin/env python3
"""Stage the local ZIPs listed in sponza-stress-assets.tsv, without overwriting assets."""

import argparse
import json
from pathlib import Path, PurePosixPath
import shutil
import stat
import tempfile
from urllib.parse import unquote, urlsplit
from zipfile import BadZipFile, ZipFile


SCRIPTS = Path(__file__).resolve().parent
ASSETS = SCRIPTS.parent / 'samples/sponza_samples/stress_assets'


def local_path(name):
    if '\\' in name or ':' in name or any(p in ('', '.', '..') for p in name.split('/')):
        raise ValueError(f'Unsafe local path: {name!r}')
    return PurePosixPath(name)


def stage(source, model, dest):
    with ZipFile(source) as archive:
        members = {}
        for member in archive.infolist():
            path = local_path(member.filename.removesuffix('/'))
            kind = stat.S_IFMT(member.external_attr >> 16)
            if kind not in (0, stat.S_IFDIR if member.is_dir() else stat.S_IFREG):
                raise ValueError(f'Not a regular file/directory: {path}')
            if not member.is_dir():
                if path in members:
                    raise ValueError(f'Duplicate ZIP member: {path}')
                members[path] = member

        if members[model].file_size > 16 * 1024**2:
            raise ValueError(f'glTF manifest is too large: {model}')
        data = json.loads(archive.read(members[model]))
        selected = {model}
        for entry in data.get('buffers', []) + data.get('images', []):
            uri = entry.get('uri')
            if uri is None or uri.startswith('data:'):
                continue
            parts = urlsplit(uri)
            if parts.scheme or parts.netloc or parts.query or parts.fragment:
                raise ValueError(f'Expected a local glTF dependency: {uri!r}')
            selected.add(model.parent / local_path(unquote(parts.path)))
        selected.update(p for p in members if p.name.lower().startswith(('license', 'credits', 'readme', 'copying')))
        if sum(members[p].file_size for p in selected) > 2 * 1024**3:
            raise ValueError('Selected dependencies exceed the 2 GiB per-model limit')

        with tempfile.TemporaryDirectory(prefix='.import-', dir=dest.parent) as tmp:
            staged = Path(tmp) / 'asset'
            for path in sorted(selected):
                target = staged / path
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(members[path]) as original, target.open('xb') as output:
                    shutil.copyfileobj(original, output)
            staged.rename(dest)
    return len(selected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', nargs='?', type=Path, default=Path.home() / 'Downloads/temp-models')
    args = parser.parse_args()
    ASSETS.mkdir(parents=True, exist_ok=True)
    for line in (SCRIPTS / 'sponza-stress-assets.tsv').read_text().splitlines():
        if not line or line.startswith('#'):
            continue
        asset, filename, model, _ = line.split('\t')
        dest = ASSETS / asset
        if dest.exists() or dest.is_symlink():
            if (dest / model).is_file():
                print(f'{asset}: already present')
                continue
            parser.exit(1, f'{asset}: destination exists without {model}: {dest}\n')
        try:
            files = stage(args.source / filename, local_path(model), dest)
        except (BadZipFile, KeyError, OSError, ValueError) as error:
            parser.exit(1, f'{filename}: {error}\n')
        print(f'{asset}: imported {files} files')


if __name__ == '__main__':
    main()
