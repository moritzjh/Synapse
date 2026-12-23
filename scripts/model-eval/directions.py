"""
Writes the entry of a model for backend/src/note_model.cpp: the directions in which the title and the text of articles about
one subject differ. They say little about the topic, so notes are compared with less weight on them.
The articles come from the Wikipedia dump at huggingface.co/datasets/wikimedia/wikipedia; only the numbers end up in the app.

    pip install onnxruntime "tokenizers<1" numpy pyarrow
    curl -L -o wiki/de.parquet     …/resolve/main/20231101.de/train-00000-of-00020.parquet
    curl -L -o wiki/simple.parquet …/resolve/main/20231101.simple/train-00000-of-00001.parquet
    python scripts/model-eval/directions.py models/multilingual-e5-small-q8 wiki
"""
import base64
import pathlib
import re
import sys

import numpy as np
import pyarrow.parquet as pq

from model import HERE, Model, background, language_of, passages, place, unit

COUNT, SHRINK = 16, 0.5
model, wiki = Model(sys.argv[1]), pathlib.Path(sys.argv[2])
subjects = [l.split("|", 2) for l in (HERE / "subjects.txt").read_text(encoding="utf-8").splitlines() if not l.startswith("#")]

articles = {}
for lang in ("de", "simple"):
    want = {t for l, _, ts in subjects if l == lang for t in ts.split(";")}
    for b in pq.ParquetFile(wiki / f"{lang}.parquet").iter_batches(batch_size=2000, columns=["title", "text"]):
        for title, text in zip(b.column(0).to_pylist(), b.column(1)):
            if title in want:
                articles[lang, title] = text.as_py()

group, body, head = [], [], []
for lang, subject, titles in subjects:
    for t in titles.split(";"):
        if (lang, t) not in articles:
            continue
        text = articles[lang, t][: (200, 400, 1200, 3500)[len(group) % 4]]  # notes are short and long
        name = re.sub(r" \(.*\)$", "", t)
        group.append(subject)
        body.append(unit(sum(model.embed(f"{name}\n{p}") for p in passages(text))))
        head.append(model.embed(name))
group, body, head = np.array(group), np.array(body), np.array(head)

b = np.array([model.embed(x) for x in background()])
centre, language = 0.6 * body.mean(0) + 0.4 * b.mean(0), language_of(b) if model.cfg.get("remove_language") else None
x, g = place(np.vstack([body, head]), centre, language), np.concatenate([group, group])
rest = np.vstack([(x[g == k] - x[g == k].mean(0)) * np.sqrt((g == k).sum() / ((g == k).sum() - 1)) for k in dict.fromkeys(g) if (g == k).sum() > 2])
cov = rest.T @ rest / len(rest)
cov /= np.trace(cov) / len(cov)
e, q = np.linalg.eigh((1 - SHRINK) * cov + SHRINK * np.eye(len(cov)))
weight = np.sqrt(e[-COUNT - 1] / e[-COUNT:])  # of each direction; the others keep theirs
rows = (q[:, -COUNT:] * np.sqrt(1 - weight)).T  # x - rows.T @ rows @ x
top = np.abs(rows).max()
data = base64.b64encode(np.round(rows / top * 127).astype(np.int8).tobytes()).decode()
print(f"// {model.name}: {len(group)} articles, {len(set(group))} subjects")
print(f"{len(cov)}, {top / 127:.9g}f,")
print("\n".join(f'"{data[i:i + 160]}"' for i in range(0, len(data), 160)))
