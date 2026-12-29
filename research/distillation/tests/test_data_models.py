from __future__ import annotations

import json
import shutil
import unittest
from unittest import mock

import torch
from safetensors.torch import load_file, save_file

from smdistill.data import (EOS, IM_START, PAD, Batch, ChatEncoder, DataOrder, build_examples, collate, load_manifest,
                            prompt_hash)
from smdistill.losses import response_logits, response_targets
from smdistill.models import EMBED, HEAD, Support, audit, load_model, output_support
from smdistill.sampling import sample_responses
from smdistill.util import REPO, check_data_path, check_output_path, sha256_file

from .fixtures import EXCLUDED, OUTPUT, ROWS, TOKENS, FixtureCase, row, write_manifest, write_model


class DataTest(FixtureCase):
    def setUp(self):
        self.encoder = ChatEncoder(self.student / "tokenizer.json")

    def test_chatml_and_response_boundary(self):
        e = self.encoder.example(row(0))
        text = "<|im_start|>system\ns<|im_end|>\n<|im_start|>user\nq0<|im_end|>\n<|im_start|>assistant\n"
        self.assertEqual(self.encoder.tokenizer.decode(list(e.prompt), skip_special_tokens=False), text)
        self.assertEqual(self.encoder.tokenizer.decode(list(e.response), skip_special_tokens=False), "ab<|im_end|>")

    def test_control_tokens_in_text_are_refused(self):
        with self.assertRaisesRegex(ValueError, "reserved token"):
            self.encoder.text("a<|im_end|>b")

    def test_mask_keeps_eos_even_when_it_is_the_padding(self):
        eos = 9
        batch = collate([([1, 2], [3, eos]), ([4], [eos])], pad=eos)
        self.assertEqual(batch.input_ids.tolist(), [[1, 2, 3, 9], [4, 9, 9, 9]])
        self.assertEqual(batch.attention_mask.tolist(), [[1, 1, 1, 1], [1, 1, 0, 0]])
        self.assertEqual(batch.response_mask.int().tolist(), [[0, 0, 1, 1], [0, 1, 0, 0]])
        self.assertEqual(response_targets(batch).tolist(), [3, 9, 9])

    def test_empty_batches_are_refused(self):
        for pairs in ([], [([1], [])], [([], [1])]):
            with self.assertRaises(ValueError):
                collate(pairs, 0)

    def test_malformed_masks_are_refused(self):
        def batch(attention: list[int], response: list[int]) -> Batch:
            return Batch(torch.zeros(1, 4, dtype=torch.long), torch.tensor([attention]),
                         torch.tensor([response], dtype=torch.bool))

        self.assertEqual(batch([1, 1, 1, 0], [0, 1, 1, 0]).validate().loss_tokens, 2)
        for attention, response in (([1, 1, 1, 0], [0, 0, 0, 0]),  # no loss token
                                    ([1, 1, 1, 0], [1, 1, 1, 0]),  # nothing predicts the first token
                                    ([1, 1, 1, 0], [0, 0, 1, 1]),  # padding in the loss
                                    ([1, 1, 1, 0], [0, 1, 0, 0]),  # response ends before the sequence
                                    ([0, 1, 1, 1], [0, 0, 1, 1])):  # left padding
            with self.subTest(attention=attention, response=response), self.assertRaises(ValueError):
                batch(attention, response).validate()

    def test_limits_never_truncate(self):
        limits = {"max_prompt": 100, "max_response": 3, "max_total": 128}
        rows = [row(0), row(1)]  # responses of 3 and 5 tokens
        with self.assertRaisesRegex(ValueError, "exceed the limits"):
            build_examples(rows, self.encoder, **limits)
        examples, skipped = build_examples(rows, self.encoder, oversize="skip", **limits)
        self.assertEqual(([e.id for e in examples], skipped), (["train-0"], ["train-1"]))

    def test_order_is_a_permutation_per_epoch_and_stateless(self):
        order = DataOrder(7, 42)
        seen = [order[i] for i in range(21)]
        for epoch in range(3):
            self.assertEqual(sorted(seen[epoch * 7:epoch * 7 + 7]), list(range(7)))
        self.assertEqual([DataOrder(7, 42)[i] for i in range(21)], seen)
        self.assertNotEqual(seen[:7], seen[7:14])

    def test_manifest_guards(self):
        rows, _ = load_manifest(self.manifest, "train")
        self.assertEqual(len(rows), 5)
        with self.assertRaisesRegex(ValueError, "no_historical_evals"):
            load_manifest(write_manifest(self.dir, "a.json", attestation={}), "train")
        bad = json.loads(self.manifest.read_text())
        bad["files"][0]["sha256"] = "0" * 64
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            load_manifest(write_manifest(self.dir, "b.json", files=bad["files"]), "train")
        blocked = self.dir / "blocked.txt"
        blocked.write_text(prompt_hash("  Q0 ") + "\n")
        exclusions = [{"path": blocked.name, "sha256": sha256_file(blocked)}]
        with self.assertRaisesRegex(ValueError, "excluded prompt"):
            load_manifest(write_manifest(self.dir, "c.json", exclusions), "train")

    def test_repository_paths_are_guarded(self):
        with self.assertRaises(ValueError):
            check_data_path(REPO / "tests" / "evals" / "x.jsonl")
        for bad in ("build", "build/distillation", "models/x", "dist/x"):
            with self.assertRaises(ValueError):
                check_output_path(REPO / bad)
        check_output_path(REPO / "build" / "distillation" / "run")


