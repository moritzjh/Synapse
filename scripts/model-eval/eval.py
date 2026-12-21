"""
Compares embedding models for "similar notes" on the demo vault plus a few extra notes.

Mirrors the app: "passage: " + title + text, 512-token windows averaged, mean pooling,
L2-normalised. Reports how well same-topic pairs are separated from unrelated ones.

    pip install onnxruntime "tokenizers<1" huggingface_hub numpy
    python scripts/model-eval/eval.py
"""
import json
import pathlib
import re
import time

import numpy as np
import onnxruntime as ort
from huggingface_hub import hf_hub_download
from tokenizers import Tokenizer

ROOT = pathlib.Path(__file__).resolve().parents[2]
# (label, repo, onnx file, text prefix, pooling)
MODELS = [
    ("e5-small-q8 (current)", "Xenova/multilingual-e5-small", "onnx/model_quantized.onnx", "passage: ", "mean", 510),
    ("mpnet-q8 / 510 tokens", "Xenova/paraphrase-multilingual-mpnet-base-v2", "onnx/model_quantized.onnx", "", "mean", 510),
    ("mpnet-q8 / 254 tokens", "Xenova/paraphrase-multilingual-mpnet-base-v2", "onnx/model_quantized.onnx", "", "mean", 254),
    ("mpnet-q8 / 126 tokens", "Xenova/paraphrase-multilingual-mpnet-base-v2", "onnx/model_quantized.onnx", "", "mean", 126),
]
TOPIC = {
    "Cell": "bio", "Mitochondria": "bio", "Nucleus": "bio", "Cellular Respiration": "bio", "Photosynthesis": "bio",
    "Zellatmung": "bio",
    "Algorithms": "cs", "Big O": "cs", "Numpy": "cs", "Pandas": "cs", "Python Basics": "cs",
    "French Revolution": "history", "Industrial Revolution": "history",
    "Energy": "physics", "Newton's Laws": "physics", "Relativity": "physics",
    "Welcome": "meta", "Study Plan": "meta",
}


def notes():
    out = {}
    for d in (ROOT / "demo/vault", ROOT / "scripts/model-eval/notes"):
        for p in sorted(d.rglob("*.md")):
            text = re.sub(r"^---\n.*?\n---\n", "", p.read_text(encoding="utf-8"), flags=re.S)
            out[p.stem] = p.stem + "\n" + text
    return out


def embedder(repo, file, prefix, pooling, window):
    tok = Tokenizer.from_file(hf_hub_download(repo, "tokenizer.json"))
    tok.no_truncation()
    sess = ort.InferenceSession(hf_hub_download(repo, file), providers=["CPUExecutionProvider"])
    names = [i.name for i in sess.get_inputs()]
    size = pathlib.Path(hf_hub_download(repo, file)).stat().st_size

    def run(ids):
        feed = {}
        for n in names:
            arr = np.array([ids], dtype=np.int64)
            feed[n] = arr if n == "input_ids" else (np.ones_like(arr) if n == "attention_mask" else np.zeros_like(arr))
        h = sess.run(None, feed)[0][0]
        v = (h[0] if pooling == 'cls' else h.mean(0)) if h.ndim == 2 else h
        return v / np.linalg.norm(v)

    def embed(text):
        ids = tok.encode(prefix + text).ids
        cls, body, sep = ids[:1], ids[1:-1], ids[-1:]
        windows = [cls + body[i:i + window] + sep for i in range(0, max(1, len(body)), window)][:8]
        v = sum(run(w) for w in windows)
        return v / np.linalg.norm(v)

    return embed, size


def pins():
    """Revision and SHA-256 of the files the app downloads."""
    import hashlib
    from huggingface_hub import HfApi
    repo = "Xenova/paraphrase-multilingual-mpnet-base-v2"
    rev = HfApi().model_info(repo).sha
    for f in ("onnx/model_quantized.onnx", "tokenizer.json"):
        path = hf_hub_download(repo, f, revision=rev)
        h = hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
        print(f"PIN {repo} {rev} {f} {pathlib.Path(path).stat().st_size} {h}", flush=True)


def main():
    pins()
    ns = notes()
    titles = list(ns)
    report = []
    for label, repo, file, prefix, pooling, window in MODELS:
        try:
            embed, size = embedder(repo, file, prefix, pooling, window)
        except Exception as e:  # a model without this file: skip it
            print(f"### {label}: skipped ({e})", flush=True)
            continue
        t0 = time.time()
        V = np.array([embed(ns[t]) for t in titles])
        ms = (time.time() - t0) * 1000 / len(titles)
        C = V @ V.T
        good, bad = [], []
        for i, a in enumerate(titles):
            for j in range(i + 1, len(titles)):
                b = titles[j]
                ta, tb = TOPIC.get(a), TOPIC.get(b)
                if ta is None or tb is None:
                    continue
                if ta == tb and ta != "meta":
                    good.append(C[i, j])
                elif ta != tb:
                    bad.append(C[i, j])
        good, bad = np.array(good), np.array(bad)
        auc = float((good[:, None] > bad[None, :]).mean())
        # best single threshold: F1 of "same topic" pairs
        best = max(((2 * (good >= t).sum()) / ((good >= t).sum() + (bad >= t).sum() + len(good)), t)
                   for t in np.unique(np.concatenate([good, bad])))
        lines = [f"### {label}  ({size / 1e6:.0f} MB, {ms:.0f} ms/note on CI)",
                 f"AUC same-topic vs unrelated: {auc:.3f} · best F1 {best[0]:.2f} at threshold {best[1]:.3f}",
                 f"same-topic pairs: median {np.median(good):.3f} · unrelated: median {np.median(bad):.3f}, 95th pct {np.percentile(bad, 95):.3f}"]
        for t in ("Numpy", "Pandas", "Zellatmung", "French Revolution", "Welcome", "Newton's Laws"):
            i = titles.index(t)
            order = [j for j in np.argsort(-C[i]) if j != i][:4]
            lines.append(f"- **{t}** → " + ", ".join(f"{titles[j]} {C[i, j]:.3f}" for j in order))
        report.append("\n".join(lines))
        print(report[-1], "\n", flush=True)
        report_json = {"model": label, "auc": auc, "f1": best[0], "threshold": float(best[1]), "ms": ms, "mb": size / 1e6}
        print(json.dumps(report_json), flush=True)
    out = ROOT / "model-eval.md"
    out.write_text("\n\n".join(report) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
