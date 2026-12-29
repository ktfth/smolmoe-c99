"""Manifested JSONL data, ChatML encoding, padding and a stateless data order.

The ChatML rendering follows the segments of chatml_message() in src/tokenizer_qwen.c:
each role, newline and content is tokenized on its own.
"""
from __future__ import annotations

import json
import random
import re
import unicodedata
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

import torch
from tokenizers import Tokenizer

from .util import canonical_json, check_data_path, read_json, sha256_file, sha256_text

EOS, IM_START, PAD = "<|im_end|>", "<|im_start|>", "<|endoftext|>"
SPLITS = ("train", "calibration")
ATTESTATIONS = ("no_historical_evals", "not_generated_by_this_project")


@dataclass(frozen=True)
class Example:
    id: str
    prompt: tuple[int, ...]
    response: tuple[int, ...]  # ends with EOS


class ChatEncoder:
    def __init__(self, tokenizer_json: Path):
        self.tokenizer = Tokenizer.from_file(str(tokenizer_json))
        self.tokenizer.no_truncation()
        self.tokenizer.no_padding()
        self.markers = tuple(t["content"] for t in read_json(tokenizer_json).get("added_tokens", []))
        self.eos, self.im_start, self.pad = (self._special(s) for s in (EOS, IM_START, PAD))

    def _special(self, token: str) -> int:
        token_id = self.tokenizer.token_to_id(token)
        if token_id is None or token not in self.markers:
            raise ValueError(f"tokenizer.json: missing special token {token}")
        return token_id

    def text(self, text: str) -> list[int]:
        """Plain text only: the runtime never lets user text become a control token."""
        for marker in self.markers:
            if marker in text:
                raise ValueError(f"text contains the reserved token {marker}")
        return self.tokenizer.encode(text, add_special_tokens=False).ids

    def prompt(self, messages: Sequence[dict]) -> list[int]:
        ids: list[int] = []
        newline = self.text("\n")
        for m in messages:
            ids += [self.im_start, *self.text(m["role"]), *newline, *self.text(m["content"]), self.eos, *newline]
        return ids + [self.im_start, *self.text("assistant\n")]

    def example(self, row: dict) -> Example:
        *context, answer = row["messages"]
        return Example(row["id"], tuple(self.prompt(context)), (*self.text(answer["content"]), self.eos))


def validate_row(row: object, where: str) -> dict:
    if not isinstance(row, dict) or set(row) != {"id", "messages"} or not isinstance(row["id"], str) or not row["id"]:
        raise ValueError(f"{where}: a row must be exactly {{id, messages}} with a non-empty string id")
    messages = row["messages"]
    if not isinstance(messages, list) or len(messages) < 3:
        raise ValueError(f"{where}: messages must be system, user, assistant[, user, assistant...]")
    for i, m in enumerate(messages):
        role = "system" if i == 0 else "user" if i % 2 else "assistant"
        if not isinstance(m, dict) or set(m) != {"role", "content"} or m["role"] != role:
            raise ValueError(f"{where}: message {i} must be {{role: {role}, content}}")
        if not isinstance(m["content"], str) or not m["content"].strip():
            raise ValueError(f"{where}: message {i} has empty content")
    if messages[-1]["role"] != "assistant":
        raise ValueError(f"{where}: the last message must be from the assistant")
    return row


def prompt_hash(text: str) -> str:
    return sha256_text(re.sub(r"\s+", " ", unicodedata.normalize("NFKC", text)).strip().casefold())


def read_jsonl(path: Path) -> list:
    rows = []
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            if line.strip():
                try:
                    rows.append(json.loads(line))
                except json.JSONDecodeError as e:
                    raise ValueError(f"{path}:{number}: {e}") from e
    return rows


def _verified(entry: dict, base: Path) -> Path:
    path = check_data_path(base / entry["path"])
    if sha256_file(path) != entry["sha256"]:
        raise ValueError(f"{path}: SHA-256 does not match the manifest")
    return path


def load_manifest(manifest_path: Path, split: str) -> tuple[list[dict], str]:
    """Rows of one split, plus a fingerprint of the whole manifest."""
    if split not in SPLITS:
        raise ValueError(f"split must be one of {SPLITS}")
    manifest_path = check_data_path(manifest_path)
    manifest = read_json(manifest_path)
    if manifest.get("schema") != 1:
        raise ValueError(f"{manifest_path}: schema must be 1")
    attestation = manifest.get("attestation") or {}
    for key in ATTESTATIONS:
        if attestation.get(key) is not True:
            raise ValueError(f"{manifest_path}: attestation.{key} must be true")
    base = manifest_path.parent
    excluded: set[str] = set()
    for entry in manifest.get("exclusions", []):
        excluded.update(_verified(entry, base).read_text(encoding="utf-8").split())
    rows: list[dict] = []
    ids: set[str] = set()
    for entry in manifest.get("files", []):
        for key in ("path", "sha256", "split", "source", "license"):
            if not isinstance(entry.get(key), str) or not entry[key].strip():
                raise ValueError(f"{manifest_path}: files[].{key} is required")
        if entry["split"] not in SPLITS:
            raise ValueError(f"{manifest_path}: split {entry['split']!r} cannot be used here")
        path = _verified(entry, base)
        loaded = [validate_row(r, f"{path} row {i}") for i, r in enumerate(read_jsonl(path), 1)]
        if len(loaded) != entry.get("rows"):
            raise ValueError(f"{path}: {len(loaded)} rows, manifest says {entry.get('rows')}")
        for row in loaded:
            if row["id"] in ids:
                raise ValueError(f"{path}: duplicate id {row['id']}")
            ids.add(row["id"])
            if any(m["role"] == "user" and prompt_hash(m["content"]) in excluded for m in row["messages"]):
                raise ValueError(f"{path}: {row['id']} collides with an excluded prompt")
        if entry["split"] == split:
            rows += loaded
    if not rows:
        raise ValueError(f"{manifest_path}: no rows in split {split}")
    return rows, sha256_text(canonical_json(manifest))


