"""Measures how well the text recognition reads scanned pages.

Draws 15 pages (German and English; 120 to 300 dpi, tilted, noisy, faint, in two columns, sideways),
lets `synapse_ocr` read them and compares with what was drawn.

  cmake --build backend/build --target synapse_ocr
  python3 scripts/ocr-eval/run.py backend/build/synapse_ocr <folder with det.onnx and rec.onnx>

Needs numpy and Pillow, fc-match and the fonts Liberation, FreeSerif, Carlito and Inter (others are
used if they are missing, the numbers then differ a little). The folder is what the download in the
settings creates: models/ocr in the settings folder.
"""
import json
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

DE1 = """Die Zelle als Grundeinheit des Lebens
Die Zelle ist die kleinste lebende Einheit aller Organismen. Man unterscheidet Prokaryoten, deren Erbgut frei im Zytoplasma liegt, und Eukaryoten, die einen von einer Doppelmembran umhüllten Zellkern besitzen. Größe und Form der Zellen hängen von ihrer Funktion ab: Nervenzellen können über einen Meter lang werden, während rote Blutkörperchen nur etwa 7,5 µm messen.
Die Mitochondrien erzeugen durch Zellatmung den größten Teil des ATP. Ihre innere Membran ist stark gefaltet, wodurch sich die Oberfläche für die Atmungskette vergrößert. Außerdem enthalten sie eigene DNA, was für die Endosymbiontentheorie spricht.
Übungsaufgabe: Erläutern Sie, weshalb Muskelzellen besonders viele Mitochondrien enthalten, und schätzen Sie, wie viele Moleküle ATP pro Glucosemolekül höchstens gebildet werden (ca. 30 bis 32)."""
DE2 = """Übersicht: Bürgerliches Gesetzbuch
Gemäß § 433 Abs. 1 BGB wird der Verkäufer einer Sache durch den Kaufvertrag verpflichtet, dem Käufer die Sache zu übergeben und das Eigentum an der Sache zu verschaffen. Der Käufer ist verpflichtet, dem Verkäufer den vereinbarten Kaufpreis zu zahlen und die gekaufte Sache abzunehmen.
Prüfungsschema für Ansprüche: Zunächst ist zu klären, ob ein wirksamer Vertrag zustande gekommen ist. Hierfür müssen zwei übereinstimmende Willenserklärungen vorliegen, nämlich Angebot und Annahme (§§ 145 ff. BGB). Anschließend prüft man, ob rechtshindernde Einwendungen bestehen, zum Beispiel Geschäftsunfähigkeit oder Formmängel.
Während der Lieferung von 1.250 Stück zum Preis von 3,80 € je Stück trägt grundsätzlich der Käufer die Gefahr, sofern nichts Abweichendes geregelt wurde."""
EN1 = """Introduction to Operating Systems
An operating system manages the hardware of a computer and provides services for application programs. The kernel is the part that is always resident in memory; it schedules processes, allocates memory and controls access to devices.
A process is a program in execution. Each process has its own address space, whereas threads of the same process share memory. Switching between processes is therefore more expensive than switching between threads, because the translation lookaside buffer (TLB) must often be flushed.
Deadlock can occur only if four conditions hold at the same time: mutual exclusion, hold and wait, no preemption, and circular wait. Preventing any one of them, for example by ordering all resources, is sufficient to rule out a deadlock."""
EN2 = """The Causes of the French Revolution
By 1789 France was close to bankruptcy. Decades of war, including support for the American Revolution, had left the state with enormous debts, and nearly half of all revenue was spent on interest. The nobility and the clergy were largely exempt from taxes, so the burden fell on the Third Estate.
Poor harvests in 1787 and 1788 drove up the price of bread. A worker in Paris who usually spent 50% of his wages on food had to spend as much as 88% in the spring of 1789. "What is the Third Estate?" asked the Abbé Sieyès in a famous pamphlet: "Everything. What has it been until now in the political order? Nothing."
The Estates-General met at Versailles on 5 May 1789, for the first time since 1614."""


def font(name, size):
    path = subprocess.check_output(["fc-match", "-f", "%{file}", name], text=True)
    return ImageFont.truetype(path, int(size))


def wrap(draw, text, fnt, width):
    lines, line = [], ""
    for word in text.split():
        longer = f"{line} {word}".strip()
        if draw.textlength(longer, font=fnt) <= width:
            line = longer
        else:
            lines.append(line)
            line = word
    return [*lines, line]


