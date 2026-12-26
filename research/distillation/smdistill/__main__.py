"""python -m smdistill {train,export,prune,audit,manifest,hash-prompts}"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path

os.environ["HF_HUB_OFFLINE"] = "1"  # before transformers is imported
os.environ["TRANSFORMERS_OFFLINE"] = "1"


def main() -> None:
    parser = argparse.ArgumentParser(prog="smdistill")
    commands = parser.add_subparsers(dest="command", required=True)

    train = commands.add_parser("train", help="run D1, D2, D3 or D4 from a JSON config")
    train.add_argument("--config", type=Path, required=True)
    train.add_argument("--resume", action="store_true", help="continue from the latest checkpoint of output_dir")
    train.add_argument("--stop-after", type=int, help="pause once this step is reached")

    export = commands.add_parser("export", help="BF16 safetensors from a checkpoint")
    export.add_argument("--run", type=Path, required=True)
    export.add_argument("--step", type=int)
    export.add_argument("--output", type=Path, required=True)

    prune = commands.add_parser("prune", help="D5: narrow the MLP")
    prune.add_argument("--student", type=Path, required=True)
    prune.add_argument("--manifest", type=Path, required=True)
    prune.add_argument("--width", type=int, required=True)
    prune.add_argument("--output", type=Path, required=True)
    prune.add_argument("--max-prompt-tokens", type=int, default=1792)
    prune.add_argument("--max-response-tokens", type=int, default=256)

    audit = commands.add_parser("audit", help="check tokenizer and configs of a student/teacher pair")
    audit.add_argument("--student", type=Path, required=True)
    audit.add_argument("--teacher", type=Path)
    audit.add_argument("--max-total-tokens", type=int, default=2048)

    manifest = commands.add_parser("manifest", help="describe one JSONL file; attestations start as false")
    manifest.add_argument("--data", type=Path, required=True)
    manifest.add_argument("--split", choices=("train", "calibration"), required=True)
    manifest.add_argument("--source", required=True)
    manifest.add_argument("--license", required=True)
    manifest.add_argument("--exclusions", type=Path, help="output of hash-prompts")
    manifest.add_argument("--output", type=Path, required=True)

    hashes = commands.add_parser("hash-prompts", help='exclusion list from JSONL rows {"prompt": "..."}')
    hashes.add_argument("--input", type=Path, required=True)
    hashes.add_argument("--output", type=Path, required=True)

    args = parser.parse_args()
    from .util import check_data_path, check_pins, sha256_file, write_json_atomic, write_text_atomic

    check_pins()
    if args.command == "train":
        from .config import Config
        from .train import Trainer

        trainer = Trainer(Config.from_file(args.config), resume=args.resume)
        reason = trainer.run(args.stop_after)
        print(f"step {trainer.step}, stopped by {reason}: {trainer.run_dir}")
    elif args.command == "export":
        from .export import export_run

        print(export_run(args.run.resolve(), args.output, args.step))
    elif args.command == "prune":
        from .prune import prune_run

        print(prune_run(args.student, args.manifest, args.output, args.width, max_prompt=args.max_prompt_tokens,
                        max_response=args.max_response_tokens))
    elif args.command == "audit":
        from .models import audit as run_audit

        _, report = run_audit(args.student, args.teacher, args.max_total_tokens)
        print(json.dumps(report, indent=2, ensure_ascii=False))
    elif args.command == "manifest":
        from .data import ATTESTATIONS, read_jsonl, validate_row

        output, data = check_data_path(args.output), check_data_path(args.data)
        if output.exists():
            raise FileExistsError(output)
        rows = [validate_row(r, f"{data} row {i}") for i, r in enumerate(read_jsonl(data), 1)]

        def entry(path: Path) -> dict:
            return {"path": os.path.relpath(path, output.parent), "sha256": sha256_file(path)}

        write_json_atomic(output, {
            "schema": 1, "attestation": dict.fromkeys(ATTESTATIONS, False),
            "files": [{**entry(data), "rows": len(rows), "split": args.split, "source": args.source,
                       "license": args.license}],
            "exclusions": [entry(check_data_path(args.exclusions))] if args.exclusions else []})
        print(f"{output}: review it and set the attestations to true")
    else:
        from .data import prompt_hash, read_jsonl

        # Only hashes leave this command, so the historical evals may be its input.
        output = check_data_path(args.output)
        if output.exists():
            raise FileExistsError(output)
        write_text_atomic(output, "".join(f"{h}\n" for h in sorted({prompt_hash(r["prompt"])
                                                                   for r in read_jsonl(args.input)})))
        print(output)


if __name__ == "__main__":
    main()
