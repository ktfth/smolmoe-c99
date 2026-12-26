"""Losses over the response positions. All of them return sums; the trainer divides by the step's token count.

Shapes: N response tokens (rows of a batch concatenated), V tokens in the common support.
p is the teacher, q the student.
"""
from __future__ import annotations

import math
from collections.abc import Sequence
from dataclasses import dataclass

import torch
from transformers import Qwen2ForCausalLM

from .data import Batch, positions


def response_logits(model: Qwen2ForCausalLM, batch: Batch) -> torch.Tensor:
    """Logits that predict each response token (N x rows): position t-1 predicts token t."""
    hidden = model.model(input_ids=batch.input_ids, attention_mask=batch.attention_mask,
                         position_ids=positions(batch.attention_mask), use_cache=False).last_hidden_state
    return model.lm_head(hidden[:, :-1][batch.response_mask[:, 1:]]).float()


def response_targets(batch: Batch) -> torch.Tensor:
    return batch.input_ids[:, 1:][batch.response_mask[:, 1:]]


def pick(logs: torch.Tensor, targets: torch.Tensor) -> torch.Tensor:
    return logs.gather(-1, targets.unsqueeze(-1)).squeeze(-1)


def sft_sum(logq: torch.Tensor, targets: torch.Tensor) -> torch.Tensor:
    return -pick(logq, targets).sum()


def forward_kl(logp: torch.Tensor, logq: torch.Tensor) -> torch.Tensor:
    """KL(p || q) per token."""
    return (logp.exp() * (logp - logq)).sum(-1)


def reverse_kl(logp: torch.Tensor, logq: torch.Tensor) -> torch.Tensor:
    """KL(q || p) per token."""
    return (logq.exp() * (logq - logp)).sum(-1)


# --- D3, MiniLLM ------------------------------------------------------------


def future_returns(rewards: torch.Tensor, lengths: Sequence[int], normalize: bool) -> torch.Tensor:
    """R_{t+1}: sum of the rewards strictly after t, optionally divided by how many there are."""
    if not lengths or min(lengths) < 1 or sum(lengths) != len(rewards):
        raise ValueError(f"response lengths {list(lengths)} do not describe {len(rewards)} tokens")
    out = []
    for r in rewards.split(list(lengths)):
        from_t = r.flip(0).cumsum(0).flip(0)
        future = torch.cat([from_t[1:], from_t.new_zeros(1)])
        if normalize:
            future = future / torch.arange(len(r) - 1, -1, -1, device=r.device).clamp(min=1)
        out.append(future)
    return torch.cat(out)


def mixture_log_prob(logp: torch.Tensor, logq: torch.Tensor, alpha: float) -> torch.Tensor:
    """log(alpha p + (1 - alpha) q)."""
    if alpha == 0:
        return logq
    return torch.logaddexp(logp + math.log(alpha), logq + math.log1p(-alpha))


@dataclass(frozen=True)
class RolloutStats:
    """Constants of a sampled batch, taken with the student that sampled it. One value per response token."""
    log_mix: torch.Tensor  # log-probability of the token under the sampling mixture
    returns: torch.Tensor
    weight: torch.Tensor  # q/mix, for the single-step term


def rollout_stats(logp: torch.Tensor, logq: torch.Tensor, targets: torch.Tensor, lengths: Sequence[int],
                  alpha: float, normalize: bool) -> RolloutStats:
    """Per-token importance weight q/mix, the method's approximation of the cumulative product. It is at
    most 1/(1 - alpha), and it is biased when alpha > 0."""
    p, q = pick(logp, targets).detach(), pick(logq, targets).detach()
    log_mix = mixture_log_prob(p, q, alpha)
    return RolloutStats(log_mix, future_returns(p - q, lengths, normalize), (q - log_mix).exp())


def minillm_sum(logp: torch.Tensor, logq: torch.Tensor, targets: torch.Tensor, stats: RolloutStats,
                clip: float) -> torch.Tensor:
    """Surrogate whose gradient is the single-step term plus the long-term policy gradient.

    Single step: the exact KL(q || p) at each visited prefix, differentiated through the whole vocabulary.
    Long term: -min(rho R, clip(rho) R) with rho = q(y_t) / mix(y_t), as in Algorithm 1. q is the current student
    and mix the distribution that sampled, so rho already carries the importance weight. With alpha > 0 it is not
    1 even on the first update, and clipping can then act there.
    The value is not the sequence KL; only the gradient has a meaning.
    """
    chosen = pick(logq, targets)
    if not chosen.shape == stats.log_mix.shape == stats.returns.shape == stats.weight.shape:
        raise ValueError("the rollout constants do not match the response tokens")
    ratio = (chosen - stats.log_mix).exp()
    long_term = torch.minimum(ratio * stats.returns, ratio.clamp(1 - clip, 1 + clip) * stats.returns)
    return (stats.weight * reverse_kl(logp, logq) - long_term).sum()
