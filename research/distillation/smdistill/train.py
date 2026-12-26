"""One trainer for D1 (sft), D2 (fkl), D3 (minillm) and D4 (gkd).

The arms differ only in where the responses come from and in the loss. Order, Bernoulli draws and token
sampling use separate generators, so D4 with lambda 0 visits exactly the batches of D2.
"""
from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path

import torch

from .checkpoint import check_identity, load_checkpoint, save_checkpoint
from .config import ARMS, Config
from .data import Batch, ChatEncoder, DataOrder, build_examples, collate, load_manifest
from .losses import (RolloutStats, forward_kl, minillm_sum, response_logits, response_targets, rollout_stats,
                     sft_sum)
from .models import DTYPES, audit, freeze, load_model
from .sampling import sample_responses
from .util import (Stopwatch, check_output_path, code_sha256, peak_rss_bytes, source_hashes, versions,
                   write_json_atomic, write_text_atomic)

MINILLM_ADAPTATIONS = (
    "auxiliary language-modelling loss on a pre-training corpus omitted",
    "supervised warm-up is external: point `student` at an exported D1 model",
    "future return divided by the number of future tokens (at least 1), so the last tokens never divide by zero",
    "sum over tokens divided by the response tokens of the step instead of by the number of sequences",
    "no reward scaling or reward clipping; only the ratio q/mix is clipped, as in Algorithm 1",
    "returns and the single-step weight stay fixed at the rollout values when updates_per_sample > 1",
    "a sample cut by max_response_tokens ends its return there, without an invented EOS",
)
COUNTERS = ("prompt_tokens", "loss_tokens", "generated_tokens", "teacher_loss_input_tokens",
            "teacher_sampling_input_tokens")
TIMERS = ("rollout", "teacher_sampling", "teacher_loss")  # the second is part of the first


@dataclass
class Micro:
    batch: Batch
    lengths: list[int]  # response tokens of each row
    stats: RolloutStats | None = None


