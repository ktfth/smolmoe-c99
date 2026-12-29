#!/usr/bin/env python3
"""Benchmark the existing named system-prefix cache on a Qwen2.5 ChatML model."""

import argparse
import json
import os
from pathlib import Path
import statistics
import struct
import subprocess
import tempfile
import time


def sample(common, cache, mode, length, round_number):
    args = common + ["--system", "A" + " A" * (length - 6)]
    if mode != "off":
        args += ["--prefix-cache", str(cache)]
    env = {**os.environ, "SMOLMOE_KV_CACHE": "0", "SMOLMOE_MANUAIS": ""}
    question = "Continue a lista: segunda-feira, terça-feira, quarta-feira,\n/sair\n"
    start = time.perf_counter()
    result = subprocess.run(args, input=question.encode(), capture_output=True, env=env, timeout=600)
    wall_seconds = time.perf_counter() - start
    diagnostics = result.stderr.decode("utf-8", errors="replace")
    if result.returncode:
        raise RuntimeError(f"runtime failed ({result.returncode}): {diagnostics}")
    marker = diagnostics.rfind('{"version"')
    if marker < 0:
        raise RuntimeError("the runtime did not emit statistics")
    stats = json.loads(diagnostics[marker:].splitlines()[0])
    expected = {"off": None, "prepare": "gravado", "hit": "carregado"}[mode]
    if stats.get("prefix_cache") != expected or not stats["generated_tokens"] or stats["threads"] != 1:
        raise RuntimeError(f"unexpected cache, token or thread state: {stats}")
    return dict(prefix_tokens=length, round=round_number, mode=mode, wall_seconds=wall_seconds,
                response=result.stdout.decode("utf-8"), **stats)


def verify_length(cache, expected):
    with cache.open("rb") as file:
        header = file.read(16)
    if len(header) != 16 or struct.unpack("=8sII", header) != (b"SMKVPRE1", 1, expected):
        raise RuntimeError(f"expected a ChatML prefix of exactly {expected} tokens")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", default="build/smolmoe.exe" if os.name == "nt" else "build/smolmoe")
    parser.add_argument("--model-dir", default="models/qwen2.5-0.5b-instruct")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--lengths", type=int, nargs="+", default=[128, 256, 512, 1024, 1536])
    parser.add_argument("--out", type=Path, required=True, help="new directory for results")
    options = parser.parse_args()
    if not 1 <= options.runs <= 100 or any(not 6 <= n <= 1900 for n in options.lengths):
        parser.error("runs must be in 1..100 and prefix lengths in 6..1900")
    if len(set(options.lengths)) != len(options.lengths):
        parser.error("duplicate prefix length")
    options.out.mkdir(parents=True, exist_ok=False)
    common = [str(Path(options.binary).resolve()), options.model_dir, "--interactive", "--context", "2048",
              "--threads", "1", "--batch", "32", "--seed", "1", "--tokens", "8", "--temperature", "0",
              "--no-tools", "--no-book", "--no-shell-escape", "--no-command-check"]

    summary = []
    with tempfile.TemporaryDirectory(prefix="smolmoe-kv-") as temp, (options.out / "samples.jsonl").open("w", encoding="utf-8") as log:
        for length in options.lengths:
            cache = Path(temp) / f"{length}.kv"
            preparation = sample(common, cache, "prepare", length, -1)
            verify_length(cache, length)
            log.write(json.dumps(preparation, ensure_ascii=False) + "\n")
            times = {"off": [], "hit": []}
            for i in range(options.runs):
                order = ("hit", "off") if i % 2 else ("off", "hit")
                for mode in order:
                    row = sample(common, cache, mode, length, i)
                    log.write(json.dumps(row, ensure_ascii=False) + "\n")
                    log.flush()
                    if row["response"] != preparation["response"]:
                        raise RuntimeError(f"cache changed the greedy response at {length} tokens")
                    times[mode].append(row["ttft_seconds"])
            off, hit = statistics.median(times["off"]), statistics.median(times["hit"])
            summary.append(dict(prefix_tokens=length, runs=options.runs, ttft_off_seconds=off, ttft_hit_seconds=hit,
                                reduction=1 - hit / off))
    metadata = dict(args=common, system_text='"A" followed by (prefix_tokens - 6) copies of " A"',
                    os_page_cache="unknown", runs=options.runs, summary=summary)
    content = json.dumps(metadata, ensure_ascii=False, indent=2) + "\n"
    (options.out / "summary.json").write_text(content, encoding="utf-8")
    print(content, end="")


if __name__ == "__main__":
    main()
