"""
How well a model finds the notes of topics.txt and holdout.txt that are about the same thing, compared the way
backend/src/similar_notes.cpp does it. Settings are chosen on the groups without a star and checked on the others;
holdout.txt is only for checking, never choose anything by it.

    pip install onnxruntime "tokenizers<1" numpy
    python scripts/model-eval/tune.py models/multilingual-e5-small-q8
"""
import base64
import re
import sys

import numpy as np

from model import SRC, Model, background, labelled, language_of, passages, place, unit

MAX_LINKS, MAX_VAULT_SHARE = 6, 0.6
model = Model(sys.argv[1])
b = np.array([model.embed(x) for x in background()])
language = language_of(b) if model.cfg.get("remove_language") else None


def directions():
    entry = re.search(re.escape(f'"{model.name}"') + r", ([\d.]+)f, (\d+), ([\d.e-]+)f,((?:\s+\"[^\"]+\")+)", (SRC / "note_model.cpp").read_text(encoding="utf-8"))
    if not entry:
        return None, None
    data = base64.b64decode("".join(re.findall('"(.+)"', entry[4])))
    return np.frombuffer(data, np.int8).reshape(-1, int(entry[2])) * float(entry[3]), float(entry[1])


def closeness(x, own):
    """Every passage of one note with the closest one of the other, averaged over both notes."""
    s, starts = x @ x.T, np.flatnonzero(np.r_[True, own[1:] != own[:-1]])
    best = np.maximum.reduceat(s, starts, axis=1)  # passage × note
    mean = np.add.reduceat(best, starts, axis=0) / np.bincount(own)[:, None]
    return (mean + mean.T) / 2


def links(s, same, threshold, which):
    right = wrong = possible = 0
    for a in np.flatnonzero(which):
        best = [o for o in np.argsort(-s[a]) if o != a and s[a, o] >= threshold][:MAX_LINKS]
        right += sum(same[a, o] for o in best)
        wrong += sum(not same[a, o] for o in best)
        possible += same[a].sum() - 1
    return right / max(1, right + wrong), right / max(1, possible)


damp, threshold = directions()
print("precision / recall of the similar notes; the threshold of the app:", threshold or model.cfg.get("centred_threshold"))
for file in ("topics.txt", "holdout.txt"):
    notes = labelled(file)
    whole = np.array([model.embed(f"{t}\n{x}") for _, t, x in notes])
    parts, own = [], []
    for i, (_, t, x) in enumerate(notes):
        cut = passages(x)
        parts += [model.embed(f"{t}\n{p}") for p in cut] if len(cut) > 1 else [whole[i]]
        own += [i] * len(cut)
    parts, own = np.array(parts), np.array(own)
    share = min(MAX_VAULT_SHARE, len(whole) / (len(whole) + len(b)))
    centre = share * whole.mean(0) + (1 - share) * b.mean(0)
    same = np.array([[p[0] == q[0] for q in notes] for p in notes])
    star = np.array([n[0].endswith("*") for n in notes])
    print(f"{file}: {len(notes)} notes, chosen on | checked on")
    each = np.arange(len(notes))
    for name, s in {
        "whole notes": closeness(place(whole, centre, language), each),
        "passages": closeness(place(parts, centre, language), own),
        "passages, directions": closeness(place(parts, centre, language, damp), own),
    }.items():
        print(" ", name)
        for th in (0.2, 0.22, 0.24, 0.26, 0.28, 0.3, 0.33, 0.36, 0.38, 0.4):
            print(f"    {th:.2f}  " + " | ".join("%.2f / %.2f" % links(s, same, th, w) for w in (~star, star) if w.any()))
