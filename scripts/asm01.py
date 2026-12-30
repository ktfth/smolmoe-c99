"""Linux ASM-01. Run from repo root after building both CLI variants (docs/ASM-01.md)."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile

PROMPT = "A capital do Brasil é"
COMMON = ["--prompt", PROMPT, "--temperature", "0", "--seed", "1",
          "--context", "2048", "--memory-budget", "8G"]
MODES = [[], ["--asm-dot"], ["--asm-dot2"]]


def run(binary, model, threads, batch, mode, trace=None):
    tokens = 5 if trace else 12
    args = [binary, "--model", model, *COMMON, "--tokens", str(tokens), "--threads", str(threads),
            "--batch", str(batch), *MODES[mode]]
    if trace:
        args.extend(["--trace", trace])
    p = subprocess.run(args, env=dict(os.environ, SMOLMOE_KV_CACHE="0"), capture_output=True)
    if p.returncode:
        raise RuntimeError(p.stderr.decode())
    stats = json.loads(p.stderr.splitlines()[-1])
    if stats["threads"] != threads or stats["batch"] != batch or stats["generated_tokens"] != tokens:
        raise RuntimeError(stats)
    if mode and stats.get("asm_dot") != ["", "Q8 + Q5", "Q8 + Q5x2"][mode]:
        raise RuntimeError(stats)
    stats["sha256"] = hashlib.sha256(p.stdout).hexdigest()
    return stats


def validate(args):
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "trace"
        for fmt in ("q5", "q8"):
            reference = None
            for threads in (1, 2, 4):
                for batch in (1, 32):
                    for mode in range(3 if fmt == "q5" else 2):
                        stats = run(args.check, getattr(args, fmt), threads, batch, mode, path)
                        trace = path.read_bytes()
                        if not trace or trace.count(b"\n") != stats["processed_tokens"]:
                            raise RuntimeError("incomplete trace")
                        if reference is None:
                            reference = trace
                        if trace != reference:
                            for pos, (a, b) in enumerate(zip(reference.splitlines(), trace.splitlines())):
                                if a != b:
                                    for i, (x, y) in enumerate(zip(a.split(), b.split())):
                                        if x != y:
                                            raise RuntimeError((fmt, threads, batch, mode, pos, i - 1, x, y))
                            raise RuntimeError("trace length mismatch")
                        pre, dec = stats["prefill_calls"], stats["decode_calls"]
                        # A one-token remainder also takes the single-vector path.
                        single = batch == 1 or stats["prompt_tokens"] % batch == 1
                        if (bool(sum(dec[:2])) != bool(mode) or (mode and not dec[int(fmt == "q5")])
                                or bool(sum(pre[:2])) != bool(mode and single)):
                            raise RuntimeError(stats)
                        rows.append(dict(format=fmt, threads=threads, batch=batch, mode=mode,
                                         positions=stats["processed_tokens"], trace_sha256=hashlib.sha256(trace).hexdigest(),
                                         prefill_calls=pre, decode_calls=dec, output=stats["sha256"]))
                        print(fmt, threads, batch, mode, "OK", flush=True)
    return rows


def summary(vals):
    m = statistics.median(vals)
    return dict(median=m, mad=statistics.median(abs(x - m) for x in vals))


def report(samples, metrics):
    result = {}
    for name in metrics:
        a, b = [[pair[k][name] for pair in samples] for k in range(2)]
        if not all(a + b):
            result[name] = dict(value=None, reason="counter unavailable or zero")
            continue
        result[name] = dict(base=summary(a), asm=summary(b),
                            paired_change_pct=summary([100 * (y / x - 1) for x, y in zip(a, b)]))
    return dict(summary=result, pairs=samples)


def measure(args):
    if len(os.sched_getaffinity(0)) != 1:
        raise RuntimeError("pin with taskset -c CPU")
    micro = {}
    lines = subprocess.check_output([args.binary.with_name("test-asm"), "--bench"], text=True)
    for line in lines.splitlines():
        fmt, size, variant, pair, side, ns, cycles, checksum = line.split()
        key = f"{fmt}-{size}-{variant}"
        pairs = micro.setdefault(key, [[None, None] for _ in range(9)])
        pairs[int(pair)-1][int(side)] = dict(ns=float(ns), cycles=float(cycles) or None, checksum=checksum)
    result = {k: report(v, ["ns", "cycles"]) for k, v in micro.items()}
    for fmt, variant in [("q5", 1), ("q5", 2), ("q8", 1)]:
        model = getattr(args, fmt)
        key = f"{fmt}-runtime-{variant}"
        # Exercise the regular last-logit path once with counters, then time without instrumentation.
        counts = run(args.check, model, 1, 32, variant)
        samples = []
        for p in range(10):
            pair = [None, None]
            for side in (p % 2, 1 - p % 2):
                s = run(args.binary, model, 1, 32, side * variant)
                if s["sha256"] != counts["sha256"]:
                    raise RuntimeError(s)
                pair[side] = {k: s[k] for k in ("ttft_seconds", "prefill_tokens_per_second",
                              "decode_tokens_per_second", "rss_peak_bytes", "sha256")}
            if p:
                samples.append(pair)
            print(key, p, flush=True)
        result[key] = report(samples, ["ttft_seconds", "prefill_tokens_per_second",
                                       "decode_tokens_per_second", "rss_peak_bytes"])
        result[key].update(prefill_calls=counts["prefill_calls"], decode_calls=counts["decode_calls"],
                           backend=counts["backend"], prompt_tokens=counts["prompt_tokens"])
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("validate", "measure"))
    parser.add_argument("q8", type=Path)
    parser.add_argument("q5", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--binary", type=Path, default=Path("build/asm/smolmoe"))
    parser.add_argument("--check", type=Path, default=Path("build/check/smolmoe"))
    options = parser.parse_args()
    data = validate(options) if options.action == "validate" else measure(options)
    flags = COMMON + ["--tokens", "5" if options.action == "validate" else "12"]
    options.out.write_text(json.dumps(dict(args=flags, affinity=sorted(os.sched_getaffinity(0)), data=data),
                                       indent=2) + "\n")
