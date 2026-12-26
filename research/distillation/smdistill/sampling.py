"""Live ancestral sampling, from the student or from a per-token teacher/student mixture.

HF generate() is avoided on purpose: Qwen's generation_config adds top-k, top-p and a repetition penalty.
Here there are none of them, only a temperature.
"""
from __future__ import annotations

from collections.abc import Sequence
from contextlib import nullcontext

import torch
from transformers import DynamicCache, Qwen2ForCausalLM

from .data import left_pad, positions
from .models import Support
from .util import Stopwatch


@torch.no_grad()
def sample_responses(student: Qwen2ForCausalLM, prompts: Sequence[Sequence[int]], support: Support, *, eos: int,
                     pad: int, max_new_tokens: int, generator: torch.Generator, temperature: float = 1.0,
                     teacher: Qwen2ForCausalLM | None = None, alpha: float = 0.0,
                     watch: Stopwatch | None = None) -> list[list[int]]:
    """Responses with their EOS. One that hits the limit has no EOS, and none is invented for it.

    `watch` receives the time of the teacher's forwards as "teacher_sampling".
    """
    mixed = teacher is not None and alpha > 0
    if mixed and temperature != 1:
        raise ValueError("mixture sampling requires temperature 1")
    models = [student, teacher] if mixed else [student]
    device = student.lm_head.weight.device
    ids, mask = (t.to(device) for t in left_pad(prompts, pad))
    caches = [DynamicCache() for _ in models]
    support_ids = support.tensor()
    responses: list[list[int]] = [[] for _ in prompts]
    done = [False] * len(prompts)
    current, position = ids, positions(mask)
    was_training = student.training
    student.eval()
    try:
        for _ in range(max_new_tokens):
            probs = []
            for model, cache in zip(models, caches):
                timed = watch is not None and model is teacher
                with watch.measure("teacher_sampling") if timed else nullcontext():
                    logits = model(input_ids=current, attention_mask=mask, position_ids=position,
                                   past_key_values=cache, use_cache=True, logits_to_keep=1).logits[:, -1].float()
                if not torch.isfinite(logits).all():
                    raise FloatingPointError("non-finite logits while sampling")
                probs.append((support.restrict(logits) / temperature).softmax(-1))
            mix = (1 - alpha) * probs[0] + alpha * probs[1] if mixed else probs[0]
            # Drawn on the CPU so that one generator state covers every device.
            tokens = support_ids[torch.multinomial(mix.cpu(), 1, generator=generator).squeeze(1)]
            for i, token in enumerate(tokens.tolist()):
                if not done[i]:
                    responses[i].append(token)
                    done[i] = token == eos
            if all(done):
                break
            current = tokens.unsqueeze(1).to(device)
            mask = torch.cat([mask, mask.new_ones(len(prompts), 1)], dim=1)
            position = positions(mask)[:, -1:]
    finally:
        student.train(was_training)
    return responses