class Trainer:
    def __init__(self, cfg: Config, resume: bool = False):
        self.cfg = cfg
        self.run_dir = check_output_path(Path(cfg.output_dir))
        self.metrics_path = self.run_dir / "metrics.jsonl"
        if not resume and self.run_dir.exists() and any(self.run_dir.iterdir()):
            raise FileExistsError(f"{self.run_dir} is not empty; resume it or choose another output_dir")

        student_dir, teacher_dir = Path(cfg.student), Path(cfg.teacher) if cfg.teacher else None
        self.support, report = audit(student_dir, teacher_dir, cfg.max_total_tokens)
        self.encoder = ChatEncoder(student_dir / "tokenizer.json")
        rows, data_sha256 = load_manifest(Path(cfg.data_manifest), "train")
        self.examples, skipped = build_examples(
            rows, self.encoder, max_prompt=cfg.max_prompt_tokens, max_response=cfg.max_response_tokens,
            max_total=cfg.max_total_tokens, oversize=cfg.oversize)
        self.order = DataOrder(len(self.examples), cfg.seed)
        self.identity = {
            "config": cfg.to_dict(), "data_sha256": data_sha256, "support_sha256": self.support.sha256(),
            "student_files": source_hashes(student_dir),
            "teacher_files": source_hashes(teacher_dir) if teacher_dir else None,
            "code_sha256": code_sha256(), "versions": versions(),
        }

        torch.manual_seed(cfg.seed)
        self.bernoulli = torch.Generator().manual_seed(cfg.seed + 1)
        self.sampler = torch.Generator().manual_seed(cfg.seed + 2)
        self.student = load_model(student_dir, torch.float32, cfg.device, cfg.attn_implementation).train()
        if cfg.gradient_checkpointing:
            self.student.gradient_checkpointing_enable(gradient_checkpointing_kwargs={"use_reentrant": False})
        self.teacher = None
        if teacher_dir:
            self.teacher = freeze(load_model(teacher_dir, DTYPES[cfg.teacher_dtype], cfg.device,
                                             cfg.attn_implementation))
        self.optimizer = torch.optim.AdamW(self.student.parameters(), lr=cfg.lr, weight_decay=cfg.weight_decay)
        self.step = 0
        self.cursor = 0
        self.saved_step: int | None = None
        self.totals = dict.fromkeys(COUNTERS, 0)
        self.watch = Stopwatch(cfg.device, TIMERS)
        self.seconds = dict.fromkeys(("step", *TIMERS), 0.0)

        if resume:
            self._resume()
        else:
            self.run_dir.mkdir(parents=True, exist_ok=True)
            write_json_atomic(self.run_dir / "run.json", {
                "schema": 1, "arm": ARMS[cfg.arm], "identity": self.identity, "config_sha256": cfg.sha256(),
                "audit": report, "examples": len(self.examples), "skipped_oversize": skipped,
                "code_sha256": self.identity["code_sha256"], "versions": self.identity["versions"],
                "sampling": {"temperature": cfg.sampling_temperature, "top_p": None, "top_k": None,
                             "repetition_penalty": None, "stop_ids": [self.encoder.eos],
                             "max_new_tokens": cfg.max_response_tokens},
                "adaptations": list(MINILLM_ADAPTATIONS) if cfg.arm == "minillm" else [],
            })

    # --- state ---------------------------------------------------------------

    def _rng_state(self) -> dict:
        state = {"torch": torch.get_rng_state(), "bernoulli": self.bernoulli.get_state(),
                 "sampler": self.sampler.get_state()}
        if self.cfg.device.startswith("cuda"):
            state["device"] = torch.cuda.get_rng_state(self.cfg.device)
        elif self.cfg.device == "mps":
            state["device"] = torch.mps.get_rng_state()
        return state

    def _set_rng_state(self, state: dict) -> None:
        torch.set_rng_state(state["torch"])
        self.bernoulli.set_state(state["bernoulli"])
        self.sampler.set_state(state["sampler"])
        if self.cfg.device.startswith("cuda"):
            torch.cuda.set_rng_state(state["device"], self.cfg.device)
        elif self.cfg.device == "mps":
            torch.mps.set_rng_state(state["device"])

    def save(self) -> None:
        if self.saved_step == self.step:
            return
        save_checkpoint(self.run_dir, self.step, {
            "student": self.student.state_dict(), "optimizer": self.optimizer.state_dict(), "rng": self._rng_state(),
            "step": self.step, "cursor": self.cursor, "totals": dict(self.totals),
            "seconds": dict(self.seconds),
        }, self.identity, self.cfg.keep_last)
        self.saved_step = self.step

    def _resume(self) -> None:
        state, meta = load_checkpoint(self.run_dir)
        check_identity(meta["identity"], self.identity)
        self.student.load_state_dict(state["student"], strict=True)
        self.optimizer.load_state_dict(state["optimizer"])
        self.step, self.cursor, self.totals = state["step"], state["cursor"], dict(state["totals"])
        self.seconds = dict(state["seconds"])
        self.saved_step = self.step
        self._set_rng_state(state["rng"])
        if self.metrics_path.exists():  # drop what was logged after the checkpoint, including a torn last line
            kept = []
            for line in self.metrics_path.read_text(encoding="utf-8").splitlines():
                try:
                    if json.loads(line)["step"] <= self.step:
                        kept.append(line + "\n")
                except json.JSONDecodeError:
                    break
            write_text_atomic(self.metrics_path, "".join(kept))

    # --- one step ------------------------------------------------------------

    def _prepare(self) -> tuple[list[Micro], dict]:
        """The micro-batches of a step, with live responses when the arm asks for them."""
        cfg, counts = self.cfg, dict.fromkeys(COUNTERS, 0)
        live = cfg.arm == "minillm"
        if cfg.arm == "gkd":  # one draw for the whole optimizer batch
            live = torch.rand((), generator=self.bernoulli).item() < cfg.gkd_lambda
        micros = []
        for _ in range(cfg.grad_accum):
            chosen = [self.examples[self.order[self.cursor + i]] for i in range(cfg.batch_size)]
            self.cursor += cfg.batch_size
            prompts = [e.prompt for e in chosen]
            responses = [e.response for e in chosen]
            prompt_tokens = sum(map(len, prompts))
            if live:
                alpha = cfg.teacher_mix_alpha if cfg.arm == "minillm" else 0.0
                with self.watch.measure("rollout"):
                    responses = sample_responses(
                        self.student, prompts, self.support, eos=self.encoder.eos, pad=self.encoder.pad,
                        max_new_tokens=cfg.max_response_tokens, generator=self.sampler,
                        temperature=cfg.sampling_temperature, teacher=self.teacher if alpha > 0 else None,
                        alpha=alpha, watch=self.watch)
                generated = sum(map(len, responses))
                counts["generated_tokens"] += generated
                if alpha > 0:  # the last token of each response is never fed back
                    counts["teacher_sampling_input_tokens"] += prompt_tokens + generated - len(prompts)
            batch = collate(list(zip(prompts, responses)), self.encoder.pad)
            counts["prompt_tokens"] += prompt_tokens
            counts["loss_tokens"] += batch.loss_tokens
            micros.append(Micro(batch.to(cfg.device), [len(r) for r in responses]))
        counts["live"] = live
        return micros, counts

    def _loss_sum(self, micro: Micro) -> tuple[torch.Tensor, float]:
        """Summed loss, and the summed student probability outside the support."""
        cfg, batch = self.cfg, micro.batch
        logits = response_logits(self.student, batch)
        if logits.shape[0] != sum(micro.lengths):
            raise ValueError(f"{logits.shape[0]} predicted positions for {sum(micro.lengths)} response tokens")
        restricted = self.support.restrict(logits)
        with torch.no_grad():
            inside = (restricted.logsumexp(-1) - logits.logsumexp(-1)).exp()
            outside = (1 - inside).clamp(min=0).sum().item()
        logq = restricted.log_softmax(-1)
        targets = self.support.local(response_targets(batch))
        if cfg.arm == "sft":
            return sft_sum(logq, targets), outside
        # The teacher sees the same sequence: each response token is scored given its own prefix.
        with torch.no_grad(), self.watch.measure("teacher_loss"):
            logp = self.support.restrict(response_logits(self.teacher, batch)).log_softmax(-1)
        if cfg.arm in ("fkl", "gkd"):
            return forward_kl(logp, logq).sum(), outside
        if micro.stats is None:  # first update: this is still the student that sampled
            micro.stats = rollout_stats(logp, logq, targets, micro.lengths, cfg.teacher_mix_alpha,
                                        cfg.length_normalize)
        return minillm_sum(logp, logq, targets, micro.stats, cfg.ppo_clip), outside

    def _update(self, micros: list[Micro], loss_tokens: int) -> dict:
        cfg = self.cfg
        if loss_tokens < 1 or loss_tokens != sum(sum(m.lengths) for m in micros):
            raise ValueError(f"the loss cannot be divided by {loss_tokens} tokens")
        lr = cfg.lr * min(1.0, (self.step + 1) / cfg.warmup_steps) if cfg.warmup_steps else cfg.lr
        for group in self.optimizer.param_groups:
            group["lr"] = lr
        self.optimizer.zero_grad(set_to_none=True)
        loss = outside = 0.0
        for micro in micros:
            total, off = self._loss_sum(micro)
            if not torch.isfinite(total):
                raise FloatingPointError(f"non-finite loss at step {self.step + 1}")
            (total / loss_tokens).backward()
            loss += total.item() / loss_tokens
            outside += off / loss_tokens
        norm = torch.nn.utils.clip_grad_norm_(self.student.parameters(), cfg.max_grad_norm, error_if_nonfinite=True)
        self.optimizer.step()
        self.optimizer.zero_grad(set_to_none=True)
        self.step += 1
        return {"loss": loss, "grad_norm": norm.item(), "lr": lr, "off_support_mass": outside}

    def _add_seconds(self, step: float) -> dict[str, float]:
        """Accumulate the time of an update and return its parts."""
        parts = self.watch.take()
        for name, value in {"step": step, **parts}.items():
            self.seconds[name] += value
        return parts

    def run(self, stop_after: int | None = None) -> str:
        """Train until a budget ends. `stop_after` pauses at a step without changing the run's identity."""
        cfg, reason = self.cfg, "max_steps"
        with open(self.metrics_path, "a", encoding="utf-8") as log:
            while self.step < cfg.max_steps:
                if stop_after is not None and self.step >= stop_after:
                    reason = "stop_after"
                    break
                started = self.watch.now()
                rng, cursor = self._rng_state(), self.cursor
                micros, counts = self._prepare()
                per_update = counts["loss_tokens"]
                planned = self.totals["loss_tokens"] + per_update * cfg.updates_per_sample
                if cfg.max_loss_tokens is not None and planned > cfg.max_loss_tokens:
                    self._set_rng_state(rng)
                    self.cursor = cursor
                    self._add_seconds(self.watch.now() - started)  # the discarded rollout was still paid for
                    reason = "max_loss_tokens"
                    break
                for update in range(cfg.updates_per_sample):
                    result = self._update(micros, per_update)
                    for key in ("prompt_tokens", "generated_tokens", "teacher_sampling_input_tokens"):
                        self.totals[key] += counts[key] if update == 0 else 0
                    self.totals["loss_tokens"] += per_update
                    if self.teacher is not None:
                        self.totals["teacher_loss_input_tokens"] += sum(m.batch.tokens for m in micros)
                    now = self.watch.now()
                    parts = self._add_seconds(now - started)
                    if self.step % cfg.log_every == 0 or self.step == cfg.max_steps:
                        log.write(json.dumps({
                            "step": self.step, "arm": ARMS[cfg.arm], **result, "live": counts["live"],
                            "step_loss_tokens": per_update, "totals": self.totals, "seconds": now - started,
                            **{f"{name}_seconds": value for name, value in parts.items()},
                            "seconds_total": self.seconds, "peak_rss_bytes": peak_rss_bytes()}, allow_nan=False) + "\n")
                        log.flush()
                    started = now
                if self.step % cfg.save_every == 0:
                    self.save()
        self.save()
        write_json_atomic(self.run_dir / "status.json", {"step": self.step, "stopped_by": reason,
                                                         "totals": self.totals, "seconds_total": self.seconds})
        return reason
