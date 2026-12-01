#!/usr/bin/env python3
"""The DNS fallback packet code (src/dns_fallback.c) under ASan/UBSan."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1' if sys.platform == 'darwin' else 'detect_leaks=1:halt_on_error=1')
os.environ.setdefault('UBSAN_OPTIONS', 'halt_on_error=1:print_stacktrace=1')

with tempfile.TemporaryDirectory(prefix='pldmgr-dns-fallback-') as temp:
    binary = Path(temp) / 'dns_fallback_tests'
    flags = shlex.split(os.environ.get('HOST_CC', 'clang')) + ['-std=c11', '-D_DEFAULT_SOURCE', '-g', '-O1',
        '-Wall', '-Wextra', '-Werror', '-Iinclude', '-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    subprocess.run(flags + ['src/dns_fallback.c', 'tests/dns_fallback_driver.c', '-o', str(binary)], cwd=ROOT, check=True)
    result = subprocess.run([str(binary)], text=True, capture_output=True)
    sys.stderr.write(result.stderr)
    if result.returncode:
        sys.exit(result.returncode)
    print(result.stdout.strip())
