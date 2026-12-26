"""Run configuration: strict JSON, no unknown keys, no silent coercion."""
from __future__ import annotations

import math
from dataclasses import asdict, dataclass, fields
from pathlib import Path

from .util import canonical_json, read_json, sha256_text

ARMS = {"sft": "D1", "fkl": "D2", "minillm": "D3", "gkd": "D4"}


@dataclass(frozen=True)
class Config:
    arm: str
    student: str
    data_manifest: str
    output_dir: str
    max_steps: int  # optimizer updates, in every arm
    teacher: str | None = None
    seed: int = 42
    batch_size: int = 1
    grad_accum: int = 1
    max_prompt_tokens: int = 1792
    max_response_tokens: int = 256  # EOS included; also the live sampling limit
    max_total_tokens: int = 2048
    max_loss_tokens: int | None = None  # response tokens used by the loss, summed over updates
    oversize: str = "error"  # or "skip"; examples are never truncated
    lr: float = 1e-5
    weight_decay: float = 0.0
    warmup_steps: int = 0
    max_grad_norm: float = 1.0
    gkd_lambda: float = 1.0
    sampling_temperature: float = 1.0
    teacher_mix_alpha: float = 0.2
    updates_per_sample: int = 1
    ppo_clip: float = 0.2
    length_normalize: bool = True
    device: str = "cpu"
    teacher_dtype: str = "bfloat16"
    attn_implementation: str = "sdpa"
    gradient_checkpointing: bool = False
    log_every: int = 1
    save_every: int = 100
    keep_last: int = 2  # 0 keeps every checkpoint

    def __post_init__(self) -> None:
        for f in fields(self):
            self._check_type(f.name, str(f.type), getattr(self, f.name))
        self._require(self.arm in ARMS, f"arm must be one of {sorted(ARMS)}")
        if self.arm == "sft":
            self._require(self.teacher is None, "sft does not use a teacher")
        else:
            self._require(self.teacher is not None, f"{self.arm} needs a teacher")
        for name in ("max_steps", "batch_size", "grad_accum", "max_prompt_tokens", "max_response_tokens",
                     "updates_per_sample", "log_every", "save_every"):
            self._require(getattr(self, name) >= 1, f"{name} must be >= 1")
        for name in ("seed", "warmup_steps", "keep_last", "weight_decay"):
            self._require(getattr(self, name) >= 0, f"{name} must be >= 0")
        self._require(self.max_loss_tokens is None or self.max_loss_tokens >= 1, "max_loss_tokens must be >= 1")
        self._require(self.max_prompt_tokens + self.max_response_tokens <= self.max_total_tokens,
                      "max_prompt_tokens + max_response_tokens exceeds max_total_tokens")
        self._require(self.oversize in ("error", "skip"), "oversize must be error or skip")
        self._require(self.lr > 0 and self.max_grad_norm > 0, "lr and max_grad_norm must be positive")
        self._require(0 <= self.gkd_lambda <= 1, "gkd_lambda must be in [0, 1]")
        self._require(self.sampling_temperature > 0, "sampling_temperature must be positive")
        self._require(0 <= self.teacher_mix_alpha < 1, "teacher_mix_alpha must be in [0, 1)")
        self._require(0 < self.ppo_clip < 1, "ppo_clip must be in (0, 1)")
        self._require(self.teacher_dtype in ("float32", "bfloat16"), "teacher_dtype must be float32 or bfloat16")
        self._require(self.attn_implementation in ("sdpa", "eager"), "attn_implementation must be sdpa or eager")
        if self.arm == "minillm":
            self._require(self.sampling_temperature == 1, "minillm samples at temperature 1")
            self._require(self.max_steps % self.updates_per_sample == 0 and
                          self.save_every % self.updates_per_sample == 0,
                          "max_steps and save_every must be multiples of updates_per_sample")
        else:
            self._require(self.updates_per_sample == 1, "updates_per_sample is only for minillm")

    @staticmethod
    def _require(ok: bool, message: str) -> None:
        if not ok:
            raise ValueError(f"config: {message}")

    @classmethod
    def _check_type(cls, name: str, kind: str, value: object) -> None:
        if value is None:
            cls._require("None" in kind, f"{name} cannot be null")
            return
        base = kind.split(" |")[0]
        number = isinstance(value, (int, float)) and not isinstance(value, bool)
        ok = {"str": isinstance(value, str) and value != "", "bool": isinstance(value, bool),
              "int": number and isinstance(value, int), "float": number and math.isfinite(value)}[base]
        cls._require(ok, f"{name} must be {base}")

    @classmethod
    def from_dict(cls, raw: dict, base: Path) -> "Config":
        """Relative paths are resolved against `base`."""
        known = {f.name for f in fields(cls)}
        cls._require(not set(raw) - known, f"unknown keys {sorted(set(raw) - known)}")
        missing = {"arm", "student", "data_manifest", "output_dir", "max_steps"} - set(raw)
        cls._require(not missing, f"missing keys {sorted(missing)}")
        values = dict(raw)
        for key in ("student", "teacher", "data_manifest", "output_dir"):
            if isinstance(values.get(key), str) and values[key]:
                values[key] = str((base / values[key]).resolve())
        return cls(**values)

    @classmethod
    def from_file(cls, path: Path) -> "Config":
        return cls.from_dict(read_json(path), Path(path).resolve().parent)

    def to_dict(self) -> dict:
        return asdict(self)

    def sha256(self) -> str:
        return sha256_text(canonical_json(self.to_dict()))
