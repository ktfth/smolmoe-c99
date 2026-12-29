"""BF16 export: one model.safetensors with a tied head, config, the original tokenizer and a manifest."""
from __future__ import annotations

import json
import os
import shutil
import tempfile
from pathlib import Path

import torch
from safetensors import safe_open
from safetensors.torch import save_file
from transformers import Qwen2ForCausalLM

from .checkpoint import load_checkpoint
from .data import EOS, IM_START, PAD, ChatEncoder
from .models import EMBED, HEAD, audit, load_model
from .util import (check_output_path, code_sha256, read_json, sha256_file, source_hashes, versions,
                   write_json_atomic)

COPIED = ("tokenizer.json", "tokenizer_config.json", "generation_config.json", "LICENSE")


def bf16_tensors(model: Qwen2ForCausalLM) -> dict[str, torch.Tensor]:
    state = model.state_dict()
    head = state.pop(HEAD, None)
    if not model.config.tie_word_embeddings or (head is not None and not torch.equal(head, state[EMBED])):
        raise ValueError("export needs a head tied to the embeddings")
    out = {}
    for name, tensor in state.items():
        value = tensor.detach().to("cpu", torch.bfloat16).contiguous().clone()
        if not torch.isfinite(value).all():
            raise ValueError(f"{name} is not finite in BF16")
        out[name] = value
    return out


def export_model(model: Qwen2ForCausalLM, source: Path, output: Path, parent: dict) -> Path:
    """Write next to `output`, validate what was written, then rename. Never overwrites."""
    output = check_output_path(output)
    if output.exists():
        raise FileExistsError(output)
    tensors = bf16_tensors(model)
    output.parent.mkdir(parents=True, exist_ok=True)
    # Exclusive to this call. What is renamed is a directory inside it, which has the usual permissions.
    own = Path(tempfile.mkdtemp(prefix=f".tmp-{output.name}-", dir=output.parent))
    try:
        tmp = own / output.name
        tmp.mkdir()
        save_file(tensors, str(tmp / "model.safetensors"), metadata={"format": "pt"})
        config = read_json(source / "config.json")
        config.update(torch_dtype="bfloat16", tie_word_embeddings=True,
                      intermediate_size=model.config.intermediate_size)
        write_json_atomic(tmp / "config.json", config)
        for name in COPIED:
            if (source / name).is_file():
                shutil.copyfile(source / name, tmp / name)

        with safe_open(str(tmp / "model.safetensors"), framework="pt") as f:
            if set(f.keys()) != set(tensors):
                raise ValueError("exported tensor names differ")
            for name, expected in tensors.items():
                written = f.get_tensor(name)
                if written.dtype != torch.bfloat16 or not torch.equal(written, expected):
                    raise ValueError(f"exported {name} differs")
        _, report = audit(tmp, None, 1)
        reloaded = load_model(tmp, torch.bfloat16)  # config and shapes agree
        if {n: t.shape for n, t in bf16_tensors(reloaded).items()} != {n: t.shape for n, t in tensors.items()}:
            raise ValueError("exported shapes disagree with config.json")
        encoder = ChatEncoder(tmp / "tokenizer.json")
        write_json_atomic(tmp / "export-manifest.json", {
            "schema": 1, "dtype": "BF16", "tied_lm_head": True, "parent": parent,
            "source_files": source_hashes(source),
            "template": {"format": "chatml", "eos": EOS, "special_ids": {
                EOS: encoder.eos, IM_START: encoder.im_start, PAD: encoder.pad}},
            "audit": report, "tensors": {n: list(t.shape) for n, t in sorted(tensors.items())},
            "output_files": {p.name: sha256_file(p) for p in sorted(tmp.iterdir())},
            "code_sha256": code_sha256(), "versions": versions(),
        })
        if output.exists():  # rename would silently replace an empty directory
            raise FileExistsError(output)
        os.rename(tmp, output)
    finally:
        shutil.rmtree(own)
    return output


def export_run(run: Path, output: Path, step: int | None = None) -> Path:
    """Export the student of a training checkpoint."""
    state, meta = load_checkpoint(run, step)
    identity = meta["identity"]
    source = Path(identity["config"]["student"])
    if source_hashes(source) != identity["student_files"]:
        raise ValueError(f"{source}: the student source changed since training")
    model = load_model(source, torch.float32)
    model.load_state_dict(state["student"], strict=True)
    return export_model(model, source, output, {
        "kind": "checkpoint", "arm": identity["config"]["arm"], "step": meta["step"],
        "state_sha256": meta["state_sha256"], "identity": json.loads(json.dumps(identity))})
