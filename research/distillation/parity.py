#!/usr/bin/env python3
"""Numerical audit of a Qwen2 -> smolmoe Q8 export (docs/DISTILLATION.md, "Exportação").

Runs the C CLI on fixed prompts and replays the same token ids, prefill and
cached decode, through four Hugging Face float32 eager references:

  intact        the checkpoint as published
  q8_weights    every Linear/embedding weight quantized here to Q8 and dequantized
  emulated_f32  q8_weights plus Q8 activations at the input of every Linear, F.linear
  emulated      the same Q8 weights and activations, multiplied in the runtime's
                order: exact integer sums of 4 products, 8 float32 lanes

The two emulations are the same function in exact arithmetic. They differ only by
float32 rounding inside Linear, but an activation that lands next to a rounding tie
turns one ulp into a whole Q8 level, which then spreads through later layers and
the KV cache. "linear_arithmetic" measures that effect without the C runtime. Norms,
RoPE, softmax and SiLU stay Hugging Face's, so ties can still break differently from
C; "rounding_margins" locates the closest tie at each position.

Everything stays local and in memory; the checkpoint files are only read.
Exit status: 0 all gates pass, 1 a gate fails, 2 the audit could not run.

  python research/distillation/parity.py --source HF_DIR --model OUT/model.smoe \\
      --output report.json [--synthetic]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

os.environ["HF_HUB_OFFLINE"] = "1"
os.environ["TRANSFORMERS_OFFLINE"] = "1"

import numpy as np
import torch
import transformers
from tokenizers import Tokenizer
from transformers import PreTrainedTokenizerFast, Qwen2ForCausalLM

ROOT = Path(__file__).resolve().parents[2]
BLOCK = 32
LANES = 8
ROW_CHUNK = 2048  # weight rows unpacked at a time; bounds memory, never changes a value
BOS, EOS = 256, 257  # runtime ids
CONTEXT = 2048
DECODE_STEPS = 2
SEED = 42

# Frozen in docs/DISTILLATION.md before the comparison; deliberately not options.
TOLERANCES = {
    "emulated_vs_c": {"max_abs_error": 0.05, "kl": 0.001, "argmax_margin": 0.1},
    "intact_vs_c": {"max_abs_error": None, "kl": 0.05, "argmax_margin": 0.5},
}
COMPARISONS = {
    "emulated_vs_c": ("emulated", "c"),
    "intact_vs_c": ("intact", "c"),
    "emulated_f32_vs_c": ("emulated_f32", "c"),
    "linear_arithmetic": ("emulated_f32", "emulated"),
    "q8_weights_vs_c": ("q8_weights", "c"),
    "weight_quantization": ("intact", "q8_weights"),
    "activation_quantization": ("q8_weights", "emulated"),
}


@dataclass(frozen=True)
class Case:
    name: str
    prompt: str
    system: str | None = None  # set: --chat


# Short enough for the 128 positions of the synthetic fixture at one token per
# byte. The chat cases pass 32 tokens there, so they cross a prefill batch.
CASES = (
    Case("raw_word", "Olá"),
    Case("raw_sentence", "O disco está cheio. O primeiro passo é"),
    Case("raw_nfc_command", "No cafe\u0301, rode `df -h /home` 2 vezes:\n"),
    Case("chat_linux", "Como vejo o espaço em disco no Linux?", "Responda em português do Brasil."),
    Case("chat_windows", "O Windows não inicia. O que verificar?", "Seja breve."),
)


class AuditError(Exception):
    """The audit could not run; distinct from a gate that ran and failed."""


@dataclass
class Trace:
    ids: list[int]  # runtime ids: prompt, then every sampled token
    prompt_len: int
    logits: np.ndarray  # [position, runtime id]
    backend: str


# ---- inputs ----------------------------------------------------------------


def read_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def sha256(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def run(command: list[str], what: str) -> None:
    result = subprocess.run(command, cwd=ROOT, stdin=subprocess.DEVNULL, capture_output=True)
    if result.returncode:
        tail = result.stderr.decode("utf-8", "replace").strip()[-2000:]
        raise AuditError(f"{what} exited with {result.returncode}: {tail}")


def load_map(args: argparse.Namespace, work: Path) -> tuple[np.ndarray, np.ndarray, bytes]:
    command = [args.bun, str(ROOT / "scripts" / "qwen-parity-map.ts"), str(args.source), str(work)]
    run(command + (["--synthetic"] if args.synthetic else []), "qwen-parity-map.ts")
    data = read_json(work / "map.json")
    to_hf = np.array(data["runtime_to_hf"], dtype=np.int64)
    if not np.array_equal(np.sort(to_hf), np.arange(data["vocab_size"])):
        raise AuditError("the runtime -> HF map is not a permutation of the vocabulary")
    return to_hf, np.array(data["special"], dtype=bool), (work / "tokenizer.qbp").read_bytes()


def load_tokenizer(source: Path) -> Tokenizer:
    """tokenizer.json, with the fields the minimal synthetic fixture omits filled in memory."""
    data = read_json(source / "tokenizer.json")
    data.setdefault("version", "1.0")
    for key in ("truncation", "padding", "post_processor", "decoder"):
        data.setdefault(key, None)
    for token in data["added_tokens"]:
        for key in ("single_word", "lstrip", "rstrip", "normalized", "special"):
            token.setdefault(key, False)
    return Tokenizer.from_str(json.dumps(data))


def tokenizer_metadata(source: Path) -> tuple[dict | None, str | None]:
    path = source / "tokenizer_config.json"
    config = read_json(path) if path.exists() else None
    template = source / "chat_template.jinja"
    if template.exists():
        return config, template.read_text(encoding="utf-8")
    return config, (config or {}).get("chat_template")


def token_text(value: object) -> object:
    return value.get("content") if isinstance(value, dict) else value


def chatml(case: Case) -> str:
    """The single-turn conversation --chat supports."""
    return (
        f"<|im_start|>system\n{case.system}<|im_end|>\n"
        f"<|im_start|>user\n{case.prompt}<|im_end|>\n<|im_start|>assistant\n"
    )


def tokenizer_checks(args: argparse.Namespace, tokenizer: Tokenizer, to_hf: np.ndarray, expected_qbp: bytes) -> dict:
    checks = {
        "tokenizer_qbp_bytes": args.tokenizer.read_bytes() == expected_qbp,
        "bos_id": tokenizer.token_to_id("<|endoftext|>") == to_hf[BOS],
        "eos_id": tokenizer.token_to_id("<|im_end|>") == to_hf[EOS],
    }
    config, template = tokenizer_metadata(args.source)
    if args.synthetic and config is None and template is None:
        return checks  # the fixture has no template metadata: ChatML itself is the contract
    checks["configured_eos"] = token_text((config or {}).get("eos_token")) == "<|im_end|>"
    checks["configured_padding"] = token_text((config or {}).get("pad_token")) == "<|endoftext|>"
    checks["chat_template_present"] = bool(template)
    if template:
        renderer = PreTrainedTokenizerFast(tokenizer_object=tokenizer)
        for case in CASES:
            if case.system is None:
                continue
            messages = [{"role": "system", "content": case.system}, {"role": "user", "content": case.prompt}]
            rendered = renderer.apply_chat_template(
                messages, chat_template=template, tokenize=False, add_generation_prompt=True
            )
            checks[f"chat_template:{case.name}"] = rendered == chatml(case)
    return checks


# ---- C runtime -------------------------------------------------------------


def read_trace(path: Path, vocab: int) -> np.ndarray:
    rows = []
    with path.open(encoding="ascii") as f:
        for position, line in enumerate(f):
            head, *values = line.split()
            if int(head) != position or len(values) != vocab:
                raise AuditError(f"malformed trace row {position}")
            rows.append(np.fromiter(map(float.fromhex, values), np.float32, vocab))
    if not rows:
        raise AuditError("empty trace")
    return np.stack(rows)


def run_c(args: argparse.Namespace, case: Case, context: int, vocab: int, work: Path) -> Trace:
    prompt, trace, ids_path, stats_path = (work / f"{case.name}.{x}" for x in ("prompt", "trace", "ids", "stats"))
    prompt.write_bytes(case.prompt.encode("utf-8"))
    # The last sampled token is never fed back, so N decode forwards need N + 1 tokens.
    command = [
        str(args.binary), "--model", str(args.model), "--config", str(args.config), "--tokenizer", str(args.tokenizer),
        "--prompt-file", str(prompt), "--tokens", str(DECODE_STEPS + 1), "--context", str(context),
        "--temperature", "0", "--seed", str(SEED), "--threads", "1",
        "--trace", str(trace), "--token-ids", str(ids_path), "--stats", str(stats_path),
    ]  # fmt: skip
    if case.system is not None:
        command += ["--chat", "--system", case.system, "--no-book", "--no-tools"]
    if args.scalar:
        command.append("--scalar")
    run(command, f"smolmoe ({case.name})")
    stats = read_json(stats_path)
    ids = [int(x) for x in ids_path.read_text(encoding="ascii").split()]
    logits = read_trace(trace, vocab)
    trace.unlink()  # megabytes per position with the real vocabulary
    if len(logits) != stats["processed_tokens"] or len(ids) != len(logits) + 1:
        raise AuditError(f"{case.name}: trace, token ids and stats disagree on the number of positions")
    return Trace(ids, stats["prompt_tokens"], logits, stats["backend"])


def greedy_ok(trace: Trace, special: np.ndarray) -> bool:
    """Each sampled id is the argmax of the traced row, with control tokens other than EOS banned."""
    banned = special.copy()
    banned[EOS] = False
    rows = np.where(banned, -np.inf, trace.logits[trace.prompt_len - 1 :])
    return rows.argmax(-1).tolist() == trace.ids[trace.prompt_len :]


# ---- Hugging Face references -----------------------------------------------


def load_model(source: Path) -> Qwen2ForCausalLM:
    model, info = Qwen2ForCausalLM.from_pretrained(
        source, torch_dtype=torch.float32, attn_implementation="eager", local_files_only=True,
        use_safetensors=True, output_loading_info=True,
    )  # fmt: skip
    problems = {k: sorted(map(str, v)) for k, v in info.items() if v}
    if problems.get("missing_keys") == ["lm_head.weight"]:  # tied
        del problems["missing_keys"]
    if problems:
        raise AuditError(f"checkpoint does not match Qwen2ForCausalLM: {problems}")
    if model.lm_head.weight is not model.model.embed_tokens.weight:
        raise AuditError("the output head is not tied to the embeddings")
    return model.eval()


def blocks_of(x: torch.Tensor) -> torch.Tensor:
    return torch.nn.functional.pad(x, (0, -x.shape[-1] % BLOCK)).unflatten(-1, (-1, BLOCK))


@dataclass
class Q8:
    """Blocks of 32: float32 scale [..., block] and int8 values [..., block, 32], zero-padded."""

    scale: torch.Tensor
    q: torch.Tensor
    width: int

    def dequantize(self) -> torch.Tensor:
        return (self.scale.unsqueeze(-1) * self.q.float()).flatten(-2)[..., : self.width]


def q8_weight(x: torch.Tensor) -> Q8:
    """quantizeQ8Row (scripts/smoe/quant.ts): f32 scale, f64 quotient, ties to even."""
    blocks = blocks_of(x)
    scale = blocks.abs().amax(-1, keepdim=True) / 127
    q = torch.where(scale > 0, torch.round(blocks.double() / scale.double()), 0.0).clamp(-127, 127)
    return Q8(scale.squeeze(-1), q.to(torch.int8), x.shape[-1])


def q8_activation(x: torch.Tensor) -> tuple[Q8, torch.Tensor]:
    """quantize_q8_scalar (src/kernels.c): f32 product with the inverse scale, ties to even.

    Also returns, per row, the distance in Q8 levels from the closest value to its rounding tie.
    """
    blocks = blocks_of(x)
    scale = blocks.abs().amax(-1, keepdim=True) / 127
    inverse = torch.where(scale >= torch.finfo(torch.float32).tiny, 1 / scale, 0.0)
    levels = blocks * inverse
    margin = (levels - levels.floor() - 0.5).abs().flatten(-2).amin(-1)
    q = torch.round(levels).clamp(-127, 127).to(torch.int8)
    return Q8(scale.squeeze(-1), q, x.shape[-1]), margin


def q8_matmul(w: Q8, x: Q8) -> torch.Tensor:
    """[token, row] products with the arithmetic of dot_q8_scalar (src/kernels.c), written independently.

    Lane l of a block is the integer sum of products 4l..4l+3. Its magnitude is at most
    4 * 127^2 < 2^24, so the float32 matmul over those 4 elements is exact in any order,
    with or without FMA. Only the scale product, the lane product and the lane addition
    round: they are separate operations, one block at a time, as in C.
    """
    rows, blocks = w.scale.shape
    tokens = x.scale.shape[0]
    xq = x.q.unflatten(-1, (LANES, 4)).permute(1, 2, 3, 0).contiguous().float()  # [block, lane, 4, token]
    out = torch.empty(tokens, rows)
    for start in range(0, rows, ROW_CHUNK):
        chunk = slice(start, min(start + ROW_CHUNK, rows))
        wq = w.q[chunk].unflatten(-1, (LANES, 4)).permute(1, 2, 0, 3).contiguous().float()  # [block, lane, row, 4]
        acc = torch.zeros(LANES, wq.shape[2], tokens)
        for b in range(blocks):
            sums = torch.matmul(wq[b], xq[b])
            sums.mul_(w.scale[chunk, b].unsqueeze(1) * x.scale[:, b])
            acc.add_(sums)
        half = acc[:4] + acc[4:]  # reduce8
        out[:, chunk] = ((half[0] + half[2]) + (half[1] + half[3])).T
    return out


class QuantError:
    """Running error of one tensor or of one module's input."""

    def __init__(self) -> None:
        self.max_abs = self.error_sq = self.value_sq = 0.0

    def add(self, x: torch.Tensor, quantized: torch.Tensor) -> None:
        error = quantized - x
        self.max_abs = max(self.max_abs, error.abs().max().item())
        self.error_sq += error.double().square().sum().item()
        self.value_sq += x.double().square().sum().item()

    def json(self) -> dict:
        relative = (self.error_sq / self.value_sq) ** 0.5 if self.value_sq else 0.0
        return {"max_abs_error": self.max_abs, "relative_rms_error": relative}


