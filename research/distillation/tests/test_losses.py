from __future__ import annotations

import math
import unittest

import torch

from smdistill.losses import (RolloutStats, forward_kl, future_returns, minillm_sum, mixture_log_prob, pick,
                              reverse_kl, rollout_stats, sft_sum)

V, HORIZON, STOP = 3, 3, 0


class Tabular:
    """One softmax per prefix: a sequence model small enough to enumerate."""

    def __init__(self, seed: int, grad: bool):
        g = torch.Generator().manual_seed(seed)
        self.tables = [torch.randn(V ** t, V, generator=g, dtype=torch.float64).requires_grad_(grad)
                       for t in range(HORIZON)]

    def log_probs(self, y: tuple[int, ...]) -> torch.Tensor:
        rows, prefix = [], 0
        for t, token in enumerate(y):
            rows.append(self.tables[t][prefix].log_softmax(-1))
            prefix = prefix * V + token
        return torch.stack(rows)


def sequences(prefix: tuple[int, ...] = ()) -> list[tuple[int, ...]]:
    """Every sequence that stops at STOP or at the horizon."""
    if len(prefix) == HORIZON or (prefix and prefix[-1] == STOP):
        return [prefix]
    return [s for token in range(V) for s in sequences((*prefix, token))]


class DivergenceTest(unittest.TestCase):
    def test_direction_and_values(self):
        p, q = torch.tensor([[0.5, 0.5]]), torch.tensor([[0.9, 0.1]])
        fwd = 0.5 * math.log(0.5 / 0.9) + 0.5 * math.log(0.5 / 0.1)
        rev = 0.9 * math.log(0.9 / 0.5) + 0.1 * math.log(0.1 / 0.5)
        self.assertAlmostEqual(forward_kl(p.log(), q.log()).item(), fwd, places=5)
        self.assertAlmostEqual(reverse_kl(p.log(), q.log()).item(), rev, places=5)
        self.assertNotAlmostEqual(fwd, rev, places=2)

    def test_forward_kl_gradient_is_q_minus_p(self):
        p = torch.tensor([[0.2, 0.3, 0.5]])
        logits = torch.tensor([[1.0, 0.0, -1.0]], requires_grad=True)
        forward_kl(p.log(), logits.log_softmax(-1)).sum().backward()
        torch.testing.assert_close(logits.grad, logits.detach().softmax(-1) - p)

    def test_sft_is_negative_log_likelihood(self):
        logq = torch.tensor([[0.25, 0.75], [0.5, 0.5]]).log()
        self.assertAlmostEqual(sft_sum(logq, torch.tensor([1, 0])).item(), -math.log(0.75) - math.log(0.5), places=5)


