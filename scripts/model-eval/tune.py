"""
How well a model links the notes of topics.txt, compared the way backend/src/semantic_index.cpp does it.
Settings are chosen on the groups without a star and checked on the ones with it.

    pip install onnxruntime "tokenizers<1" numpy
    python scripts/model-eval/tune.py models/multilingual-e5-small-q8
"""
import json
import pathlib
import re
import sys

import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer

HERE = pathlib.Path(__file__).resolve().parent
MODEL = pathlib.Path(sys.argv[1])
CFG = json.loads((MODEL / "synapse.json").read_text())
MAX_LINKS, MAX_VAULT_SHARE = 6, 0.6

notes = []  # [group, title, text]
for line in (HERE / "topics.txt").read_text(encoding="utf-8").splitlines():
    if line.startswith("## "):
        group = line[3:].strip()
    elif line.startswith("@ "):
        notes.append([group, line[2:].strip(), ""])
    elif not line.startswith("# "):
        notes[-1][2] += line + "\n"
source = (HERE.parents[1] / "backend/src/semantic_index.cpp").read_text(encoding="utf-8")
background = [json.loads(f'"{s}"') for s in re.findall(r'^    "(.*)",$', source, re.M)]

tok = Tokenizer.from_file(str(MODEL / "tokenizer.json"))
tok.no_truncation()
sess = ort.InferenceSession(str(MODEL / "model.onnx"), providers=["CPUExecutionProvider"])


def unit(m):
    return m / np.linalg.norm(m, axis=-1, keepdims=True)


def embed(text):
    ids = tok.encode(CFG.get("prefix", "") + text).ids
    size, total = CFG["max_tokens"] - 2, 0
    for i in range(0, max(1, len(ids) - 2), size):
        a = np.array([ids[:1] + ids[1:-1][i:i + size] + ids[-1:]])
        feed = {n.name: a if n.name == "input_ids" else np.ones_like(a) if n.name == "attention_mask" else np.zeros_like(a) for n in sess.get_inputs()}
        h = sess.run(None, feed)[0][0]
        total = total + unit(h if h.ndim == 1 else h.mean(0))
    return unit(total)


V = np.array([embed(f"{t}\n{x}") for _, t, x in notes])
B = np.array([embed(b) for b in background])
same = np.array([[a[0] == b[0] for b in notes] for a in notes])
check = np.array([n[0].endswith("*") for n in notes])


def compare(centre, language):
    if not centre:
        return V @ V.T
    share = min(MAX_VAULT_SHARE, len(V) / (len(V) + len(B)))
    x = V - share * V.mean(0) - (1 - share) * B.mean(0)
    if language:
        d = np.linalg.svd(B - B.mean(0), full_matrices=False)[2][:1]
        x = x - x @ d.T @ d
    return unit(x) @ unit(x).T


def links(s, threshold, which):
    right = wrong = possible = 0
    for a in np.flatnonzero(which):
        best = [b for b in np.argsort(-s[a]) if b != a and s[a, b] >= threshold][:MAX_LINKS]
        right += sum(same[a, b] for b in best)
        wrong += sum(not same[a, b] for b in best)
        possible += same[a].sum() - 1
    return right / max(1, right + wrong), right / possible


print(f"{len(notes)} notes; precision / recall of the links, chosen on | checked on")
for name, args in {"as they are": (False, False), "centred": (True, False), "centred, without language": (True, True)}.items():
    s = compare(*args)
    print(name)
    for th in (0.84, 0.86, 0.88) if not args[0] and CFG.get("link_threshold", 0) > 0.6 else (0.25, 0.3, 0.35, 0.4, 0.45):
        print(f"  {th:.2f}  " + " | ".join("%.2f / %.2f" % links(s, th, w) for w in (~check, check)))
