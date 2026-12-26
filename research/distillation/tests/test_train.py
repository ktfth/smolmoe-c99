from __future__ import annotations

import dataclasses
import json
import os
import unittest
from unittest import mock

import torch
from safetensors import safe_open

from smdistill import train as train_module
from smdistill.checkpoint import load_checkpoint, save_checkpoint
from smdistill.config import Config
from smdistill.data import ChatEncoder, build_examples, load_manifest
from smdistill.export import export_model, export_run
from smdistill.models import HEAD, audit, load_model
from smdistill.prune import channel_importance, prune_mlp, prune_run
from smdistill.train import Trainer
from smdistill.util import MODULE, read_json

from .fixtures import EXCLUDED, FixtureCase


def snapshot(model) -> dict[str, torch.Tensor]:
    return {k: v.detach().clone() for k, v in model.state_dict().items()}


def metrics(trainer: Trainer) -> list[dict]:
    rows = [json.loads(line) for line in trainer.metrics_path.read_text().splitlines()]
    return [{k: v for k, v in r.items() if "seconds" not in k and k != "peak_rss_bytes"} for r in rows]


class TrainTest(FixtureCase):
    def assertSameState(self, a: dict, b: dict) -> None:
        self.assertEqual(a.keys(), b.keys())
        for name in a:
            self.assertTrue(torch.equal(a[name], b[name]), name)

    def test_every_arm_updates_only_the_student(self):
        for arm in ("sft", "fkl", "gkd", "minillm"):
            with self.subTest(arm):
                t = Trainer(self.config(arm, arm, grad_accum=2, gradient_checkpointing=arm == "gkd"))
                student, teacher = snapshot(t.student), snapshot(t.teacher) if t.teacher else {}
                self.assertEqual(t.run(), "max_steps")
                self.assertFalse(torch.equal(student[HEAD], t.student.lm_head.weight))
                self.assertIs(t.student.lm_head.weight, t.student.model.embed_tokens.weight)
                if t.teacher:
                    self.assertSameState(teacher, snapshot(t.teacher))
                    self.assertTrue(all(not p.requires_grad and p.grad is None for p in t.teacher.parameters()))
                rows = metrics(t)
                self.assertEqual([r["step"] for r in rows], [1, 2, 3, 4])
                self.assertEqual({r["live"] for r in rows}, {arm in ("gkd", "minillm")})
                self.assertEqual(rows[-1]["totals"]["generated_tokens"] > 0, arm in ("gkd", "minillm"))
                run = read_json(t.run_dir / "run.json")
                self.assertEqual(bool(run["adaptations"]), arm == "minillm")

    def test_no_arm_sees_the_excluded_logits(self):
        compute = train_module.response_logits

        def biased(model, batch):
            logits = compute(model, batch).clone()
            logits[:, EXCLUDED] += 1e4
            return logits

        for arm in ("sft", "fkl", "gkd", "minillm"):
            with self.subTest(arm), torch.no_grad():
                t = Trainer(self.config(arm, arm))
                micro = t._prepare()[0][0]
                want, _ = t._loss_sum(micro)
                micro.stats = None
                with mock.patch.object(train_module, "response_logits", biased):
                    got, outside = t._loss_sum(micro)
                self.assertTrue(torch.equal(got, want))
                self.assertAlmostEqual(outside, sum(micro.lengths), places=4)

    def test_resume_is_identical_to_an_uninterrupted_run(self):
        for arm, extra in (("sft", {}), ("fkl", {}), ("gkd", {"gkd_lambda": 0.5}),
                           ("minillm", {"updates_per_sample": 2, "save_every": 2})):
            with self.subTest(arm):
                options = {"max_steps": 6, "warmup_steps": 3, "save_every": 100, **extra}
                whole = Trainer(self.config(arm, f"{arm}-whole", **options))
                whole.run()
                cfg = self.config(arm, f"{arm}-split", **options)
                self.assertEqual(Trainer(cfg).run(stop_after=2), "stop_after")
                torch.manual_seed(999)
                resumed = Trainer(cfg, resume=True)
                self.assertEqual(resumed.step, 2)
                self.assertEqual(resumed.run(), "max_steps")
                self.assertSameState(snapshot(whole.student), snapshot(resumed.student))
                self.assertEqual(metrics(whole), metrics(resumed))
                self.assertEqual(whole.cursor, resumed.cursor)
                for a, b in zip(whole._rng_state().values(), resumed._rng_state().values()):
                    self.assertTrue(torch.equal(a, b))

    def test_resume_refuses_a_changed_identity_and_corruption(self):
        cfg = self.config("sft", "run", max_steps=2)
        Trainer(cfg).run()
        with self.assertRaises(FileExistsError):
            Trainer(cfg)
        with self.assertRaisesRegex(ValueError, "config changed"):
            Trainer(dataclasses.replace(cfg, lr=0.5), resume=True)
        state = next(self.dir.glob(f"runs/{self.id()}/run/checkpoints/step-*/state.pt"))
        state.write_bytes(state.read_bytes()[:-1])
        with self.assertRaisesRegex(ValueError, "corrupt"):
            Trainer(cfg, resume=True)

    def test_resume_refuses_other_code_versions_or_model_files(self):
        cfg = self.config("sft", "run", max_steps=2)
        Trainer(cfg).run(stop_after=1)
        for name, value in (("code_sha256", "0" * 64), ("versions", {"torch": "0"})):
            with self.subTest(name), mock.patch.object(train_module, name, return_value=value), \
                    self.assertRaisesRegex(ValueError, f"{name} changed"):
                Trainer(cfg, resume=True)
        for name in ("generation_config.json", "tokenizer_config.json"):
            path = self.student / name
            before = path.read_bytes() if path.exists() else None
            path.write_text('{"changed": true}', encoding="utf-8")
            try:
                with self.subTest(name), self.assertRaisesRegex(ValueError, "student_files changed"):
                    Trainer(cfg, resume=True)
            finally:
                path.unlink() if before is None else path.write_bytes(before)
        self.assertEqual(Trainer(cfg, resume=True).run(), "max_steps")

    def test_resume_after_an_interruption_right_after_the_rename(self):
        options = {"max_steps": 3, "save_every": 100}
        whole = Trainer(self.config("sft", "whole", **options))
        whole.run()
        cfg = self.config("sft", "split", **options)
        Trainer(cfg).run(stop_after=1)
        interrupted = Trainer(cfg, resume=True)
        rename = os.rename

        def rename_then_die(source, target):
            rename(source, target)
            raise KeyboardInterrupt

        with mock.patch("smdistill.checkpoint.os.rename", rename_then_die), self.assertRaises(KeyboardInterrupt):
            interrupted.run(stop_after=2)
        # A stale pointer, as older versions left behind, has no say.
        (interrupted.run_dir / "checkpoints" / "LATEST").write_text("step-00000001\n", encoding="utf-8")
        resumed = Trainer(cfg, resume=True)
        self.assertEqual(resumed.step, 2)
        self.assertEqual(resumed.run(), "max_steps")
        self.assertSameState(snapshot(whole.student), snapshot(resumed.student))
        self.assertEqual(metrics(whole), metrics(resumed))

    def test_the_highest_published_step_is_loaded_or_refused(self):
        run = self.dir / self.id()
        with self.assertRaisesRegex(FileNotFoundError, "no checkpoint to load"):
            load_checkpoint(run)
        for step in (99999999, 100000000):  # the names do not sort like the steps
            save_checkpoint(run, step, {"step": step}, {}, 0)
        for name in (".tmp-step-200000000-x", "step-0200000000", "step-notes"):
            (run / "checkpoints" / name).mkdir()
        state, meta = load_checkpoint(run)
        self.assertEqual((state["step"], meta["step"]), (100000000, 100000000))
        path = run / "checkpoints" / "step-100000000" / "state.pt"
        path.write_bytes(path.read_bytes()[:-1])
        with self.assertRaisesRegex(ValueError, "corrupt"):
            load_checkpoint(run)
        self.assertEqual(load_checkpoint(run, 99999999)[0]["step"], 99999999)
        path.unlink()
        with self.assertRaises(FileNotFoundError):
            load_checkpoint(run)
        with self.assertRaisesRegex(FileNotFoundError, "no such checkpoint"):
            load_checkpoint(run, 9)

    def test_saving_removes_only_its_own_directories(self):
        run = self.dir / self.id()
        others = [run / "checkpoints" / n for n in (".tmp-step-00000001", ".tmp-step-00000001-x", "step-notes")]
        for other in others:
            other.mkdir(parents=True)
            (other / "keep").write_text("x")
        with mock.patch("smdistill.checkpoint.torch.save", side_effect=OSError("disk full")), \
                self.assertRaisesRegex(OSError, "disk full"):
            save_checkpoint(run, 1, {}, {}, 1)
        self.assertEqual(sorted((run / "checkpoints").iterdir()), sorted(others))
        for step in (1, 2):
            save_checkpoint(run, step, {}, {}, 1)
        self.assertEqual({p.name for p in (run / "checkpoints").iterdir()},
                         {"step-00000002",*(p.name for p in others)})
        self.assertTrue(all((other / "keep").exists() for other in others))

    def test_rollout_and_teacher_times_are_logged(self):
        for arm, extra in (("sft", {}), ("fkl", {}), ("gkd", {}), ("minillm", {"updates_per_sample": 2})):
            with self.subTest(arm):
                t = Trainer(self.config(arm, arm, max_steps=2, **extra))
                t.run()
                first, second = (json.loads(line) for line in t.metrics_path.read_text().splitlines())
                self.assertEqual(first["rollout_seconds"] > 0, arm in ("gkd", "minillm"))
                self.assertEqual(first["teacher_sampling_seconds"] > 0, arm == "minillm")
                self.assertEqual(first["teacher_loss_seconds"] > 0, arm != "sft")
                self.assertLessEqual(first["teacher_sampling_seconds"], first["rollout_seconds"])
                self.assertLessEqual(first["rollout_seconds"] + first["teacher_loss_seconds"], first["seconds"])
                if arm == "minillm":  # the second update reuses the sample
                    self.assertEqual(second["rollout_seconds"], 0)
                self.assertAlmostEqual(second["seconds_total"]["step"], first["seconds"] + second["seconds"])
                self.assertEqual(read_json(t.run_dir / "status.json")["seconds_total"], second["seconds_total"])

    def test_update_refuses_a_wrong_token_count(self):
        t = Trainer(self.config("sft", "run"))
        micros, counts = t._prepare()
        for wrong in (0, counts["loss_tokens"] + 1):
            with self.subTest(wrong), self.assertRaisesRegex(ValueError, "cannot be divided"):
                t._update(micros, wrong)
        self.assertEqual(t.step, 0)

    def test_gkd_with_lambda_zero_is_forward_kl(self):
        d2 = Trainer(self.config("fkl", "d2"))
        d4 = Trainer(self.config("gkd", "d4", gkd_lambda=0.0))
        d2.run()
        d4.run()
        self.assertSameState(snapshot(d2.student), snapshot(d4.student))
        self.assertEqual([r["loss"] for r in metrics(d2)], [r["loss"] for r in metrics(d4)])

    def test_gkd_draws_once_per_step_and_samples_from_the_current_student(self):
        t = Trainer(self.config("gkd", "run", gkd_lambda=0.5, max_steps=12, grad_accum=2))
        weights = []

        def spy(student, *args, **kwargs):
            self.assertIs(student, t.student)
            weights.append(student.lm_head.weight.detach().clone())
            return sample(student, *args, **kwargs)

        sample = train_module.sample_responses
        with mock.patch.object(train_module, "sample_responses", spy):
            t.run()
        live = [r["live"] for r in metrics(t)]
        self.assertEqual(set(live), {True, False})
        self.assertEqual(len(weights), 2 * sum(live))
        for i in range(0, len(weights), 2):
            self.assertTrue(torch.equal(weights[i], weights[i + 1]))  # same student within a step
            if i:
                self.assertFalse(torch.equal(weights[i], weights[i - 1]))

    def test_accumulation_matches_one_large_batch(self):
        big = Trainer(self.config("sft", "big", batch_size=4, max_steps=1))
        small = Trainer(self.config("sft", "small", batch_size=1, grad_accum=4, max_steps=1))
        big.run()
        small.run()
        a, b = metrics(big)[0], metrics(small)[0]
        self.assertAlmostEqual(a["loss"], b["loss"], places=4)
        self.assertAlmostEqual(a["grad_norm"] / b["grad_norm"], 1.0, places=3)

    def test_token_budget_stops_before_the_step_that_exceeds_it(self):
        t = Trainer(self.config("minillm", "run", max_steps=50, max_loss_tokens=30))
        self.assertEqual(t.run(), "max_loss_tokens")
        self.assertTrue(0 < t.totals["loss_tokens"] <= 30)
        self.assertEqual(t.cursor, t.step * 2)

    def test_small_batch_overfits(self):
        for arm in ("sft", "fkl"):
            with self.subTest(arm):
                t = Trainer(self.config(arm, arm, batch_size=5, max_steps=60, lr=3e-3))
                t.run()
                losses = [r["loss"] for r in metrics(t)]
                self.assertLess(losses[-1], losses[0] * 0.5)

    def test_config_is_strict(self):
        base = {"arm": "sft", "student": "student", "data_manifest": "m", "output_dir": "o", "max_steps": 1}
        for bad in ({"typo": 1}, {"max_steps": 1.5}, {"max_steps": True}, {"teacher": "t"}, {"arm": "fkl"},
                    {"max_total_tokens": 100}, {"gkd_lambda": 2.0}, {"updates_per_sample": 2}):
            with self.subTest(bad), self.assertRaises(ValueError):
                Config.from_dict({**base, **bad}, self.dir)

    def test_pilot_configs_are_explicit_comparable_and_within_the_protocol(self):
        paths = sorted((MODULE / "configs").glob("*.json"))
        self.assertEqual(len(paths), 4)
        shared = []
        for path in paths:
            with self.subTest(path.name):
                self.assertEqual(set(read_json(path)), {f.name for f in dataclasses.fields(Config)})
                c = Config.from_file(path)
                self.assertLessEqual(c.max_steps, 8)
                self.assertEqual((c.max_prompt_tokens, c.max_response_tokens, c.max_total_tokens), (192, 64, 256))
                self.assertEqual((c.batch_size, c.grad_accum, c.seed), (1, 1, 42))
                self.assertEqual(c.max_loss_tokens, c.max_steps * c.max_response_tokens)
                shared.append({k: v for k, v in c.to_dict().items() if k not in ("arm", "teacher", "output_dir")})
        self.assertTrue(all(s == shared[0] for s in shared))


