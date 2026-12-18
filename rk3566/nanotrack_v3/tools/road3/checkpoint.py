"""Bind archived checkpoints to the finished run and exact dataset."""
import json
from pathlib import Path
import re

import yaml

from .io_utils import digest
from .train import check_epochs


def finished(run, root):
    hashes = json.loads((run/"completed.json").read_text())["sha256"]
    required = {"inputs.json", "args.yaml", "results.csv", "weights/best.pt", "weights/last.pt"}
    if not required.issubset(hashes):
        raise ValueError("incomplete training manifest")
    for name, sha in hashes.items():
        if name not in required and not re.fullmatch(r"weights/epoch[0-9]+\.pt", name):
            raise ValueError("unexpected training manifest path")
        if digest(run/name) != sha:
            raise ValueError(f"changed run artifact {name}")
    inputs = json.loads((run/"inputs.json").read_text())
    actual = yaml.safe_load((run/"args.yaml").read_text())
    expected = inputs["params"]
    if (inputs["data_sha256"] != digest(root/"report.json")
            or expected["data"] != str(root/"data.yaml")
            or actual["model"] != inputs["model"]
            or digest(inputs["model"]) != inputs["model_sha256"]
            or actual["save_dir"] != str(run)
            or any(actual[k] != val for k, val in expected.items())):
        raise ValueError("training input, config or dataset changed")
    if inputs.get("resume"):
        parent = Path(inputs["resume"]["source"])
        if (Path(inputs["model"]) != parent/"weights/last.pt"
                or digest(parent/"inputs.json") != inputs["resume"]["inputs_sha256"]):
            raise ValueError("changed resume source")
    audit = json.loads((root/"report.json").read_text())
    for split in ("train", "proxy"):
        if digest(root/f"{split}.jsonl") != audit[split]["sha256"]:
            raise ValueError(f"changed training index {split}")
    check_epochs(run/"results.csv", expected["epochs"])
    return {name[8:]: sha for name, sha in hashes.items() if name.startswith("weights/")}


def verified(path, root, selection=None):
    run = path.parents[1]
    weights = finished(run, root)
    if path != run/"weights"/path.name or path.name not in weights:
        raise ValueError("checkpoint was not recorded at training completion")
    if selection is None:
        if path.name != "best.pt":
            raise ValueError("require explicit selection for a non-default checkpoint")
    else:
        from .select import check_selection
        check_selection(selection, run, root, weights, path.name)
    return weights[path.name]
