"""
How well does "Fragen" (POST /api/ask/search) find the passage that answers a question?

Runs against a Synapse whose vault holds demo/vault and scripts/model-eval/notes:

    python scripts/model-eval/passages.py [port] [--misses]

Hit@k: the right passage is among the first k. MRR: mean of 1 / its rank. A passage counts as right
if it is from the expected note and contains the expected words. "Off-topic" are questions nothing in
the vault answers; the app then says that nothing fits well ("weak").
"""
import json
import sys
import urllib.request

PORT = next((a for a in sys.argv[1:] if a.isdigit()), "8080")

# (question, note, words in the passage)
QUESTIONS = [
    # English
    ("What surrounds the nucleus of a cell?", "Nucleus", "nuclear envelope"),
    ("Which part of the cell assembles ribosomes?", "Nucleus", "ribosomes are assembled"),
    ("Where does photosynthesis take place?", "Photosynthesis", "chloroplasts"),
    ("What do the light reactions produce?", "Photosynthesis", "NADPH"),
    ("How fast is binary search?", "Algorithms", "binary search"),
    ("Does a list have to be sorted before searching it?", "Algorithms", "must be sorted"),
    ("Which sorting algorithm is slow for large inputs?", "Big O", "bubble sort"),
    ("When was the Bastille stormed?", "French Revolution", "14 July 1789"),
    ("What was the reign of terror?", "French Revolution", "The Terror"),
    ("Formula for kinetic energy", "Energy", "Kinetic energy"),
    ("Who came up with E = mc^2?", "Relativity", "Einstein"),
    ("Why do moving clocks tick slower?", "Relativity", "Time dilation"),
    ("What is the unit of force?", "Newton's Laws", "Newton (N)"),
    ("Who improved the steam engine?", "Industrial Revolution", "Watt"),
    ("How do I load a CSV file in Python?", "Pandas", "read_csv"),
    ("How do I get the first column of a matrix?", "Numpy", "first column"),
    ("From whom do we inherit mitochondrial DNA?", "Mitochondria", "from the mother"),
    ("What do I still have to do this week?", "Study Plan", "Finish"),
    # German questions about English notes, and about the German one
    ("Wo findet der Citratzyklus statt?", "Zellatmung", "Matrix"),
    ("Woraus gewinnt die Zelle Energie?", "Zellatmung", "ATP"),
    ("Was umgibt den Zellkern?", "Nucleus", "nuclear envelope"),
    ("Wo läuft die Photosynthese ab?", "Photosynthesis", "chloroplasts"),
    ("Wie lautet die Formel für kinetische Energie?", "Energy", "Kinetic energy"),
    ("Welche Einheit hat die Kraft?", "Newton's Laws", "Newton (N)"),
    ("Wann war der Sturm auf die Bastille?", "French Revolution", "14 July 1789"),
    ("Was war das Motto der Französischen Revolution?", "French Revolution", "Liberté"),
    ("Welche Laufzeit hat die binäre Suche?", "Algorithms", "binary search"),
    ("Wie schnell ist Merge Sort?", "Big O", "merge sort"),
    ("Wer hat die Relativitätstheorie veröffentlicht?", "Relativity", "Einstein"),
    ("Wo begann die Industrialisierung?", "Industrial Revolution", "Britain"),
    ("Wie lese ich eine CSV-Datei ein?", "Pandas", "read_csv"),
    ("Was ist das Kraftwerk der Zelle?", "Mitochondria", ""),
]
OFF_TOPIC = [
    "What are cristae for?", "What is the capital of Mongolia?", "How do I bake sourdough bread?", "Who won the football world cup in 2014?",
    "What does a landlord have to repair?", "Wie hoch ist die Mehrwertsteuer?", "Wer schrieb Faust?",
    "Welche Farbe hat ein Smaragd?", "Wie kündige ich meinen Mietvertrag?",
]


def search(question, mode, limit=8):
    body = json.dumps({"question": question, "mode": mode, "limit": limit}).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{PORT}/api/ask/search", body, {"Content-Type": "application/json"})
    return json.load(urllib.request.urlopen(req))["passages"]


def show(p):
    return f"{p['title']} (sim {p['similarity']:.3f}, words {p['coverage']:.2f}{', weak' if p['weak'] else ''}): {p['text'][:60]!r}"


print(f"{len(QUESTIONS)} questions, {len(OFF_TOPIC)} off-topic")
print(f"{'':10}{'Hit@1':>8}{'Hit@3':>8}{'Hit@8':>8}{'MRR':>8}{'off-topic marked weak':>24}")
for mode in ("text", "semantic", "hybrid"):
    ranks = []
    for q, note, words in QUESTIONS:
        hits = search(q, mode)
        rank = next((i + 1 for i, h in enumerate(hits) if h["title"] == note and words in h["text"]), 0)
        ranks.append(rank)
        if "--misses" in sys.argv and mode == "hybrid":
            print(f"  {rank or '-'}  {q}  →  " + (show(hits[rank - 1]) if rank else "MISSING") + ("" if rank == 1 or not hits else f"   first: {show(hits[0])}"))
    off = [search(q, mode) for q in OFF_TOPIC]
    if "--misses" in sys.argv and mode == "hybrid":
        for q, hits in zip(OFF_TOPIC, off):
            print(f"  off {q}  →  {show(hits[0]) if hits else 'nothing'}")
    n = len(ranks)
    if mode == "hybrid":
        weak = sum(all(p["weak"] for p in search(q, mode)) for q, _, _ in QUESTIONS)
    at = lambda k: f"{sum(0 < r <= k for r in ranks) / n:.2f}"
    print(f"{mode:10}{at(1):>8}{at(3):>8}{at(8):>8}{sum(1 / r for r in ranks if r) / n:>8.2f}{sum(all(p['weak'] for p in hits) for hits in off):>20}/{len(off)}")
print(f"answerable questions wrongly marked weak (hybrid): {weak}/{len(QUESTIONS)}")
