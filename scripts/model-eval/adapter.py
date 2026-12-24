"""
Fine-tunes how the vectors of a model are compared: trains the matrix A in "v + v A" for backend/src/note_model_data.hpp, so that a
small model puts texts as close together as larger ones do (knowledge distillation). The model itself stays as it is, and so do
the vectors the app has already stored.

The training texts are bits of Wikipedia articles (CC BY-SA 4.0, the dump at huggingface.co/datasets/wikimedia/wikipedia): three
of each article in subjects.txt and more_subjects.txt and one of 10,000 others, a part of them shortened to key words, as notes
are. None of the subjects is in the test notes. No label is used but which articles share a subject, and that only so that every
batch has some related texts. Only the numbers end up in the app.

    pip install onnxruntime "tokenizers<1" numpy pyarrow torch
    curl -L -o wiki/de.parquet     …/resolve/main/20231101.de/train-00000-of-00020.parquet
    curl -L -o wiki/simple.parquet …/resolve/main/20231101.simple/train-00000-of-00001.parquet
    python scripts/model-eval/adapter.py wiki models/multilingual-e5-small-q8 models/bekko-embedding-v1-a25m models/paraphrase-multilingual-mpnet-q8

The first model learns from the others (its own name may be among them). Texts and vectors are kept in the folder "wiki", about an
hour on a laptop; the training takes a few minutes. bekko-embedding (MIT) and mpnet (Apache 2.0) are downloaded by the app.
"""
import base64
import json
import pathlib
import random
import re
import sys

import numpy as np

from model import HERE, Model, background, language_of, place, unit

RANK, STEPS, BATCH, RATE, DECAY = 128, 1000, 512, 2e-3, .003
STOP = set("""aber alle allem allen aller alles als also am an ander andere anderen auch auf aus bei beim bin bis bist da dabei damit dann das dass dein dem den denn der des die dies diese diesem diesen dieser dieses doch dort du durch ein eine einem einen einer eines er es etwas euch für gegen gibt hab habe haben hat hatte hier ich ihm ihn ihr ihre im in ins ist ja jede jedem jeden jeder jedes jetzt kann kein keine können machen man mehr mein mich mir mit muss nach nicht nichts noch nur ob oder ohne sehr sein seine sich sie sind so soll sollte statt über um und uns unter viel vom von vor war was weil wenn werden wer wie wieder wird wo zu zum zur zwei zwischen
a about after all also an and any are as at be been before but by can could do does each every for from had has have he her his how i if in into is it its like me more most my no not of on one only or other our out over per she should so some such than that the their them then there these they this those to too two under up use used very was we were what when where which while who why will with without would you your vs etc bzw ca""".split())
# Beginnings of articles about people, places and lists, which are not what notes are about.
SKIP = re.compile(r"\(\*|\* \d|born|geboren|Gemeinde|Ortsteil|Stadtteil|Bezirk|municipality|commune|village|town in|city in|Fußballspieler|Politiker|Liste |List of|Begriffsklärung|steht für|may refer|Album|Film |film|Asteroid|Gattung|family of|genus|county|Dorf|Landkreis|Schauspieler|Sänger|season|Saison|Verein ")


def articles(wiki, lang):
    import pyarrow.parquet as pq
    for b in pq.ParquetFile(wiki / f"{lang}.parquet").iter_batches(batch_size=4000, columns=["title", "text"]):
        yield from zip(b.column(0).to_pylist(), b.column(1))


def key_words(sentence):
    return " ".join(w for w in sentence.split() if w.lower().strip(".,;:()") not in STOP)


def plain(title):
    return re.sub(r" \(.*\)$", "", title)


def by_subject(wiki):
    """[subject, title, text], three texts of every article"""
    rows = [l.rstrip("\n").split("|", 2) for f in ("subjects.txt", "more_subjects.txt") for l in (HERE / f).read_text(encoding="utf-8").splitlines() if not l.startswith("#")]
    found = {}
    for lang in ("de", "simple"):
        want = {t for l, _, ts in rows if l == lang for t in ts.split(";")}
        found.update({(lang, t): x.as_py()[:8000] for t, x in articles(wiki, lang) if t in want})
    r, out = random.Random(1), []
    for lang, subject, titles in rows:
        for t in titles.split(";"):
            text = found.pop((lang, t), "")
            paragraphs = [p.strip() for p in text.split("\n") if len(p.strip()) > 80]
            if not paragraphs:
                continue
            out.append([subject, plain(t), text[:r.choice((120, 200, 400, 900))]])
            out.append([subject, plain(t), r.choice(paragraphs[1:] or paragraphs)[:r.choice((150, 300, 600))]])
            s = re.split(r"(?<=[.;]) ", r.choice(paragraphs[:4]))
            n = r.choice((2, 3))
            i = r.randrange(max(1, len(s) - n + 1))
            lines = [key_words(x) for x in s[i:i + n]]
            out.append([subject, plain(t), r.choice(("- " + "\n- ".join(lines), ". ".join(lines)))[:400]])
    return out


