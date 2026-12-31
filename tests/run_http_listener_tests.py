#!/usr/bin/env python3
"""Host tests for HttpListener self-healing accept loop with real libmicrohttpd."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SCENARIOS = [
    "classify",
    "serve",
    "recover-shutdown",
    "recover-occupied",
    "request-rebind",
    "stop-during-backoff",
    "initial-bind-busy",
]

parser = argparse.ArgumentParser()
parser.add_argument("--thread-sanitize", action="store_true")
args = parser.parse_args()

os.environ.setdefault(
    "ASAN_OPTIONS",
    "detect_leaks=0:halt_on_error=1" if sys.platform == "darwin" else "detect_leaks=1:halt_on_error=1",
)
os.environ.setdefault("UBSAN_OPTIONS", "halt_on_error=1:print_stacktrace=1")
os.environ.setdefault("TSAN_OPTIONS", "halt_on_error=1")

try:
    mhd_flags = shlex.split(
        subprocess.check_output(["pkg-config", "--cflags", "--libs", "libmicrohttpd"], text=True)
    )
except (FileNotFoundError, subprocess.CalledProcessError):
    raise SystemExit("Install libmicrohttpd-dev and pkg-config, or use tests/Dockerfile.")

with tempfile.TemporaryDirectory(prefix="pldmgr-listener-") as temp:
    binary = Path(temp) / "http_listener_tests"
    sanitize = "-fsanitize=thread" if args.thread_sanitize else "-fsanitize=address,undefined"
    cmd = (
        shlex.split(os.environ.get("HOST_CC", "clang"))
        + [
            "-std=c11",
            "-D_DEFAULT_SOURCE",
            "-g",
            "-O1",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-pthread",
            "-Iinclude",
            "-fno-omit-frame-pointer",
            sanitize,
            "src/http_listener.c",
            "tests/http_listener_driver.c",
            "-o",
            str(binary),
        ]
        + mhd_flags
    )
    subprocess.run(cmd, cwd=ROOT, check=True)

    for scenario in SCENARIOS:
        result = subprocess.run([str(binary), scenario], text=True, capture_output=True, timeout=15)
        if result.returncode != 0:
            sys.stderr.write(f"FAILED {scenario} (rc={result.returncode}):\n{result.stdout}{result.stderr}\n")
            sys.exit(result.returncode)
        print(result.stdout.strip())

    mode = "TSan" if args.thread_sanitize else "ASan+UBSan"
    print(f"HTTP listener: {len(SCENARIOS)} scenarios passed ({mode})")
