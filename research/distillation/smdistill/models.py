"""Offline loading, the tokenizer/config audit and the common output support."""
from __future__ import annotations

from dataclasses import dataclass
from functools import cached_property
from pathlib import Path

import torch
from safetensors import safe_open
from transformers import Qwen2ForCausalLM

from .data import EOS, IM_START, PAD
from .util import canonical_json, read_json, sha256_file, sha256_text

EMBED, HEAD = "model.embed_tokens.weight", "lm_head.weight"
DTYPES = {"float32": torch.float32, "bfloat16": torch.bfloat16}


@dataclass(frozen=True)
class Support:
    """Ascending token ids a response may contain. They restrict output logits only, never the inputs."""
    ids: tuple[int, ...]

    @cached_property
    def contiguous(self) -> bool:
        return self.ids == tuple(range(len(self.ids)))

    @cached_property
    def _tensors(self) -> dict[str, torch.Tensor]:
        return {}

    def tensor(self, device: torch.device | str = "cpu") -> torch.Tensor:
        """The ids on a device. Built once and shared, so callers must not write to it."""
        key = str(device)
        if key not in self._tensors:
            self._tensors[key] = torch.tensor(self.ids, dtype=torch.long, device=device)
        return self._tensors[key]

    def restrict(self, logits: torch.Tensor) -> torch.Tensor:
        if self.contiguous:
            return logits[..., :len(self.ids)]
        return logits.index_select(-1, self.tensor(logits.device))

    def local(self, targets: torch.Tensor) -> torch.Tensor:
        """Token ids -> indices inside the support."""
        ids, wanted = self.tensor(), targets.cpu()
        index = torch.searchsorted(ids, wanted).clamp(max=len(self.ids) - 1)
        if not torch.equal(ids[index], wanted):
            raise ValueError("a target token is outside the common support")
        return index.to(targets.device)

    def sha256(self) -> str:
        return sha256_text(canonical_json(self.ids))


def _tokenizer_semantics(path: Path) -> dict:
    """Everything that affects encoding or decoding; padding/truncation are caller state."""
    raw = read_json(path)
    return {k: v for k, v in raw.items() if k not in ("padding", "truncation")}


def _token_ids(tokenizer: dict) -> dict[str, int]:
    vocab = dict(tokenizer["model"]["vocab"])
    for added in tokenizer.get("added_tokens", []):
        if vocab.get(added["content"], added["id"]) != added["id"]:
            raise ValueError(f"tokenizer.json: {added['content']} has two ids")
        vocab[added["content"]] = added["id"]
    if len(set(vocab.values())) != len(vocab):
        raise ValueError("tokenizer.json: two tokens share an id")
    return vocab


def output_support(tokenizer: dict) -> Support:
    """The base vocabulary plus EOS: what the C99 sampler allows by default. No other added token can be
    produced, and neither can the output rows without a token. (Chat tools, when on, may allow their markers.)"""
    vocab = _token_ids(tokenizer)
    added = {t["content"]: t["id"] for t in tokenizer.get("added_tokens", [])}
    missing = [t for t in (EOS, IM_START, PAD) if t not in added]
    if missing:
        raise ValueError(f"tokenizer.json: missing special tokens {missing}")
    return Support(tuple(sorted(set(vocab.values()) - set(added.values()) | {added[EOS]})))


def _find(directory: Path, name: str) -> torch.Tensor | None:
    for file in sorted(directory.glob("*.safetensors")):
        with safe_open(str(file), framework="pt") as f:
            if name in f.keys():
                return f.get_tensor(name)
    return None


def _audit_model(directory: Path, role: str) -> dict:
    config = read_json(directory / "config.json")
    if config.get("model_type") != "qwen2" or config.get("hidden_act") != "silu" or config.get("use_sliding_window") \
            or config.get("rope_scaling"):
        raise ValueError(f"{role} config.json: only full-attention Qwen2 SiLU without rope_scaling is supported")
    if config.get("attention_dropout", 0.0) != 0:
        raise ValueError(f"{role} config.json: attention_dropout must be 0")
    embed = _find(directory, EMBED)
    if embed is None:
        raise ValueError(f"{role}: {EMBED} not found in a safetensors file")
    if embed.shape[0] != config["vocab_size"]:
        raise ValueError(f"{role}: {embed.shape[0]} embedding rows, config says {config['vocab_size']}")
    head = _find(directory, HEAD)
    if config.get("tie_word_embeddings"):
        if head is not None and not torch.equal(head, embed):
            raise ValueError(f"{role}: tied config but {HEAD} differs from the embeddings")
    elif role == "student":
        raise ValueError("student config.json: tie_word_embeddings must be true")
    generation = directory / "generation_config.json"
    template = directory / "tokenizer_config.json"
    return {
        "output_rows": config["vocab_size"], "max_position_embeddings": config["max_position_embeddings"],
        "generation_eos": read_json(generation).get("eos_token_id") if generation.exists() else None,
        "chat_template": read_json(template).get("chat_template") if template.exists() else None,
        "tokenizer_sha256": sha256_file(directory / "tokenizer.json"),
    }


def audit(student: Path, teacher: Path | None, max_total_tokens: int) -> tuple[Support, dict]:
    """Prove the two models speak the same token ids, or raise. The report goes into run.json."""
    tokenizer = _tokenizer_semantics(student / "tokenizer.json")
    vocab = _token_ids(tokenizer)
    models = {"student": _audit_model(student, "student")}
    if teacher is not None:
        other = _tokenizer_semantics(teacher / "tokenizer.json")
        if canonical_json(other) != canonical_json(tokenizer):
            keys = sorted(k for k in set(other) | set(tokenizer) if other.get(k) != tokenizer.get(k))
            raise ValueError(f"student and teacher tokenizers differ in {keys}")
        models["teacher"] = _audit_model(teacher, "teacher")
    for role, info in models.items():
        if max(vocab.values()) >= info["output_rows"]:
            raise ValueError(f"{role}: the tokenizer has ids past its {info['output_rows']} output rows")
        if info["max_position_embeddings"] < max_total_tokens:
            raise ValueError(f"{role}: max_total_tokens exceeds max_position_embeddings")
    support = output_support(tokenizer)
    audited = sorted(vocab.values())
    templates = {info.pop("chat_template") for info in models.values()}
    report = {
        # Every id both models agree on, and the subset that a response may contain.
        "vocabulary": {"size": len(audited), "sha256": sha256_text(canonical_json(audited))},
        "output": {"size": len(support.ids), "sha256": support.sha256(),
                   "excluded_ids": sorted(set(audited) - set(support.ids))},
        # What training uses, whatever generation_config.json says. The last two appear only in inputs.
        "eos_id": vocab[EOS], "pad_id": vocab[PAD], "im_start_id": vocab[IM_START], "models": models,
        # Informative: prompts are rendered by ChatEncoder, never by the HF template.
        "chat_templates_equal": len(templates) == 1,
    }
    return support, report


def load_model(directory: Path, dtype: torch.dtype, device: str = "cpu", attn: str = "sdpa") -> Qwen2ForCausalLM:
    if not (directory / "config.json").is_file():
        raise ValueError(f"{directory}: not a local model directory")
    model = Qwen2ForCausalLM.from_pretrained(str(directory), local_files_only=True, use_safetensors=True,
                                             torch_dtype=dtype, attn_implementation=attn)
    model.to(device)
    model.tie_weights()
    return model


def freeze(model: Qwen2ForCausalLM) -> Qwen2ForCausalLM:
    model.requires_grad_(False)
    return model.eval()
