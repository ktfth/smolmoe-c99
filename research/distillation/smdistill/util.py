"""Hashing, atomic files, path guards and version pins."""
from __future__ import annotations

import hashlib
import json
import os
import platform
import resource
import sys
import time
from collections.abc import Iterator, Sequence
from contextlib import contextmanager
from pathlib import Path

PACKAGE = Path(__file__).resolve().parent
MODULE = PACKAGE.parent
REPO = MODULE.parent.parent
PINS = {"torch": "2.7.1", "transformers": "4.53.3", "safetensors": "0.5.3"}


def sha256_file(path: Path) -> str:
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def sha256_text(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def canonical_json(value: object) -> str:
    return json.dumps(value, sort_keys=True, ensure_ascii=False, separators=(",", ":"), allow_nan=False)


def read_json(path: Path) -> dict:
    with open(path, encoding="utf-8") as f:
        value = json.load(f)
    if not isinstance(value, dict):
        raise ValueError(f"{path}: expected a JSON object")
    return value


def write_text_atomic(path: Path, text: str) -> None:
    tmp = path.with_name(path.name + ".tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


def write_json_atomic(path: Path, value: object) -> None:
    write_text_atomic(path, json.dumps(value, indent=2, ensure_ascii=False, allow_nan=False) + "\n")


def check_output_path(path: Path) -> Path:
    """Inside the repository only two ignored directories may receive output."""
    p = Path(path).resolve()
    allowed = (REPO / "build" / "distillation", MODULE / "outputs")
    if p.is_relative_to(REPO) and not any(p.is_relative_to(a) and p != a for a in allowed):
        raise ValueError(f"{p}: outputs inside the repository must go under build/distillation/ or "
                         "research/distillation/outputs/")
    return p


def check_data_path(path: Path) -> Path:
    """Data is external: nothing tracked by the repository (historical evals included) may be read."""
    p = Path(path).resolve()
    allowed = (REPO / "build" / "distillation", MODULE / "data")
    if p.is_relative_to(REPO) and not any(p.is_relative_to(a) for a in allowed):
        raise ValueError(f"{p}: repository files cannot be used as training or calibration data")
    return p


def versions() -> dict[str, str]:
    import safetensors
    import tokenizers
    import torch
    import transformers

    # str(): torch's version compares with rules of its own, and resuming needs plain equality.
    return {"python": platform.python_version(), "torch": str(torch.__version__),
            "transformers": transformers.__version__,
            "safetensors": safetensors.__version__, "tokenizers": tokenizers.__version__,
            "platform": platform.platform()}


def check_pins() -> None:
    if sys.version_info[:2] != (3, 12):
        raise RuntimeError(f"Python 3.12 is required, found {platform.python_version()}")
    found = versions()
    for name, pin in PINS.items():
        if found[name].split("+")[0] != pin:
            raise RuntimeError(f"{name}=={pin} is required, found {found[name]}")


def code_sha256() -> str:
    return sha256_text("".join(f"{p.name}:{sha256_file(p)}\n" for p in sorted(PACKAGE.glob("*.py"))))


def source_hashes(directory: Path) -> dict[str, str]:
    """Weights, config and tokenizer, plus the optional files that exist: adding or removing one is a change."""
    optional = [directory / n for n in ("generation_config.json", "tokenizer_config.json",
                                        "model.safetensors.index.json")]
    files = [directory / "config.json", directory / "tokenizer.json", *sorted(directory.glob("*.safetensors")),
             *(p for p in optional if p.is_file())]
    return {p.name: sha256_file(p) for p in files}


class Stopwatch:
    """Wall time per name. CUDA and MPS run asynchronously, so the device queue is drained at both ends of an
    interval: the time is then real, at the cost of some overlap the run would otherwise have had."""

    def __init__(self, device: str, names: Sequence[str]):
        self.device, self.names = device, tuple(names)
        self.seconds = dict.fromkeys(self.names, 0.0)

    def now(self) -> float:
        import torch

        kind = self.device.split(":")[0]
        if kind == "cuda":
            torch.cuda.synchronize(self.device)
        elif kind == "mps":
            torch.mps.synchronize()
        return time.perf_counter()

    @contextmanager
    def measure(self, name: str) -> Iterator[None]:
        started = self.now()
        yield
        self.seconds[name] += self.now() - started

    def take(self) -> dict[str, float]:
        """The times since the last call."""
        taken, self.seconds = self.seconds, dict.fromkeys(self.names, 0.0)
        return taken


def peak_rss_bytes() -> int:
    peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    return peak if sys.platform == "darwin" else peak * 1024
