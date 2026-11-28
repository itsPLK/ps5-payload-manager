#!/usr/bin/env python3
"""Local IP detection with scripted getifaddrs results; no real interfaces."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1' if sys.platform == 'darwin' else 'detect_leaks=1:halt_on_error=1')
os.environ.setdefault('UBSAN_OPTIONS', 'halt_on_error=1:print_stacktrace=1')
with tempfile.TemporaryDirectory(prefix='pldmgr-localip-') as temp:
    build = Path(temp)
    flags = shlex.split(os.environ.get('HOST_CC', 'clang')) + ['-std=c11', '-D_DEFAULT_SOURCE', '-g', '-O1', '-Wall', '-Wextra', '-pthread', '-ffunction-sections', '-fdata-sections', '-Iinclude', '-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    obj = build / 'utils.o'
    subprocess.run(flags + ['-include', 'tests/local_ip_hooks.h', '-c', 'src/utils.c', '-o', str(obj)], cwd=ROOT, check=True)
    binary = build / 'local_ip_tests'
    subprocess.run(flags + [str(obj), 'tests/local_ip_driver.c', '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections', '-o', str(binary)], cwd=ROOT, check=True)
    result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=10)
    assert result.returncode == 0, result.stdout + result.stderr
    print(result.stdout.strip())