@torch.no_grad()
def quantize_weights(model: Qwen2ForCausalLM) -> tuple[dict[str, QuantError], dict[str, Q8]]:
    """Dequantizes every weight in place; returns the errors and the original Q8 blocks of each Linear."""
    errors: dict[str, QuantError] = {}
    packed: dict[int, Q8] = {}  # by parameter: the tied head is the embedding
    linear: dict[str, Q8] = {}
    for name, module in model.named_modules():
        if not isinstance(module, (torch.nn.Linear, torch.nn.Embedding)):
            continue
        weight = module.weight
        if id(weight) not in packed:
            rows, width = weight.shape
            blocks = -(-width // BLOCK)
            whole = Q8(torch.empty(rows, blocks), torch.empty(rows, blocks, BLOCK, dtype=torch.int8), width)
            errors[name] = QuantError()
            for start in range(0, rows, ROW_CHUNK):  # bounds the float64 temporaries
                source = weight[start : start + ROW_CHUNK]
                part = q8_weight(source)
                whole.scale[start : start + ROW_CHUNK] = part.scale
                whole.q[start : start + ROW_CHUNK] = part.q
                quantized = part.dequantize()
                errors[name].add(source, quantized)
                source.copy_(quantized)
            packed[id(weight)] = whole
        if isinstance(module, torch.nn.Linear):
            linear[name] = packed[id(weight)]
    return errors, linear


class EmulatedLinear:
    """Replaces the forward of one Linear: Q8 input, then F.linear or, after use_integer(), q8_matmul."""

    def __init__(self, name: str, module: torch.nn.Linear, weight: Q8) -> None:
        self.name, self.module, self.weight = name, module, weight
        self.integer = False
        self.error = QuantError()
        self.margins: list[torch.Tensor] = []
        module.forward = self.forward

    def use_integer(self, keep_float: bool) -> None:
        self.integer = True
        if not keep_float:
            self.module.weight = None  # q8_matmul only reads the int8 blocks

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        quantized, margin = q8_activation(x)
        if not self.integer:
            return torch.nn.functional.linear(quantized.dequantize(), self.module.weight, self.module.bias)
        self.error.add(x, quantized.dequantize())
        self.margins.append(margin.flatten())
        rows = Q8(quantized.scale.flatten(0, -2), quantized.q.flatten(0, -3), quantized.width)
        out = q8_matmul(self.weight, rows).unflatten(0, x.shape[:-1])
        return out if self.module.bias is None else out + self.module.bias


def take_margins(layers: list[EmulatedLinear]) -> list[dict]:
    """The closest rounding tie at each position of the last replay, over every Linear input."""
    closest = torch.stack([torch.cat(layer.margins) for layer in layers]).min(0)
    for layer in layers:
        layer.margins.clear()
    return [
        {"position": i, "levels_to_tie": distance, "module": layers[index].name}
        for i, (distance, index) in enumerate(zip(closest.values.tolist(), closest.indices.tolist()))
    ]


@torch.no_grad()
def replay(model: Qwen2ForCausalLM, ids: list[int], prompt_len: int) -> np.ndarray:
    """Logits of a forced sequence, split like the runtime: one prefill, then cached single tokens."""
    out = model(input_ids=torch.tensor([ids[:prompt_len]]), use_cache=True)
    rows = [out.logits[0]]
    for token in ids[prompt_len:]:
        out = model(input_ids=torch.tensor([[token]]), past_key_values=out.past_key_values, use_cache=True)
        rows.append(out.logits[0])
    return torch.cat(rows).numpy()


# ---- metrics ---------------------------------------------------------------


def log_softmax(x: np.ndarray) -> np.ndarray:
    x = x - x.max(-1, keepdims=True)
    return x - np.log(np.exp(x).sum(-1, keepdims=True))


def compare(reference: np.ndarray, candidate: np.ndarray, ids: list[int], prompt_len: int, limits: dict | None) -> list:
    """KL(reference || candidate) in nats and logit errors, one record per position."""
    ref, cand = reference.astype(np.float64), candidate.astype(np.float64)
    if ref.shape != cand.shape or not (np.isfinite(ref).all() and np.isfinite(cand).all()):
        raise AuditError("logits differ in shape or are not finite")
    log_ref, log_cand = log_softmax(ref), log_softmax(cand)
    kl = np.maximum((np.exp(log_ref) * (log_ref - log_cand)).sum(-1), 0)
    error = np.abs(ref - cand).max(-1)
    top = np.partition(ref, -2, axis=-1)[:, -2:]
    margin = top[:, 1] - top[:, 0]
    ref_best, cand_best = ref.argmax(-1), cand.argmax(-1)
    records = []
    for i in range(len(ref)):
        failed = []
        if limits:
            if limits["max_abs_error"] is not None and error[i] > limits["max_abs_error"]:
                failed.append("max_abs_error")
            if kl[i] > limits["kl"]:
                failed.append("kl")
            if margin[i] > limits["argmax_margin"] and ref_best[i] != cand_best[i]:
                failed.append("argmax")
        records.append({
            "position": i, "phase": "prefill" if i < prompt_len else "decode", "input_id": ids[i],
            "kl": float(kl[i]), "max_abs_error": float(error[i]), "reference_margin": float(margin[i]),
            "reference_argmax": int(ref_best[i]), "candidate_argmax": int(cand_best[i]), "failed": failed,
        })  # fmt: skip
    return records


def summarize(records: list[dict], limits: dict | None) -> dict:
    agree = sum(r["reference_argmax"] == r["candidate_argmax"] for r in records)
    summary = {
        "positions": len(records),
        "max_kl": max(r["kl"] for r in records),
        "mean_kl": sum(r["kl"] for r in records) / len(records),
        "max_abs_error": max(r["max_abs_error"] for r in records),
        "min_reference_margin": min(r["reference_margin"] for r in records),
        "argmax_agreement": agree / len(records),
    }
    if limits:
        summary["tolerances"] = limits
        summary["failed_positions"] = sum(bool(r["failed"]) for r in records)
        summary["passed"] = not summary["failed_positions"]
    return summary


# ---- audit -----------------------------------------------------------------


def audit(args: argparse.Namespace, work: Path) -> dict:
    source_config = read_json(args.source / "config.json")
    context = min(CONTEXT, source_config["max_position_embeddings"])
    to_hf, special, expected_qbp = load_map(args, work)
    vocab = len(to_hf)
    tokenizer = load_tokenizer(args.source)
    checks = tokenizer_checks(args, tokenizer, to_hf, expected_qbp)

    traces: dict[str, Trace] = {}
    hf_ids: dict[str, list[int]] = {}
    logits: dict[str, dict[str, np.ndarray]] = {"c": {}}
    for case in CASES:
        print(f"C runtime: {case.name}", file=sys.stderr)
        trace = traces[case.name] = run_c(args, case, context, vocab, work)
        ids = hf_ids[case.name] = to_hf[trace.ids].tolist()
        text = case.prompt if case.system is None else chatml(case)
        checks[f"token_ids:{case.name}"] = (
            tokenizer.encode(text, add_special_tokens=False).ids == ids[: trace.prompt_len]
        )
        checks[f"greedy:{case.name}"] = greedy_ok(trace, special)
        remapped = np.empty_like(trace.logits)
        remapped[:, to_hf] = trace.logits
        logits["c"][case.name] = remapped
    # EOS may legitimately end one case early, but each mode needs a complete decode somewhere.
    for mode, chat in (("raw", False), ("chat", True)):
        checks[f"decode_coverage:{mode}"] = any(
            len(traces[c.name].logits) - traces[c.name].prompt_len == DECODE_STEPS
            for c in CASES
            if (c.system is not None) == chat
        )

    margins: dict[str, list[dict]] = {}

    def reference(name: str, model: Qwen2ForCausalLM, layers: list[EmulatedLinear] | None = None) -> None:
        logits[name] = {}
        for c, ids in hf_ids.items():
            print(f"reference: {name}: {c}", file=sys.stderr)
            # The last sampled id has no logits on the C side.
            logits[name][c] = replay(model, ids[:-1], traces[c].prompt_len)
            if layers:
                margins[c] = take_margins(layers)

    # One model, degraded step by step: three float32 copies of the 1.5B would not fit in 16 GiB.
    # The Q8 blocks add about 9/32 of its float32 size; the last step drops the float32 Linears.
    model = load_model(args.source)
    reference("intact", model)
    weight_errors, packed = quantize_weights(model)
    reference("q8_weights", model)
    layers = [EmulatedLinear(name, model.get_submodule(name), weight) for name, weight in packed.items()]
    reference("emulated_f32", model)
    for layer in layers:
        layer.use_integer(keep_float=layer.module is model.lm_head)  # shared with the embedding lookup
    reference("emulated", model, layers)

    cases: dict[str, dict] = {}
    for case in CASES:
        trace, ids = traces[case.name], hf_ids[case.name]
        cases[case.name] = {
            "mode": "raw" if case.system is None else "chat",
            "prompt": case.prompt,
            "system": case.system,
            "prompt_tokens": trace.prompt_len,
            "decode_steps": len(trace.logits) - trace.prompt_len,
            "hf_ids": ids,
            "rounding_margins": margins[case.name],
            "comparisons": {
                name: compare(logits[a][case.name], logits[b][case.name], ids, trace.prompt_len, TOLERANCES.get(name))
                for name, (a, b) in COMPARISONS.items()
            },
        }
    summaries = {
        name: summarize([r for c in cases.values() for r in c["comparisons"][name]], TOLERANCES.get(name))
        for name in COMPARISONS
    }
    checks = {name: bool(ok) for name, ok in checks.items()}
    return {
        "passed": all(checks.values()) and all(summaries[name]["passed"] for name in TOLERANCES),
        "synthetic": args.synthetic,
        "backend": sorted({t.backend for t in traces.values()}),
        "context": context,
        "threads": 1,
        "versions": {"torch": torch.__version__, "transformers": transformers.__version__},
        "sha256": {str(p): sha256(p) for p in inputs(args)},
        "checks": checks,
        "comparisons": summaries,
        "weight_errors": {name: e.json() for name, e in weight_errors.items()},
        "activation_errors": {layer.name: layer.error.json() for layer in layers},
        "cases": cases,
    }


def inputs(args: argparse.Namespace) -> list[Path]:
    source = [args.source / name for name in ("config.json", "tokenizer.json", "model.safetensors")]
    return [args.binary, args.model, args.config, args.tokenizer, *source]


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Numerical parity audit of a Qwen2 Q8 export.")
    p.add_argument("--source", type=Path, required=True, help="local HF directory: config, tokenizer, model.safetensors")
    p.add_argument("--model", type=Path, required=True, help="converted Q8 model.smoe")
    p.add_argument("--config", type=Path, help="default: config.ini beside the model")
    p.add_argument("--tokenizer", type=Path, help="default: tokenizer.qbp beside the model")
    p.add_argument("--binary", type=Path, default=ROOT / "build" / "smolmoe")
    p.add_argument("--bun", default="bun", help="bun executable")
    p.add_argument("--output", type=Path, required=True, help="JSON report")
    p.add_argument("--scalar", action="store_true", help="run the C scalar backend")
    p.add_argument("--synthetic", action="store_true",
                   help="test fixture: no official special-token ids, optional template metadata")  # fmt: skip
    args = p.parse_args()
    args.config = args.config or args.model.parent / "config.ini"
    args.tokenizer = args.tokenizer or args.model.parent / "tokenizer.qbp"
    for name in ("source", "model", "config", "tokenizer", "binary", "output"):
        setattr(args, name, getattr(args, name).resolve())
    missing = [str(path) for path in inputs(args) if not path.is_file()]
    if missing:
        p.error(f"missing input: {', '.join(missing)}")
    if args.output in inputs(args):
        p.error("--output would overwrite an input")
    return args


def main() -> int:
    args = parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="qwen-parity-") as work:
            report = audit(args, Path(work))
        status = 0 if report["passed"] else 1
    except Exception as e:  # any failure must leave a closed gate in the report
        report, status = {"passed": False, "error": f"{type(e).__name__}: {e}"}, 2
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    if status == 2:
        print(f"error: {report['error']}", file=sys.stderr)
        return status
    failed = [name for name, ok in report["checks"].items() if not ok]
    failed += [name for name in TOLERANCES if not report["comparisons"][name]["passed"]]
    print(json.dumps({"passed": report["passed"], "failed": failed, "comparisons": report["comparisons"]}, indent=2))
    return status


if __name__ == "__main__":
    sys.exit(main())
