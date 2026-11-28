#!/usr/bin/env python3
"""Loopback HTTP health probe (#166) against real sockets; no PS5 services."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1' if sys.platform == 'darwin' else 'detect_leaks=1:halt_on_error=1')
os.environ.setdefault('UBSAN_OPTIONS', 'halt_on_error=1:print_stacktrace=1')
with tempfile.TemporaryDirectory(prefix='pldmgr-probe-') as temp:
    binary = Path(temp) / 'probe_tests'
    flags = shlex.split(os.environ.get('HOST_CC', 'clang')) + ['-std=c11', '-D_DEFAULT_SOURCE', '-g', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread', '-Iinclude', '-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    subprocess.run(flags + ['src/http_probe.c', 'tests/probe_driver.c', '-o', str(binary)], cwd=ROOT, check=True)
    for case in ['ok', 'fragmented', 'refused', 'backlog', 'silent', 'garbage']:
        result = subprocess.run([str(binary), case], text=True, capture_output=True, timeout=10)
        assert result.returncode == 0, result.stdout + result.stderr
        print(result.stdout.strip())