class ExportPruneTest(FixtureCase):
    def test_export_is_bf16_tied_and_reloadable(self):
        t = Trainer(self.config("sft", "run", max_steps=2))
        t.run()
        out = export_run(t.run_dir, self.dir / "exported")
        with safe_open(str(out / "model.safetensors"), framework="pt") as f:
            self.assertNotIn(HEAD, f.keys())
            self.assertEqual({f.get_slice(k).get_dtype() for k in f.keys()}, {"BF16"})
        self.assertEqual((out / "tokenizer.json").read_bytes(), (self.student / "tokenizer.json").read_bytes())
        config = read_json(out / "config.json")
        self.assertEqual((config["torch_dtype"], config["tie_word_embeddings"]), ("bfloat16", True))
        manifest = read_json(out / "export-manifest.json")
        self.assertEqual((manifest["parent"]["step"], manifest["parent"]["arm"]), (2, "sft"))
        self.assertIn("model.safetensors", manifest["output_files"])
        reloaded = load_model(out, torch.float32)
        for name, value in t.student.state_dict().items():
            self.assertTrue(torch.equal(reloaded.state_dict()[name], value.to(torch.bfloat16).float()), name)
        with self.assertRaises(FileExistsError):
            export_run(t.run_dir, out)

    def test_failed_export_publishes_nothing(self):
        model = load_model(self.student, torch.float32)
        with torch.no_grad():
            model.model.norm.weight[0] = float("nan")
        with self.assertRaisesRegex(ValueError, "not finite"):
            export_model(model, self.student, self.dir / "broken", {})
        self.assertEqual(list(self.dir.glob("*broken*")), [])

    def test_export_removes_only_its_own_directory(self):
        model = load_model(self.student, torch.float32)
        old = self.dir / ".tmp-late"
        old.mkdir()
        (old / "keep").write_text("x")
        with mock.patch("smdistill.export.load_model", side_effect=RuntimeError("late")), \
                self.assertRaisesRegex(RuntimeError, "late"):
            export_model(model, self.student, self.dir / "late", {})
        self.assertEqual(list(self.dir.glob("*late*")), [old])
        export_model(model, self.student, self.dir / "late", {})
        self.assertEqual({p.name for p in self.dir.glob("*late*")}, {".tmp-late", "late"})
        self.assertTrue((old / "keep").exists())

    def test_pruning_dead_channels_keeps_the_function(self):
        model = load_model(self.student, torch.float32).eval()
        dead = list(range(1, 64, 2))
        with torch.no_grad():
            for layer in model.model.layers:
                layer.mlp.gate_proj.weight[dead] = 0
        rows, _ = load_manifest(self.manifest, "calibration")
        examples, _ = build_examples(rows, ChatEncoder(self.student / "tokenizer.json"), max_prompt=100,
                                     max_response=6, max_total=128)
        ids = torch.tensor([[1, 2, 3, 4]])
        with torch.no_grad():
            before = model(input_ids=ids).logits
            kept = prune_mlp(model, channel_importance(model, examples), 32)
            after = model(input_ids=ids).logits
        self.assertEqual(kept, [list(range(0, 64, 2))] * 2)
        torch.testing.assert_close(after, before, rtol=1e-4, atol=1e-4)
        for layer in model.model.layers:
            self.assertEqual(layer.mlp.gate_proj.weight.shape, (32, 32))
            self.assertEqual(layer.mlp.up_proj.weight.shape, (32, 32))
            self.assertEqual(layer.mlp.down_proj.weight.shape, (32, 32))

    def test_prune_then_recover_with_forward_kl(self):
        out = prune_run(self.student, self.manifest, self.dir / "pruned", 32, max_prompt=100, max_response=6)
        self.assertEqual(read_json(out / "config.json")["intermediate_size"], 32)
        audit(out, self.student, 128)
        t = Trainer(self.config("fkl", "recovery", student="pruned", teacher="student", max_steps=2))
        self.assertEqual(t.student.config.intermediate_size, 32)
        self.assertEqual(t.teacher.config.intermediate_size, 64)
        t.run()
        final = export_run(t.run_dir, self.dir / "recovered")
        self.assertEqual(load_model(final, torch.bfloat16).config.intermediate_size, 32)
        with self.assertRaisesRegex(ValueError, "multiple"):
            prune_run(self.student, self.manifest, self.dir / "odd", 33, max_prompt=100, max_response=6)


if __name__ == "__main__":
    unittest.main()
