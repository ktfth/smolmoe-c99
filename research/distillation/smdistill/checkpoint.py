"""Atomic checkpoints. A checkpoint is only resumed under the exact identity that wrote it."""
from __future__ import annotations

import os
import re
import shutil
import tempfile
from pathlib import Path

import torch

from .util import read_json, sha256_file, write_json_atomic


def checkpoint_dir(run: Path, step: int) -> Path:
    return run / "checkpoints" / f"step-{step:08d}"


def step_of(name: str) -> int | None:
    """The step in a directory name written by checkpoint_dir, or None for any other name."""
    match = re.fullmatch(r"step-([0-9]{8,})", name)
    if match is None or name != f"step-{int(match[1]):08d}":
        return None
    return int(match[1])


def saved_steps(run: Path) -> list[int]:
    """Published steps in ascending order. The rename in save_checkpoint is what publishes one."""
    parent = run / "checkpoints"
    if not parent.is_dir():
        return []
    return sorted(step for p in parent.iterdir() if (step := step_of(p.name)) is not None and p.is_dir())


def save_checkpoint(run: Path, step: int, state: dict, identity: dict, keep_last: int) -> Path:
    target = checkpoint_dir(run, step)
    if target.exists():
        raise FileExistsError(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    # Exclusive to this call. What is renamed is a directory inside it, which has the usual permissions.
    own = Path(tempfile.mkdtemp(prefix=f".tmp-{target.name}-", dir=target.parent))
    try:
        tmp = own / target.name
        tmp.mkdir()
        with open(tmp / "state.pt", "wb") as f:
            torch.save(state, f)
            f.flush()
            os.fsync(f.fileno())
        write_json_atomic(tmp / "meta.json", {"schema": 1, "step": step,
                                              "state_sha256": sha256_file(tmp / "state.pt"), "identity": identity})
        if target.exists():  # rename would silently replace an empty directory
            raise FileExistsError(target)
        os.rename(tmp, target)
    finally:
        shutil.rmtree(own)
    if keep_last:
        for old in saved_steps(run)[:-keep_last]:
            if old != step:
                shutil.rmtree(checkpoint_dir(run, old))
    return target


def load_checkpoint(run: Path, step: int | None = None) -> tuple[dict, dict]:
    """(state, meta) of one step, or of the highest one. A corrupt checkpoint is an error, never skipped."""
    if step is None:
        steps = saved_steps(run)
        if not steps:
            raise FileNotFoundError(f"{run}: no checkpoint to load")
        step = steps[-1]
    directory = checkpoint_dir(run, step)
    if not directory.is_dir():
        raise FileNotFoundError(f"{directory}: no such checkpoint")
    meta = read_json(directory / "meta.json")
    if meta["step"] != step:
        raise ValueError(f"{directory}: meta.json is from step {meta['step']}")
    if sha256_file(directory / "state.pt") != meta["state_sha256"]:
        raise ValueError(f"{directory}: state.pt is corrupt")
    return torch.load(directory / "state.pt", map_location="cpu", weights_only=True), meta


def check_identity(saved: dict, current: dict) -> None:
    changed = sorted(k for k in set(saved) | set(current) if saved.get(k) != current.get(k))
    if changed:
        raise ValueError(f"cannot resume: {', '.join(changed)} changed since the checkpoint")