def page(text, family, points, dpi, tilt, noise, blur, columns=1, contrast=1.0):
    """A page as it comes out of a cheap scanner."""
    random.seed(1)
    np.random.seed(1)
    width, height = int(8.27 * dpi), int(11.69 * dpi)
    img = Image.new("L", (width, height), 255)
    draw = ImageDraw.Draw(img)
    normal, bold = font(family, points * dpi / 72), font(family + ":bold", points * 1.5 * dpi / 72)
    margin, gap = int(0.9 * dpi), int(0.35 * dpi)
    title, *paragraphs = text.split("\n")
    draw.text((margin, margin), title, font=bold, fill=20)
    top = y = margin + int(points * 2.6 * dpi / 72)
    column, column_width = 0, (width - 2 * margin - (columns - 1) * gap) // columns
    for paragraph in paragraphs:
        for line in wrap(draw, paragraph, normal, column_width):
            if y > top + int(3.1 * dpi) and column < columns - 1:
                column += 1
                y = top
            draw.text((margin + column * (column_width + gap), y), line, font=normal, fill=25)
            y += int(points * 1.35 * dpi / 72)
        y += int(points * 0.6 * dpi / 72)
    img = img.rotate(tilt, resample=Image.BICUBIC, fillcolor=255)
    if blur:
        img = img.filter(ImageFilter.GaussianBlur(blur * dpi / 300))
    a = 255 - (255 - np.asarray(img).astype(float)) * contrast
    yy, xx = np.mgrid[0:height, 0:width]
    a *= 1 - 0.18 * (xx / width) * (yy / height)  # shadow in a corner
    a += np.random.normal(0, noise, a.shape)
    a[np.random.rand(*a.shape) < noise / 20000] = 0  # dust
    return Image.fromarray(a.clip(0, 255).astype("uint8"))


def pages():
    serif, sans = "Liberation Serif", "Liberation Sans"
    made = {
        "de1-clean": (DE1, page(DE1, serif, 11, 300, 0, 4, 0)),
        "de1-rot": (DE1, page(DE1, sans, 11, 200, 1.5, 12, 0.8)),
        "de1-rot5": (DE1, page(DE1, serif, 11, 200, -5, 12, 0.8)),
        "de1-hard": (DE1, page(DE1, "FreeSerif", 10, 150, -2, 18, 1, contrast=0.7)),
        "de2-rot": (DE2, page(DE2, serif, 11, 300, -1.2, 14, 1)),
        "de2-2col": (DE2, page(DE2, serif, 10, 200, 0.7, 10, 0.6, columns=2)),
        "de2-low": (DE2, page(DE2, "Carlito", 11, 120, 1, 10, 0.6)),
        "en1-rot": (EN1, page(EN1, serif, 11, 200, 1.2, 12, 0.8)),
        "en1-hard": (EN1, page(EN1, "Carlito", 10, 150, -2, 18, 1, contrast=0.7)),
        "en2-clean": (EN2, page(EN2, "Inter", 10, 300, 0, 5, 0)),
        "en2-rot3": (EN2, page(EN2, serif, 11, 200, 3, 12, 0.8)),
    }
    both = DE2 + "\n" + DE1.split("\n", 1)[1]
    made["de2-cols"] = (both, page(both, serif, 10, 200, 0.7, 10, 0.6, columns=2))
    for name, source, angle in (("de1-side", "de1-rot", 90), ("en1-upside", "en1-rot", 180), ("de2-side270", "de2-rot", 270)):
        made[name] = (made[source][0], made[source][1].rotate(angle, expand=True))
    return made


def distance(a, b):
    row = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        new = [i]
        for j, y in enumerate(b, 1):
            new.append(min(row[j] + 1, new[-1] + 1, row[j - 1] + (x != y)))
        row = new
    return row[-1]


def plain(s):
    """Quotation marks, dashes and line ends do not count as mistakes."""
    for kinds, one in (("“”„", '"'), ("’", "'"), ("—–", "-")):
        for k in kinds:
            s = s.replace(k, one)
    return re.sub(r"\s+", " ", s).strip()


def main():
    tool, models = sys.argv[1:3]
    made = pages()
    with tempfile.TemporaryDirectory() as folder:
        files = []
        for name, (_, img) in made.items():
            jpeg = Path(folder, name + ".jpg")
            img.save(jpeg, quality=60)  # with the traces of compression
            files.append(Path(folder, name + ".pgm"))
            Image.open(jpeg).save(files[-1])
        out = subprocess.run([tool, models, *map(str, files)], check=True, capture_output=True, text=True).stdout
    total = [0.0, 0.0]
    results = [json.loads(line) for line in out.splitlines()]
    print("page          characters wrong  words wrong  seconds")
    for r in results:
        name = Path(r["file"]).stem
        want, got = plain(made[name][0]), plain(r["text"])
        cer, wer = distance(want, got) / len(want), distance(want.split(), got.split()) / len(want.split())
        total[0] += cer
        total[1] += wer
        print(f"{name:12} {cer:16.2%} {wer:12.1%} {r['ms'] / 1000:8.1f}")
    print(f"{'average':12} {total[0] / len(results):16.2%} {total[1] / len(results):12.1%}")


if __name__ == "__main__":
    main()
