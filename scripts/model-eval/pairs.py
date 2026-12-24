"""
How many of the notes that belong together a model finds, compared the way backend/src/similar_notes.cpp does it.
The notes are in vault.txt (made up, two halves with different subjects), topics.txt and holdout.txt. A threshold is chosen on
"tuning" and "topics" only; "check" and "holdout" are there to see whether it holds for subjects nobody looked at.

    pip install onnxruntime "tokenizers<1" numpy
    python scripts/model-eval/pairs.py models/multilingual-e5-small-q8 [threshold …]

right, wrong: notes shown beside a note (at most 8 each), wrong of them "far": not even of a related subject. In brackets: the 95 %
interval if the subjects were drawn again (bootstrap over groups).
"""
import base64
import re
import sys

import numpy as np

from model import SRC, Model, background, labelled, language_of, passages, place, unit

SHOWN, MAX_VAULT_SHARE, CROWD_SHARE = 8, .6, .5


def known(name):
    """threshold and matrix, from the source of the app"""
    source, data = ((SRC / f).read_text(encoding="utf-8") for f in ("note_model.cpp", "note_model_data.hpp"))
    e = re.search(re.escape(f'{{"{name}"') + r", ([\d.]+)f, (\d+), ([\d.e-]+)f, (\w+), ([\d.e-]+)f?, (\w+|\{\})\}", source)
    if not e:
        return None, None

    def rows(array, scale):
        lines = re.findall(r'"(.+)"', re.search(rf"\b{array}\[\] = \{{(.*?)\}};", data, re.S)[1])
        return np.array([np.frombuffer(base64.b64decode(x), np.int8) for x in lines]) * float(scale)
    first = rows(e[4], e[3])
    return float(e[1]), first.T @ (rows(e[6], e[5]) if e[6] != "{}" else -first)


def closeness(x, own):
    """Every passage of one note with the closest one of the other, averaged over both notes."""
    s, starts = x @ x.T, np.flatnonzero(np.r_[True, own[1:] != own[:-1]])
    best = np.maximum.reduceat(s, starts, axis=1)  # passage × note
    mean = np.add.reduceat(best, starts, axis=0) / np.bincount(own)[:, None]
    return (mean + mean.T) / 2


def crowd(s):
    near = -np.sort(-np.where(np.eye(len(s), dtype=bool), -9, s), axis=1)[:, 8:16]
    near = np.where(near > -9, near, 0)
    return np.maximum(0, near.sum(1) / 8)


class Vault:
    def __init__(self, notes, model, language, matrix, b):
        group = np.array([n[0] for n in notes])
        area = np.array([g.split("|")[-1].strip() for g in group])
        self.same, self.near, self.group = group[:, None] == group, area[:, None] == area, group
        whole, parts, own = np.array([model.embed(f"{t}\n{x}") for _, t, x in notes]), [], []
        for i, (_, t, x) in enumerate(notes):
            cut = passages(x)
            parts += [model.embed(f"{t}\n{p}") for p in cut] if len(cut) > 1 else [whole[i]]
            own += [i] * len(cut)
        share = min(MAX_VAULT_SHARE, len(whole) / (len(whole) + len(b)))
        centre = share * whole.mean(0) + (1 - share) * b.mean(0)
        whole, parts = place(whole, centre, language), place(np.array(parts), centre, language)
        self.score = closeness(parts, np.array(own))
        if matrix is not None:
            whole, parts = unit(whole + whole @ matrix), unit(parts + parts @ matrix)
            c = crowd(whole @ whole.T)
            self.score = closeness(parts, np.array(own)) - CROWD_SHARE * (c[:, None] + c) / 2
        np.fill_diagonal(self.score, -9)

    def shown(self, threshold):
        out = np.zeros_like(self.same)
        for a, s in enumerate(self.score):
            best = np.argsort(-s)[:SHOWN]
            out[a, best[s[best] >= threshold]] = True
        return out

    def report(self, threshold):
        out = self.shown(threshold)
        right, wrong, far = out & self.same, out & ~self.same, out & ~self.near
        r = np.random.default_rng(0)
        per = np.array([[right[self.group == g].sum(), out[self.group == g].sum()] for g in np.unique(self.group)])
        again = per[r.integers(0, len(per), (2000, len(per)))].sum(1)
        low, high = np.percentile(again[:, 0] / np.maximum(1, again[:, 1]), [2.5, 97.5])
        possible = self.same.sum() - len(self.same)
        return (f"{right.sum():4d} right {wrong.sum():4d} wrong ({far.sum()} far)  precision {right.sum() / max(1, out.sum()):.2f} "
                f"({low:.2f}–{high:.2f})  found {right.sum() / possible:.2f}")


def main():
    model = Model(sys.argv[1])
    b = np.array([model.embed(x) for x in background()])
    threshold, matrix = known(model.name)
    thresholds = [float(a) for a in sys.argv[2:]] or [threshold or model.cfg.get("centred_threshold")]
    made_up = labelled("vault.txt")
    files = {"tuning": [n for n in made_up if not n[0].endswith("*")], "topics": labelled("topics.txt"),
             "check": [n for n in made_up if n[0].endswith("*")], "holdout": labelled("holdout.txt")}
    for name, notes in files.items():
        if len(thresholds) > 1 and name in ("check", "holdout"):
            continue  # nothing is chosen by them
        v = Vault(notes, model, language_of(b) if model.cfg.get("remove_language") else None, matrix, b)
        print(f"{name}: {len(notes)} notes, {(v.same.sum() - len(notes)) // 2} pairs")
        for t in thresholds:
            print(f"  {t:.2f}  {v.report(t)}")


if __name__ == "__main__":
    main()
