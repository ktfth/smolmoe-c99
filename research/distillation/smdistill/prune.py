"""D5: structured pruning of the SwiGLU width. Recovery is a normal D2 run with the intact model as teacher."""
from __future__ import annotations

from collections.abc import Sequence
from pathlib import Path

import torch
from transformers import Qwen2ForCausalLM

from .data import ChatEncoder, Example, build_examples, load_manifest
from .export import export_model
from .models import audit, load_model
from .util import check_output_path, source_hashes


@torch.no_grad()
def channel_importance(model: Qwen2ForCausalLM, examples: Sequence[Example]) -> list[torch.Tensor]:
    """Per layer: mean |activation| entering down_proj over an example's tokens, then L2 across examples.

    The absolute value is a choice made here, so positive and negative activations do not cancel out.
    """
    if not examples:
        raise ValueError("calibration needs at least one example")
    layers = model.model.layers
    squares = [torch.zeros(model.config.intermediate_size, dtype=torch.float64) for _ in layers]

    def hook(index: int):
        def record(_module: torch.nn.Module, inputs: tuple[torch.Tensor, ...]) -> None:
            mean = inputs[0][0].float().abs().mean(0).cpu().double()
            squares[index].add_(mean.square())
        return record

    handles = [layer.mlp.down_proj.register_forward_pre_hook(hook(i)) for i, layer in enumerate(layers)]
    was_training = model.training
    model.eval()
    try:
        for e in examples:  # one at a time: no padding to exclude
            ids = torch.tensor([[*e.prompt, *e.response]], device=model.lm_head.weight.device)
            model.model(input_ids=ids, use_cache=False)
    finally:
        for h in handles:
            h.remove()
        model.train(was_training)
    result = [s.sqrt() for s in squares]
    if not all(torch.isfinite(r).all() for r in result):
        raise FloatingPointError("non-finite activations")
    return result


@torch.no_grad()
def prune_mlp(model: Qwen2ForCausalLM, importance: Sequence[torch.Tensor], width: int) -> list[list[int]]:
    """Keep the same channels in gate, up and down of each layer; every layer gets the same width."""
    old = model.config.intermediate_size
    if not 0 < width < old:
        raise ValueError(f"width must be between 1 and {old - 1}")
    if len(importance) != len(model.model.layers) or any(s.shape != (old,) for s in importance):
        raise ValueError("importance does not match the model")
    kept = []
    for layer, score in zip(model.model.layers, importance):
        keep = score.argsort(descending=True, stable=True)[:width].sort().values
        mlp = layer.mlp
        for name, dim in (("gate_proj", 0), ("up_proj", 0), ("down_proj", 1)):
            old_linear = getattr(mlp, name)
            if old_linear.bias is not None:
                raise ValueError(f"{name} has an unexpected bias")
            weight = old_linear.weight.index_select(dim, keep.to(old_linear.weight.device)).clone()
            new = torch.nn.Linear(weight.shape[1], weight.shape[0], bias=False, device="meta")
            new.weight = torch.nn.Parameter(weight, requires_grad=old_linear.weight.requires_grad)
            setattr(mlp, name, new)
        mlp.intermediate_size = width
        kept.append(keep.tolist())
    model.config.intermediate_size = width
    return kept


def prune_run(student: Path, manifest: Path, output: Path, width: int, *, max_prompt: int, max_response: int,
              multiple_of: int = 32) -> Path:
    if width % multiple_of:
        raise ValueError(f"width must be a multiple of {multiple_of}")
    student = student.resolve()
    if check_output_path(output).exists():
        raise FileExistsError(output)
    audit(student, None, max_prompt + max_response)
    rows, data_sha256 = load_manifest(manifest, "calibration")
    examples, _ = build_examples(rows, ChatEncoder(student / "tokenizer.json"), max_prompt=max_prompt,
                                 max_response=max_response, max_total=max_prompt + max_response)
    model = load_model(student, torch.float32)
    old = model.config.intermediate_size
    kept = prune_mlp(model, channel_importance(model, examples), width)
    return export_model(model, student, output, {
        "kind": "mlp-pruning", "arm": "D5", "from_width": old, "to_width": width, "files": source_hashes(student),
        "importance": "mean |down_proj input| per example, L2 across examples", "calibration_sha256": data_sha256,
        "calibration_examples": len(examples), "kept_channels": kept})
