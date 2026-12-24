// Makes a vault to measure with: node scripts/speed/vault.mjs <folder> <notes> [cards]
// Always the same notes for the same numbers. The first one, "Lang", has 600 blocks.
import { mkdirSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'

const [dir, count, cards = '5000'] = process.argv.slice(2)
const n = Number(count), perNote = Number(cards) / n
let seed = 7
const random = (max) => ((seed = (seed * 1103515245 + 12345) % 2147483648) / 2147483648 * max) | 0
const WORDS = 'Zelle Membran Energie Reaktion Funktion Ableitung Integral Matrix Vektor Kraft Impuls Ladung Strom Spannung Atom Molekül Enzym Protein Gen Mutation Epoche Reform Vertrag Verfassung Markt Preis Angebot Nachfrage Satz Beweis Menge Graph Knoten Speicher Prozess Welle Frequenz Linse Druck Temperatur ist wird hat gibt zeigt bildet entsteht durch mit ohne aus nach über unter zwischen sehr oft selten immer der die das eine und oder aber weil'.split(' ')
const words = (k) => Array.from({ length: k }, () => WORDS[random(WORDS.length)]).join(' ')
const SUBJECTS = ['Bio', 'Chemie', 'Mathe', 'Physik', 'Geschichte', 'Wirtschaft', 'Informatik', 'Deutsch']
const title = (i) => `${WORDS[i % 40]} ${i}`

let made = 0
for (let i = 1; i <= n; i++) {
  const folder = join(dir, SUBJECTS[i % 8], `Thema ${i % 5}`)
  if (i <= 40) mkdirSync(folder, { recursive: true })
  let text = `# ${words(3)}\n\n${words(60)}. Siehe [[${title(1 + random(n))}]] und [[${title(1 + random(n))}]].\n\n## ${words(2)}\n\n- ${words(8)}\n- ${words(9)}\n\n${words(70)}.\n`
  while (made < i * perNote) text += `\n${words(3)} ${made++} >> ${words(6)}\n`
  writeFileSync(join(folder, `${title(i)}.md`), text)
}
let long = ''
for (let i = 0; i < 600; i++) long += i % 12 === 0 ? `## ${words(3)}\n\n` : i % 12 === 5 ? `- ${words(9)}\n\n` : `${words(22)}.\n\n`
writeFileSync(join(dir, 'Lang.md'), long)