class MiniLLMTest(unittest.TestCase):
    def setUp(self):
        self.q, self.p = Tabular(1, True), Tabular(2, False)
        self.ys = sequences()

    def exact_gradient(self) -> list[torch.Tensor]:
        loss = torch.zeros((), dtype=torch.float64)
        for y in self.ys:
            t = torch.tensor(y)
            lq, lp = pick(self.q.log_probs(y), t).sum(), pick(self.p.log_probs(y), t).sum()
            loss = loss + lq.exp() * (lq - lp)
        return list(torch.autograd.grad(loss, self.q.tables))

    def expected_gradient(self, alpha: float, exact_weights: bool) -> list[torch.Tensor]:
        """Expectation of the estimator over the sampling mixture, by enumeration. Clipping biases it on purpose
        when alpha > 0, so it is off there."""
        clip = 0.2 if alpha == 0 else math.inf
        loss = torch.zeros((), dtype=torch.float64)
        for y in self.ys:
            t = torch.tensor(y)
            logq, logp = self.q.log_probs(y), self.p.log_probs(y)
            stats = rollout_stats(logp, logq, t, [len(y)], alpha, normalize=False)
            log_mix = pick(mixture_log_prob(logp, logq, alpha), t).detach()
            if exact_weights:
                old = pick(logq, t).detach()
                log_w = old - log_mix
                before = torch.cat([log_w.new_zeros(1), log_w.cumsum(0)[:-1]])
                # This log_mix makes every ratio the weight of the whole sequence.
                stats = RolloutStats(old - log_w.sum(), stats.returns, before.exp())
            loss = loss + log_mix.sum().exp() * minillm_sum(logp, logq, t, stats, clip)
        return list(torch.autograd.grad(loss, self.q.tables))

    def test_enumeration_covers_the_distribution(self):
        total = sum(pick(self.q.log_probs(y), torch.tensor(y)).sum().exp().item() for y in self.ys)
        self.assertAlmostEqual(total, 1.0, places=12)

    def test_decomposition_equals_sequence_reverse_kl_gradient(self):
        for got, want in zip(self.expected_gradient(0.0, False), self.exact_gradient()):
            torch.testing.assert_close(got, want, rtol=1e-9, atol=1e-11)

    def test_mixture_is_unbiased_with_cumulative_weights(self):
        for got, want in zip(self.expected_gradient(0.3, True), self.exact_gradient()):
            torch.testing.assert_close(got, want, rtol=1e-9, atol=1e-11)

    def test_per_token_weight_is_an_approximation(self):
        pairs = zip(self.expected_gradient(0.3, False), self.exact_gradient())
        self.assertGreater(max((a - b).abs().max().item() for a, b in pairs), 1e-6)

    def test_per_token_weight_value_and_bound(self):
        p, q = torch.tensor([[0.9, 0.1], [0.01, 0.99]]).log(), torch.tensor([[0.2, 0.8], [0.99, 0.01]]).log()
        stats = rollout_stats(p, q, torch.tensor([0, 0]), [2], 0.25, normalize=False)
        want = torch.tensor([0.2 / (0.25 * 0.9 + 0.75 * 0.2), 0.99 / (0.25 * 0.01 + 0.75 * 0.99)])
        torch.testing.assert_close(stats.weight, want)
        self.assertLessEqual(stats.weight.max().item(), 1 / 0.75)

    def test_future_returns(self):
        rewards = torch.tensor([1.0, 2.0, 4.0, 10.0, 5.0, 7.0])
        torch.testing.assert_close(future_returns(rewards, [3, 1, 2], False),
                                   torch.tensor([6.0, 4.0, 0.0, 0.0, 7.0, 0.0]))
        torch.testing.assert_close(future_returns(rewards, [3, 1, 2], True),
                                   torch.tensor([3.0, 4.0, 0.0, 0.0, 7.0, 0.0]))

    def test_wrong_token_counts_are_refused(self):
        rewards = torch.tensor([1.0, 2.0, 3.0])
        for lengths in ([], [2], [3, 0], [4]):
            with self.subTest(lengths), self.assertRaisesRegex(ValueError, "response lengths"):
                future_returns(rewards, lengths, True)
        logs = torch.tensor([[0.5, 0.5]] * 3).log()
        stats = rollout_stats(logs[:1], logs[:1], torch.tensor([0]), [1], 0.2, True)
        with self.assertRaisesRegex(ValueError, "do not match"):  # would broadcast otherwise
            minillm_sum(logs, logs, torch.tensor([0, 1, 0]), stats, 0.2)

    def test_single_token_response_has_only_the_single_step_term(self):
        logp, logq = torch.tensor([[0.3, 0.7]]).log(), torch.tensor([[0.6, 0.4]]).log()
        target = torch.tensor([0])
        stats = rollout_stats(logp, logq, target, [1], 0.0, True)
        self.assertEqual(stats.returns.tolist(), [0.0])
        torch.testing.assert_close(minillm_sum(logp, logq, target, stats, 0.2), reverse_kl(logp, logq).sum())

    def long_term_gradient(self, ratio: float, ret: float) -> float:
        """d loss / d logq of the sampled token, with the single-step term switched off."""
        logq = torch.tensor([[0.4, 0.6]], dtype=torch.float64).log().requires_grad_()
        target = torch.tensor([0])
        log_mix = pick(logq, target).detach() - math.log(ratio)
        stats = RolloutStats(log_mix, torch.tensor([ret], dtype=torch.float64), torch.zeros(1, dtype=torch.float64))
        minillm_sum(logq.detach(), logq, target, stats, 0.2).backward()
        return logq.grad[0, 0].item()

    def test_clipped_ratio_is_against_the_mixture_from_the_first_update(self):
        """The student is still the one that sampled, so a ratio against it would be 1 and never clip."""
        target = torch.tensor([0])
        for q0, p0, ret, clipped in ((0.9, 0.01, 2.0, True), (0.9, 0.01, -2.0, False),
                                     (0.1, 0.9, -2.0, True), (0.1, 0.9, 2.0, False)):
            with self.subTest(q=q0, ret=ret):
                logq = torch.tensor([[q0, 1 - q0]], dtype=torch.float64).log().requires_grad_()
                logp = torch.tensor([[p0, 1 - p0]], dtype=torch.float64).log()
                stats = rollout_stats(logp, logq, target, [1], 0.2, True)
                stats = RolloutStats(stats.log_mix, torch.full_like(stats.returns, ret), torch.zeros_like(stats.weight))
                minillm_sum(logp, logq, target, stats, 0.2).backward()
                ratio = q0 / (0.2 * p0 + 0.8 * q0)
                self.assertFalse(0.8 <= ratio <= 1.2)
                self.assertAlmostEqual(logq.grad[0, 0].item(), 0.0 if clipped else -ratio * ret)

    def test_clipping(self):
        self.assertAlmostEqual(self.long_term_gradient(1.0, 2.0), -2.0)  # inactive when q equals the mixture
        self.assertEqual(self.long_term_gradient(1.5, 2.0), 0.0)  # already moved far enough
        self.assertAlmostEqual(self.long_term_gradient(1.5, -2.0), 3.0)  # a bad move is still corrected
        self.assertEqual(self.long_term_gradient(0.5, -2.0), 0.0)
        self.assertAlmostEqual(self.long_term_gradient(0.5, 2.0), -1.0)


if __name__ == "__main__":
    unittest.main()
