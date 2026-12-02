"""Compare the native Python getter with the synchronous :python3 provider."""

import argparse
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile


CALLS = 10_000
SAMPLES = 9
WARMUP = 1_000

PAYLOAD = """
import json
import os
import sys
from time import perf_counter_ns

def sample_current_line(count):
    start = perf_counter_ns()
    for _ in range(count):
        line = getter()
    elapsed = perf_counter_ns() - start
    assert line == "Neovim café", line
    return elapsed / count

sample_current_line({warmup})
def record_current_line():
    duration = sample_current_line({calls})
    with open(os.environ["NVIM_BENCHMARK_RESULT"], "a", encoding="utf-8") as report:
        print(json.dumps([backend, sys.version.split()[0], duration]), file=report)
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nvim", type=Path, help="Python-enabled Neovim binary")
    parser.add_argument("provider_python", type=Path, help="Python interpreter with pynvim installed")
    args = parser.parse_args()
    runtime = Path(__file__).resolve().parents[3] / "runtime"

    with tempfile.TemporaryDirectory(prefix="nvim-benchmark-") as directory:
        scratch = Path(directory)
        source = scratch / "payload.py"
        result = scratch / "result.jsonl"
        commands = scratch / "benchmark.vim"
        source.write_text(PAYLOAD.format(warmup=WARMUP, calls=CALLS), encoding="utf-8")
        env = dict(os.environ)
        env.update({
            "VIMRUNTIME": str(runtime),
            "NVIM_LOG_FILE": str(scratch / "nvim.log"),
            "NVIM_BENCHMARK_PYTHON": str(args.provider_python.absolute()),
            "NVIM_BENCHMARK_SOURCE": str(source),
            "NVIM_BENCHMARK_RESULT": str(result),
        })
        env.pop("NVIM_PYTHON_LOG_FILE", None)
        argv = [
            str(args.nvim.absolute()), "--headless", "-u", "NONE", "-i", "NONE", "-n",
            "--cmd", "let g:python3_host_prog = $NVIM_BENCHMARK_PYTHON",
            "-S", str(commands),
        ]
        setup = (
            'import os, vim; backend = {!r}; getter = {}; '
            'exec(open(os.environ["NVIM_BENCHMARK_SOURCE"], encoding="utf-8").read())'
        )
        lines = [
            'call setline(1, "Neovim café")',
            "pynative " + setup.format("native", "vim.nvim_get_current_line"),
            "python3 " + setup.format("rpc", "vim.api.get_current_line"),
        ]
        # Alternate which backend runs first in each pair.
        for index in range(SAMPLES):
            pair = ["pynative", "python3"]
            if index % 2:
                pair.reverse()
            for command in pair:
                lines.append(command + " record_current_line()")
        commands.write_text("\n".join([*lines, "qa!", ""]), encoding="utf-8")
        subprocess.run(argv, cwd=scratch, env=env, check=True, timeout=120)
        samples = [json.loads(line) for line in result.read_text(encoding="utf-8").splitlines()]

    versions = {version for _, version, _ in samples}
    if len(versions) != 1:
        raise SystemExit(f"The two paths must use the same CPython version, got {sorted(versions)}.")
    medians = {}
    print(f"CPython {versions.pop()} · {SAMPLES} samples of {CALLS:,} calls per path")
    for backend in ("native", "rpc"):
        durations = [ns / 1_000 for name, _, ns in samples if backend == name]
        if len(durations) != SAMPLES:
            raise SystemExit(f"Expected {SAMPLES} {backend} samples, got {len(durations)}.")
        medians[backend] = median(durations)
        print(f"{backend:>6}: {medians[backend]:.3f} µs/call median "
              f"({min(durations):.3f}–{max(durations):.3f} µs sample means)")
    print(f"RPC/native median latency ratio: {medians['rpc'] / medians['native']:.1f}×")


if __name__ == "__main__":
    main()
