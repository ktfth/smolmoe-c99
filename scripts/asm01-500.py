"""Run 500 differential Qwen2.5-0.5B cases on a Linux SM_DOT_TEST build."""
import argparse
import hashlib
import json
import os
import platform
import subprocess
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
from pathlib import Path

PROMPTS = [
    "Bom dia", "O sol", "Brasil:", "2 + 3 =", "def f(x):",
    "Café com", "A lua", "Uma árvore", "Vento e", "O gato",
    "1, 2,", "Olá,", "The next", "A cor", "A praia",
    "São José", "CPU e RAM", "Na rua", "O tempo", "É possível",
    "南方", "赤い", "¡Hola!", "Chuva", "A\nB",
]
BATCHES = [1, 2, 3, 4, 32]
VARIANTS = [("q8", "--asm-dot"), ("q8", "--asm-dot2"), ("q5", "--asm-dot"),
            ("q5", "--asm-dot2"), ("q5", "--asm-dot2")]
VOCAB = 151936
COMMON = ["--temperature", "0", "--seed", "1", "--context", "2048", "--memory-budget", "8G", "--tokens", "3"]


def cases():
    for i, prompt in enumerate(PROMPTS):
        for threads in range(1, 5):
            for k, (fmt, flag) in enumerate(VARIANTS):
                yield dict(id=20*i + 5*(threads-1) + k + 1, prompt=prompt, threads=threads,
                           batch=BATCHES[(i + k + threads) % len(BATCHES)], format=fmt,
                           flag=flag, kv_f16=(i + k + threads) % 2 == 0)


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def check_counters(stats, case, use_asm):
    n, b = stats["prompt_tokens"], case["batch"]
    # With full traces a single-token tail also goes through mat_rows' GEMV.
    single = n if b == 1 else int(n % b == 1)
    chunks = (n+b-1)//b
    for phase, singles, calls in [("prefill_calls", single, chunks),
                                  ("decode_calls", stats["processed_tokens"]-n, stats["processed_tokens"]-n)]:
        counts = stats[phase]
        expected = [0, 0]
        if use_asm:
            expected[int(case["format"] == "q5")] = 456064 * singles
        if counts[:2] != expected or bool(counts[2]) != (calls > (singles if use_asm else 0)):
            raise ValueError((phase, counts, expected))


def test(case, opts):
    args = [opts.binary, "--model", getattr(opts, case["format"]), *COMMON, "--prompt", case["prompt"],
            "--threads", str(case["threads"]), "--batch", str(case["batch"])]
    if case["kv_f16"]:
        args.append("--kv-f16")
    outputs = []
    with tempfile.TemporaryDirectory() as folder:
        for mode in ("base", "asm"):
            path = Path(folder) / mode
            flags = [case["flag"]] if mode == "asm" else []
            p = subprocess.run([*args, "--trace", path, *flags], capture_output=True,
                               env=dict(os.environ, SMOLMOE_KV_CACHE="0"), timeout=90)
            if p.returncode:
                raise RuntimeError(p.stderr.decode(errors="replace")[-500:])
            s = json.loads(p.stderr.splitlines()[-1])
            if s["threads"] != case["threads"] or s["batch"] != case["batch"] or s["backend"] != "avx2":
                raise ValueError("unexpected backend or dimensions")
            selection = "Q8 + Q5x2" if case["flag"] == "--asm-dot2" else "Q8 + Q5"
            if s.get("asm_dot") != (selection if flags else None):
                raise ValueError("unexpected selector")
            data = path.read_bytes()
            n = s["processed_tokens"]
            case[mode] = dict(positions=n, prompt_tokens=s["prompt_tokens"], generated=s["generated_tokens"],
                              trace=hashlib.sha256(data).hexdigest(), output=hashlib.sha256(p.stdout).hexdigest(),
                              prefill=s["prefill_calls"], decode=s["decode_calls"])
            if n <= s["prompt_tokens"] or data.count(b"\n") != n or data.count(b" ") != n * VOCAB:
                raise ValueError("incomplete trace or no decode")
            check_counters(s, case, bool(flags))
            outputs.append((data, p.stdout))
    if outputs[0] != outputs[1]:
        for pos, (a, b) in enumerate(zip(outputs[0][0].splitlines(), outputs[1][0].splitlines())):
            if a != b:
                for i, (u, v) in enumerate(zip(a.split(), b.split())):
                    if u != v:
                        raise ValueError(("position", pos, "logit", i - 1, u, v))
        raise ValueError("output or trace length mismatch")


def main():
    parser = argparse.ArgumentParser()
    for name in ("binary", "q8", "q5", "out"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--jobs", type=int, default=2)
    opts = parser.parse_args()
    rows = list(cases())
    if len({tuple(v for k, v in c.items() if k != "id") for c in rows}) != 500:
        raise ValueError("duplicate cases")
    meta = dict(utc=datetime.now(timezone.utc).isoformat(), os=platform.release(), args=COMMON,
                jobs=opts.jobs, prefix_cache=False, cpu_affinity=sorted(os.sched_getaffinity(0)),
                sha256={k: sha(getattr(opts, k)) for k in ("binary", "q8", "q5")},
                counters=["Q8 ASM rows", "Q5 ASM rows", "GEMM calls"], vocab=VOCAB)
    start = time.monotonic()

    def run(case):
        try:
            test(case, opts)
        except Exception as exc:
            case["error"] = repr(exc)
        print(case["id"], case.get("error", "OK"), flush=True)

    with ThreadPoolExecutor(max_workers=opts.jobs) as pool:
        list(pool.map(run, rows))
    passed = [c for c in rows if "error" not in c]
    positions = sum(c["base"]["positions"] for c in passed)
    summary = dict(tests=len(rows), passed=len(passed), failed=len(rows)-len(passed),
                   positions_matched=positions, logits_matched=positions * VOCAB,
                   elapsed_seconds=round(time.monotonic()-start, 2))
    opts.out.write_text(json.dumps(dict(meta=meta, summary=summary, cases=rows), ensure_ascii=False,
                                   separators=(",", ":")).replace('},{"id":', '},\n{"id":') + "\n")
    print(summary)
    if summary["failed"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