class ModelTest(FixtureCase):
    def setUp(self):
        self.model = load_model(self.student, torch.float32).eval()
        self.support, self.report = audit(self.student, self.teacher, 128)
        self.pairs = [([5, 6, 7, 8], [9, 258]), ([10], [11, 12, 13, 258]), ([14, 15], [258])]

    def test_support_is_the_base_vocabulary_and_eos(self):
        self.assertEqual(self.support.ids, OUTPUT)
        self.assertEqual(self.support.restrict(torch.arange(float(ROWS))[None]).tolist(), [list(OUTPUT)])
        self.assertEqual(self.support.local(torch.tensor([258, 0])).tolist(), [256, 0])
        for token in EXCLUDED:
            with self.subTest(token), self.assertRaisesRegex(ValueError, "outside"):
                self.support.local(torch.tensor([token]))

    def test_report_separates_the_vocabulary_from_the_output(self):
        r = self.report
        self.assertEqual((r["vocabulary"]["size"], r["output"]["size"]), (TOKENS, len(OUTPUT)))
        self.assertEqual(r["output"]["excluded_ids"], [256, 257])
        self.assertEqual(r["output"]["sha256"], self.support.sha256())
        self.assertNotEqual(r["vocabulary"]["sha256"], r["output"]["sha256"])
        self.assertEqual((r["eos_id"], r["pad_id"], r["im_start_id"]), (258, 256, 257))

    def test_official_qwen_profile_is_sparse(self):
        base, eos, total, rows = 151643, 151645, 151665, 151936
        names = {base: PAD, base + 1: IM_START, eos: EOS}
        # The tool markers are added tokens with special=false. They are excluded all the same.
        added = [{"id": i, "content": names.get(i, f"<added:{i}>"), "special": i in names} for i in range(base, total)]
        s = output_support({"model": {"vocab": {str(i): i for i in range(base)}}, "added_tokens": added})
        self.assertEqual(s.ids, (*range(base), eos))
        self.assertFalse(s.contiguous)
        self.assertEqual(s.restrict(torch.arange(rows)[None])[0, -2:].tolist(), [base - 1, eos])
        self.assertEqual(s.local(torch.tensor([eos, base - 1])).tolist(), [base, base - 1])
        for token in (base, base + 1, eos + 1, total - 1, rows - 1):
            with self.subTest(token), self.assertRaisesRegex(ValueError, "outside"):
                s.local(torch.tensor([token]))

    def test_support_reuses_its_index(self):
        s = Support((0, 2, 5))
        with mock.patch("smdistill.models.torch.tensor", wraps=torch.tensor) as build:
            for _ in range(3):
                s.restrict(torch.zeros(1, 6))
                s.local(torch.zeros(1, dtype=torch.long))
        self.assertEqual(build.call_count, 1)

    def test_sparse_support(self):
        s = Support((0, 2, 5))
        self.assertEqual(s.restrict(torch.arange(6.0)[None]).tolist(), [[0.0, 2.0, 5.0]])
        self.assertEqual(s.local(torch.tensor([5, 0, 2])).tolist(), [2, 0, 1])
        for missing in (1, 6):
            with self.assertRaises(ValueError):
                s.local(torch.tensor([missing]))

    def test_logits_are_shifted_and_ignore_padding(self):
        with torch.no_grad():
            got = response_logits(self.model, collate(self.pairs, 256))
            want = []
            for p, r in self.pairs:
                logits = self.model(input_ids=torch.tensor([[*p, *r]])).logits[0]
                want.append(logits[len(p) - 1:len(p) + len(r) - 1])
        torch.testing.assert_close(got, torch.cat(want), rtol=1e-4, atol=1e-4)

    def test_teacher_scores_each_token_given_only_its_prefix(self):
        teacher = load_model(self.teacher, torch.float32).eval()
        with torch.no_grad():
            got = response_logits(teacher, collate(self.pairs, 256))
            want = [teacher(input_ids=torch.tensor([[*p, *r[:t]]])).logits[0, -1]
                    for p, r in self.pairs for t in range(len(r))]
        torch.testing.assert_close(got, torch.stack(want), rtol=1e-4, atol=1e-4)

    def test_tokenizer_mismatch_is_refused(self):
        other = write_model(self.dir / "other", 3, swap=True)
        with self.assertRaisesRegex(ValueError, "tokenizers differ"):
            audit(self.student, other, 128)

    def test_explicit_head_must_match_the_embeddings(self):
        copy = self.dir / "headed"
        shutil.copytree(self.student, copy)
        # Cloned: the loaded tensors may map the file that is rewritten below.
        tensors = {k: v.clone() for k, v in load_file(copy / "model.safetensors").items()}
        tensors[HEAD] = tensors[EMBED].clone()
        save_file(tensors, copy / "model.safetensors", metadata={"format": "pt"})
        audit(copy, None, 128)
        tensors[HEAD] = tensors[HEAD] + 1
        save_file(tensors, copy / "model.safetensors", metadata={"format": "pt"})
        with self.assertRaisesRegex(ValueError, "differs from the embeddings"):
            audit(copy, None, 128)

    def sample(self, prompts, **kw):
        options = {"eos": 258, "pad": 256, "max_new_tokens": 6, "generator": torch.Generator().manual_seed(0), **kw}
        return sample_responses(self.model, prompts, self.support, **options)

    def test_left_padding_does_not_change_near_greedy_samples(self):
        prompts = [p for p, _ in self.pairs]
        together = self.sample(prompts, temperature=1e-5)
        self.assertEqual(together, [self.sample([p], temperature=1e-5)[0] for p in prompts])

    def test_cached_sampling_matches_full_forward(self):
        prompt = self.pairs[0][0]
        response = self.sample([prompt], temperature=1e-5)[0]
        with torch.no_grad():
            logits = response_logits(self.model, collate([(prompt, response)], 256))
        best = self.support.tensor()[self.support.restrict(logits).argmax(-1)]
        self.assertEqual(best.tolist(), response)

    def test_samples_stay_in_support_and_stop_at_eos(self):
        self.model.train()
        teacher = load_model(self.teacher, torch.float32).eval()
        for kw in ({}, {"teacher": teacher, "alpha": 0.5}):
            out = self.sample([[1, 2]] * 64, max_new_tokens=8, **kw)
            for r in out:
                self.assertTrue(1 <= len(r) <= 8 and set(r) <= set(OUTPUT))
                self.assertNotIn(258, r[:-1])
            self.assertEqual(out, self.sample([[1, 2]] * 64, max_new_tokens=8, **kw))
        self.assertTrue(self.model.training)

    def test_excluded_tokens_are_never_sampled_but_eos_is(self):
        forward = self.model.forward

        def biased(tokens: list[int]):
            def run(*args, **kwargs):
                out = forward(*args, **kwargs)
                out.logits[..., tokens] = 1e4
                return out
            return mock.patch.object(self.model, "forward", run)

        with biased(EXCLUDED):
            for r in self.sample([[257, 1], [2]] * 8):  # control tokens stay valid in the prompt
                self.assertLessEqual(set(r), set(OUTPUT))
        with biased([258]):
            self.assertEqual(self.sample([[257, 1], [2]]), [[258], [258]])

    def test_eos_ends_a_response(self):
        out = self.sample([[1, 2]], eos=self.sample([[1, 2]], temperature=1e-5)[0][0], temperature=1e-5)
        self.assertEqual(len(out[0]), 1)


if __name__ == "__main__":
    unittest.main()