def others(wiki):
    r, out = random.Random(3), []
    for lang, count, least in (("de", 6000, 3500), ("simple", 4000, 1200)):
        found = []
        for t, x in articles(wiki, lang):
            if r.random() < .35:
                x = x.as_py()
                if len(x) > least and not SKIP.search(x[:250]) and not SKIP.search(t) and not re.search(r"\d", t):
                    found.append((t, x[:6000]))
        r.shuffle(found)
        for t, x in found[:count]:
            p, n, kind = r.choice([q for q in x.split("\n") if len(q) > 80] or [x]), r.choice((100, 180, 300, 450)), r.random()
            if kind < .4:
                p = "- " + "\n- ".join(key_words(s) for s in re.split(r"(?<=[.;]) ", p)[:4])
            out.append(["", plain(t) if kind < .92 else "", p[:n] if kind < .95 else ""])
    return out


def vectors(path, texts, wiki):
    """as they are compared in the app"""
    model = Model(path)
    file = wiki / f"{model.name}.npy"
    if not file.exists():
        x = [None] * len(texts)
        for i in sorted(range(len(texts)), key=lambda i: len(texts[i][2])):
            x[i] = model.embed(f"{texts[i][1]}\n{texts[i][2]}")
        np.save(file, np.array(x, np.float32))
    x = np.load(file)
    b, known = np.array([model.embed(t) for t in background()]), sum(t[0] != "" for t in texts)
    x = place(x, .6 * x[:known].mean(0) + .4 * b.mean(0), language_of(b) if model.cfg.get("remove_language") else None)
    return x.astype(np.float32)


def train(x, teachers, group):
    import torch
    torch.manual_seed(0)
    r, d, known = np.random.default_rng(0), x.shape[1], int((group >= 0).sum())
    subjects = [np.flatnonzero(group == g) for g in range(group.max() + 1)]
    sample, off = r.choice(known, 1500, replace=False), ~np.eye(1500, dtype=bool)
    scale = lambda v: (lambda s: (float(s.mean()), float(s.std())))((v[sample] @ v[sample].T)[off])
    targets = [(torch.tensor(v), *scale(v)) for v in teachers]
    mean, deviation = scale(x)
    x, a = torch.tensor(x), torch.zeros(d, d, requires_grad=True)
    adam, self_ = torch.optim.Adam([a], lr=RATE), torch.eye(BATCH, dtype=bool)
    for step in range(STEPS):
        adam.param_groups[0]["lr"] = RATE * min(1, step / 30) * (1 - step / STEPS)
        half = BATCH // 2
        some = np.concatenate([r.choice(subjects[g], 4, replace=False) for g in r.choice(len(subjects), half // 4 + 12, replace=False) if len(subjects[g]) >= 4])[:half]
        i = np.r_[some, r.choice(np.arange(known, len(x)), BATCH - len(some), replace=False)]
        goal = sum((v[i] @ v[i].T - m) / s for v, m, s in targets) / len(targets)
        z = torch.nn.functional.normalize(x[i] + x[i] @ a, dim=1)
        loss = (((z @ z.T - mean) / deviation - goal) ** 2)[~self_].mean() + DECAY * (a ** 2).sum() / d * 10
        adam.zero_grad()
        loss.backward()
        adam.step()
    return a.detach().numpy()


def rows(name, m):
    unit_ = np.abs(m).max() / 127
    lines = "".join(f'    "{base64.b64encode(r.tobytes()).decode()}",\n' for r in np.round(m / unit_).astype(np.int8))
    return f"// unit {unit_:.9g}f\nconstexpr const char* {name}[] = {{\n{lines}}};\n"


if __name__ == "__main__":
    wiki, paths = pathlib.Path(sys.argv[1]), sys.argv[2:]
    if not (wiki / "texts.json").exists():
        (wiki / "texts.json").write_text(json.dumps(by_subject(wiki) + others(wiki)), encoding="utf-8")
    texts = json.loads((wiki / "texts.json").read_text(encoding="utf-8"))
    names = {s: i for i, s in enumerate(dict.fromkeys(t[0] for t in texts if t[0]))}
    group = np.array([names.get(t[0], -1) for t in texts])
    print("//", len(texts), "texts,", len(names), "subjects")
    student, *teachers = (vectors(p, texts, wiki) for p in paths)
    u, s, v = np.linalg.svd(train(student, teachers, group))
    s = np.sqrt(s[:RANK])[:, None]
    print(rows("kIn", u[:, :RANK].T * s) + rows("kOut", v[:RANK] * s))
