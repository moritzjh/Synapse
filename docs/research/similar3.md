# Similar notes: what others found, what we measured (December 2026)

## Read
Only pages that were opened; for papers that is the summary on Hugging Face, not the full text (arxiv.org could not be reached).

- [bekko-embedding-v1](https://huggingface.co/hotchpotch/bekko-embedding-v1-a8m) (MIT, 384 numbers, no prefixes) and its [report](https://huggingface.co/blog/hotchpotch/bekko-embedding): two small multilingual models cut out of mmBERT-small. The author reports better search than multilingual-e5-small in 14 languages, and says that clustering is their weak side.
- [granite-embedding-97m-multilingual-r2](https://huggingface.co/ibm-granite/granite-embedding-97m-multilingual-r2) (Apache 2.0): 59.6 on multilingual search, multilingual-e5-small 50.9 (IBM's own numbers).
- [Hubness reduction](https://huggingface.co/papers/2311.18364): some texts are the neighbour of very many others. Correcting for that after the fact lowered the error of a nearest-neighbour classifier by about 9 % on one model.
- [Keyword and vector search together](https://huggingface.co/papers/2210.11934): a weighted sum of both scores beats rank fusion and needs few examples to set its one weight.
- [Distillation](https://huggingface.co/papers/2004.09813): a small model can be taught to place texts where a better one does.

## Measured
`scripts/model-eval/vault.txt`: 332 short notes written for this, German, English and mixed; 604 pairs belong together. The half for tuning (149 notes, 264 pairs) and the half for checking (183 notes, 340 pairs) share no subject. Every setting was chosen on the first half and the older `topics.txt`. A pair counts for both of its notes. The notes and labels are by one author, so another vault may behave differently; the intervals only say how much depends on the choice of subjects.

| Checking half | right | wrong | precision (95 %) |
|---|---|---|---|
| e5-small, before | 194 | 136 | 0.59 (0.49–0.68) |
| **e5-small, now (shipped)** | 196 | 78 | 0.72 (0.62–0.79) |
| mpnet, before (download) | 188 | 176 | 0.52 (0.42–0.61) |
| **bekko-a25m, now (download)** | 274 | 88 | 0.76 (0.69–0.81) |

The first figures of this half were seen before the matrix was computed again with the final script and the thresholds were set, so it is not quite untouched.

On the older `holdout.txt` (48 notes, 75 pairs) e5-small went from 50 right / 0 wrong to 86 / 10, mpnet from 66 / 2 to 88 / 10, and bekko finds 78 / 16. Many of these notes are code, long or very short; there bekko is not better than mpnet.

Tried, average precision on the tuning half (higher is better), always e5-small unless named:

| | |
|---|---|
| before | 0.40 |
| \+ crowd (what a note has in common with its 9th to 16th neighbour is taken off) | 0.42 |
| \+ matrix learnt from bekko and mpnet, and crowd: **used** | 0.47 |
| the same matrix learnt from subject labels instead of from other models | 0.18–0.36, worse |
| \+ rare shared words (TF-IDF) | +0.005 to 0.01: not worth a second index |
| "query:" instead of "passage:" | +0.02, but every note would have to be read again |
| neighbours in common, 0.2 × their share | +0.03, but nothing for bekko: not used |
| a weight for every word piece, learnt the same way | +0.01 at most: not worth reading every note again |
| title alone, mutual neighbours, distance to the best neighbour | −0.05 to +0.01 |
| other models as they come: MiniLM 0.28, mpnet 0.31, e5-base 0.34, bekko-a8m 0.44, gte 0.48, granite 0.50, bekko-a25m 0.54, arctic-m 0.55 (311 MB) | |

Weak spot: bits of 1,200 Wikipedia articles sorted by broad subject ("medicine", "history") are ranked slightly worse with the matrix than before (0.19 instead of 0.22). It pulls notes on one narrow topic together at the cost of broad kinship. In that collection fewer notes are shown than before, and a larger part of them is right.

## Decided
- The shipped model stays, so does the size of the installer (+0.2 MB). Stored vectors stay valid; links are worked out anew at the first start.
- Half of the crowd is taken off, not all: more was better in a mixed vault, but in a vault about a single subject 30 % of the notes then had no similar note left (8 % with half, 4–5 % before).
- bekko-a25m replaces mpnet as the model to download: smaller (234 instead of 296 MB) and better on the checking half. It takes about 2.5 times as long per note as e5-small (roughly 170 against 70 ms for 900 characters on a busy machine). Whoever has mpnet keeps it.
- bekko-a8m would be a good successor of the shipped model (MIT, 124 MiB instead of 113), but needs a change of the release workflow.
