#!/usr/bin/env python3
"""The payload API backend with real storage, sources, catalogs and installs.

Only the network, the ELF loader and notifications are replaced (see
tests/payload_api_driver.c). Storage lives in a temporary directory.
"""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1' if sys.platform == 'darwin' else 'detect_leaks=1:halt_on_error=1')
os.environ.setdefault('UBSAN_OPTIONS', 'halt_on_error=1:print_stacktrace=1')

with tempfile.TemporaryDirectory(prefix='pldmgr-payload-api-') as temp:
    build = Path(temp)
    storage = build / 'data'
    storage.mkdir()
    (build / 'pldmgr.h').write_text((ROOT / 'include/pldmgr.h').read_text().replace('/data/pldmgr', str(storage)))
    (build / 'assets_cacert_pem.h').write_text('static const unsigned char assets_cacert_pem[]={0};\nstatic const unsigned int assets_cacert_pem_len=0;\n')
    flags = shlex.split(os.environ.get('HOST_CC', 'clang')) + ['-std=c11', '-D_DEFAULT_SOURCE', '-g', '-O1', '-Wall', '-Wextra',
        '-pthread', '-ffunction-sections', '-fdata-sections', '-I' + str(build), '-Iinclude',
        '-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    objects = []
    for name in [
        'payload_api', 'payload_api_errors', 'update_rules', 'sources', 'versions',
        'repository', 'slot', 'config', 'json_helpers', 'utils', 'sha256',
    ]:
        extra = []
        if name == 'repository':
            # The driver supplies the network.
            extra = ['-Ddownload_to_file=unused_download', '-Ddownload_to_file_limited=unused_download_limited']
        obj = build / (name + '.o')
        subprocess.run(flags + extra + ['-c', f'src/{name}.c', '-o', str(obj)], cwd=ROOT, check=True)
        objects.append(str(obj))
    binary = build / 'payload_api_tests'
    gc = '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'
    subprocess.run(flags + objects + ['tests/payload_api_driver.c', gc, '-lcurl', '-o', str(binary)], cwd=ROOT, check=True)
    result = subprocess.run([str(binary)], cwd=ROOT, text=True, capture_output=True)
    sys.stderr.write(result.stderr)
    assert result.returncode == 0, result.stdout
    print(result.stdout.strip())
