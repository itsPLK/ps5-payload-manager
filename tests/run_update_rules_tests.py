#!/usr/bin/env python3
"""The C update rules (src/update_rules.c) against the cases shared with the UI.

frontend/tests/updateRulesFixtures.test.mjs runs the same file through
versions.js and payloadStatus.js, so the payload API and the UI agree.
"""
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1' if sys.platform == 'darwin' else 'detect_leaks=1:halt_on_error=1')
os.environ.setdefault('UBSAN_OPTIONS', 'halt_on_error=1:print_stacktrace=1')
fixtures = json.loads((ROOT / 'tests/fixtures/update_status_cases.json').read_text())

def cell(value):
    assert value is None or ('\t' not in value and '\n' not in value and value != '\\N'), value
    return '\\N' if value is None else value

lines, expected, labels = [], [], []
for case in fixtures['compare']:
    lines.append('\t'.join(['C'] + [cell(case[k]) for k in ('a', 'b', 'last_update_a', 'last_update_b')]))
    expected.append(str(case['expected'])); labels.append(json.dumps(case))
for case in fixtures['status']:
    values = [case[side].get(k) for side in ('catalog', 'installed') for k in ('version', 'last_update', 'checksum')]
    lines.append('\t'.join(['S'] + [cell(v) for v in values]))
    expected.append(case['expected']); labels.append(json.dumps(case))

with tempfile.TemporaryDirectory(prefix='pldmgr-update-rules-') as temp:
    binary = Path(temp) / 'update_rules_tests'
    flags = shlex.split(os.environ.get('HOST_CC', 'clang')) + ['-std=c11', '-D_DEFAULT_SOURCE', '-g', '-O1',
        '-Wall', '-Wextra', '-Werror', '-Iinclude', '-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    subprocess.run(flags + ['src/update_rules.c', 'tests/update_rules_driver.c', '-o', str(binary)], cwd=ROOT, check=True)
    # Local-time dates must not depend on the host's time zone.
    for tz in ('UTC', 'America/Los_Angeles', 'Asia/Tokyo'):
        result = subprocess.run([str(binary)], input='\n'.join(lines) + '\n', text=True, capture_output=True,
                                env={**os.environ, 'TZ': tz}, check=True)
        actual = result.stdout.splitlines()
        failures = [f'{label}: expected {e}, got {a}' for label, e, a in zip(labels, expected, actual) if e != a]
        assert len(actual) == len(expected), (len(actual), len(expected), result.stderr)
        assert not failures, '\n'.join(failures)
print(f"Update rules: {len(fixtures['compare'])} compare and {len(fixtures['status'])} status cases match the UI")
