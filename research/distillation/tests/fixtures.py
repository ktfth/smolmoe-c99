"""Tiny random models, a byte-level tokenizer and synthetic data, all in a temporary directory."""
from __future__ import annotations

import json
import os
import tempfile
import unittest
from pathlib import Path

os.environ["HF_HUB_OFFLINE"] = "1"
os.environ["TRANSFORMERS_OFFLINE"] = "1"

import torch
from tokenizers import AddedToken, Tokenizer, decoders, models, normalizers, pre_tokenizers
from transformers import Qwen2Config, Qwen2ForCausalLM

from smdistill.config import Config
from smdistill.data import EOS, IM_START, PAD
from smdistill.util import sha256_file

TOKENS = 259  # 256 bytes + 3 control tokens
ROWS = 264  # five output rows no token reaches
OUTPUT = (*range(256), 258)  # the bytes and EOS; 256 is the padding and 257 opens a turn
EXCLUDED = [i for i in range(ROWS) if i not in OUTPUT]


def write_tokenizer(path: Path, swap: bool = False) -> None:
    alphabet = sorted(pre_tokenizers.ByteLevel.alphabet())
    if swap:
        alphabet[0], alphabet[1] = alphabet[1], alphabet[0]
    tokenizer = Tokenizer(models.BPE(vocab={c: i for i, c in enumerate(alphabet)}, merges=[]))
    tokenizer.normalizer = normalizers.NFC()
    tokenizer.pre_tokenizer = pre_tokenizers.ByteLevel(add_prefix_space=False, use_regex=False)
    tokenizer.decoder = decoders.ByteLevel()
    tokenizer.add_special_tokens([AddedToken(t, special=True, normalized=False) for t in (PAD, IM_START, EOS)])
    tokenizer.save(str(path))


def write_model(directory: Path, seed: int, hidden: int = 32, swap: bool = False) -> Path:
    directory.mkdir(parents=True)
    torch.manual_seed(seed)
    config = Qwen2Config(vocab_size=ROWS, hidden_size=hidden, intermediate_size=64, num_hidden_layers=2,
                         num_attention_heads=4, num_key_value_heads=2, max_position_embeddings=256,
                         tie_word_embeddings=True, use_sliding_window=False, attention_dropout=0.0,
                         bos_token_id=256, eos_token_id=258, initializer_range=0.2)
    Qwen2ForCausalLM(config).save_pretrained(directory, safe_serialization=True)
    write_tokenizer(directory / "tokenizer.json", swap)
    return directory


def row(i: int, split: str = "train") -> dict:
    return {"id": f"{split}-{i}", "messages": [
        {"role": "system", "content": "s"}, {"role": "user", "content": "q" * (1 + i % 3) + str(i)},
        {"role": "assistant", "content": "ab" * (1 + i % 2)}]}


def write_manifest(directory: Path, name: str = "manifest.json", exclusions: list | None = None, **overrides) -> Path:
    files = []
    for split in ("train", "calibration"):
        path = directory / f"{split}.jsonl"
        rows = [row(i, split) for i in range(5)]
        path.write_text("".join(json.dumps(r) + "\n" for r in rows), encoding="utf-8")
        files.append({"path": path.name, "sha256": sha256_file(path), "rows": len(rows), "split": split,
                      "source": "synthetic test fixture", "license": "MIT"})
    manifest = {"schema": 1, "attestation": {"no_historical_evals": True, "not_generated_by_this_project": True},
                "files": files, "exclusions": exclusions or [], **overrides}
    (directory / name).write_text(json.dumps(manifest), encoding="utf-8")
    return directory / name


class FixtureCase(unittest.TestCase):
    """One student, one wider teacher and one manifest per test class; outputs go to the same temp dir."""

    @classmethod
    def setUpClass(cls) -> None:
        torch.set_num_threads(1)
        cls._tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls._tmp.cleanup)
        cls.dir = Path(cls._tmp.name).resolve()
        cls.student = write_model(cls.dir / "student", 1)
        cls.teacher = write_model(cls.dir / "teacher", 2, hidden=48)
        cls.manifest = write_manifest(cls.dir)

    def config(self, arm: str, name: str, **overrides) -> Config:
        raw = {"arm": arm, "student": "student", "data_manifest": "manifest.json",
               "output_dir": f"runs/{self.id()}/{name}", "max_steps": 4, "batch_size": 2, "max_prompt_tokens": 100,
               "max_response_tokens": 6, "max_total_tokens": 128, "lr": 1e-3, "save_every": 100,
               "teacher_dtype": "float32", **({} if arm == "sft" else {"teacher": "teacher"}), **overrides}
        return Config.from_dict(raw, self.dir)