def build_examples(rows: Sequence[dict], encoder: ChatEncoder, *, max_prompt: int, max_response: int, max_total: int,
                   oversize: str = "error") -> tuple[list[Example], list[str]]:
    examples: list[Example] = []
    skipped: list[str] = []
    for row in rows:
        e = encoder.example(row)
        if len(e.prompt) > max_prompt or len(e.response) > max_response or len(e.prompt) + len(e.response) > max_total:
            if oversize == "error":
                raise ValueError(f"{e.id}: {len(e.prompt)} prompt + {len(e.response)} response tokens exceed the limits")
            skipped.append(e.id)
        else:
            examples.append(e)
    if not examples:
        raise ValueError("no example fits the token limits")
    return examples, skipped


class DataOrder:
    """Position -> example. Each epoch is a permutation derived from (seed, epoch), so a cursor is the whole state."""

    def __init__(self, size: int, seed: int):
        if size < 1:
            raise ValueError("empty dataset")
        self.size, self.seed = size, seed
        self._epoch, self._order = -1, []

    def __getitem__(self, position: int) -> int:
        epoch, offset = divmod(position, self.size)
        if epoch != self._epoch:
            self._order = list(range(self.size))
            random.Random(f"smdistill:{self.seed}:{epoch}").shuffle(self._order)
            self._epoch = epoch
        return self._order[offset]


@dataclass(frozen=True)
class Batch:
    input_ids: torch.Tensor
    attention_mask: torch.Tensor
    response_mask: torch.Tensor  # built from lengths, so EOS counts even when pad == eos

    def to(self, device: str) -> "Batch":
        return Batch(self.input_ids.to(device), self.attention_mask.to(device), self.response_mask.to(device))

    def validate(self) -> "Batch":
        """Each row is prompt, response, padding, with at least one token in the first two."""
        column = torch.arange(self.input_ids.shape[1], device=self.input_ids.device)
        used = self.attention_mask.sum(1, keepdim=True)
        answer = self.response_mask.sum(1, keepdim=True)
        inside = column < used
        if (answer < 1).any() or (answer >= used).any() or not torch.equal(self.attention_mask.bool(), inside) \
                or not torch.equal(self.response_mask, inside & (column >= used - answer)):
            raise ValueError("a batch row must be a non-empty prompt, a non-empty response and right padding")
        return self

    @property
    def loss_tokens(self) -> int:
        return int(self.response_mask.sum())

    @property
    def tokens(self) -> int:
        return int(self.attention_mask.sum())


def collate(pairs: Sequence[tuple[Sequence[int], Sequence[int]]], pad: int) -> Batch:
    """Right-padded prompt + response."""
    if not pairs or any(not p or not r for p, r in pairs):
        raise ValueError("a batch needs non-empty prompts and responses")
    width = max(len(p) + len(r) for p, r in pairs)
    ids = torch.full((len(pairs), width), pad, dtype=torch.long)
    attention = torch.zeros_like(ids)
    response = torch.zeros_like(ids, dtype=torch.bool)
    for i, (p, r) in enumerate(pairs):
        n = len(p) + len(r)
        ids[i, :n] = torch.tensor([*p, *r])
        attention[i, :n] = 1
        response[i, len(p):n] = True
    return Batch(ids, attention, response).validate()


def left_pad(prompts: Sequence[Sequence[int]], pad: int) -> tuple[torch.Tensor, torch.Tensor]:
    if not prompts or any(not p for p in prompts):
        raise ValueError("sampling needs non-empty prompts")
    width = max(len(p) for p in prompts)
    ids = torch.full((len(prompts), width), pad, dtype=torch.long)
    attention = torch.zeros_like(ids)
    for i, p in enumerate(prompts):
        ids[i, width - len(p):] = torch.tensor(list(p))
        attention[i, width - len(p):] = 1
    return ids, attention


def positions(attention_mask: torch.Tensor) -> torch.Tensor:
    return (attention_mask.cumsum(-1) - 1).clamp(min=0)
