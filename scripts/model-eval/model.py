"""What the scripts here share: running a model the way backend/src/embedder.cpp does, and reading the labelled notes."""
import json
import pathlib
import re

import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer

HERE = pathlib.Path(__file__).resolve().parent
SRC = HERE.parents[1] / "backend/src"


def unit(m):
    return m / np.maximum(1e-9, np.linalg.norm(m, axis=-1, keepdims=True))


def background():
    source = (SRC / "semantic_index.cpp").read_text(encoding="utf-8")
    return [json.loads(f'"{s}"') for s in re.findall(r'^    "(.*)",$', source, re.M)]


def labelled(name):
    notes = []  # [group, title, text]
    for line in (HERE / name).read_text(encoding="utf-8").splitlines():
        if line.startswith("## "):
            group = line[3:].strip()
        elif line.startswith("@ "):
            notes.append([group, line[2:].strip(), ""])
        elif not line.startswith("# "):
            notes[-1][2] += line + "\n"
    return notes


def passages(text, target=900, least=250):
    """Roughly what backend/src/passages.cpp makes of a note without headings."""
    out = [""]
    for line in text.split("\n"):
        for s in re.split(r"(?<=[.;]) ", line) if len(line) > target else [line]:
            if len(out[-1]) > least and len(out[-1]) + len(s) > target:
                out.append("")
            out[-1] += ("\n" if out[-1] else "") + s
    return [p for p in out if p.strip()] or [""]


class Model:
    def __init__(self, path):
        path = pathlib.Path(path)
        self.name = path.absolute().name
        self.cfg = json.loads((path / "synapse.json").read_text())
        self.tok = Tokenizer.from_file(str(path / "tokenizer.json"))
        self.tok.no_truncation()
        self.sess = ort.InferenceSession(str(path / "model.onnx"), providers=["CPUExecutionProvider"])

    def embed(self, text):
        ids = self.tok.encode(self.cfg.get("prefix", "") + text).ids
        size, total = self.cfg["max_tokens"] - 2, 0
        for i in range(0, max(1, len(ids) - 2), size)[: self.cfg.get("max_windows", 8)]:
            a = np.array([ids[:1] + ids[1:-1][i:i + size] + ids[-1:]])
            feed = {n.name: a if n.name == "input_ids" else np.ones_like(a) if n.name == "attention_mask" else np.zeros_like(a) for n in self.sess.get_inputs()}
            h = self.sess.run(None, feed)[0][0]
            total = total + unit(h if h.ndim == 1 else h.mean(0))
        return unit(total)


def language_of(b):
    """The direction in which the background texts differ most."""
    return np.linalg.svd(b - b.mean(0), full_matrices=False)[2][:1]


def place(x, centre, language=None, damp=None):
    x = x - centre
    if language is not None:
        x = x - x @ language.T @ language
    if damp is not None:
        x = unit(x)
        x = x - x @ damp.T @ damp
    return unit(x)
