import { lang } from '../i18n'

/** A note that shows what Synapse is about: written like any other, and learned a minute later. */
export const example = lang === 'de'
  ? {
      title: 'So lernst du mit Synapse',
      markdown: `Das ist eine ganz normale Notiz. Ändere sie, wie du magst, oder lösche sie später.

## Aus Zeilen werden Karten

Ein \`>>\` zwischen Frage und Antwort genügt:

Wo speichert Synapse deine Notizen? >> Als normale Textdateien auf deinem eigenen Computer

Mit \`::\` wird ein Begriff in beide Richtungen abgefragt:

Verteiltes Wiederholen :: Kurz bevor du etwas vergisst, wirst du wieder danach gefragt

Und mit geschweiften Klammern entsteht ein Lückentext:

Die Hauptstadt von Australien ist {{Canberra}}.

## Jetzt du

- [ ] Klicke links auf **Lernen** und beantworte die Karten
- [ ] Schreibe hier drunter eine eigene Karte
- [ ] Tippe \`/\` in eine leere Zeile: Überschriften, Bilder, Tabellen, Formeln
- [ ] Öffne ein PDF, markiere einen Satz und mache daraus eine Karte
`,
    }
  : {
      title: 'How to learn with Synapse',
      markdown: `This is an ordinary note. Change it as you like, or delete it later.

## Lines become cards

A \`>>\` between question and answer is enough:

Where does Synapse keep your notes? >> As plain text files on your own computer

With \`::\` a term is asked in both directions:

Spaced repetition :: You are asked again just before you would forget something

And curly brackets make a gap in the text:

The capital of Australia is {{Canberra}}.

## Your turn

- [ ] Click **Study** on the left and answer the cards
- [ ] Write a card of your own below
- [ ] Type \`/\` in an empty line: headings, pictures, tables, formulas
- [ ] Open a PDF, mark a sentence and turn it into a card
`,
    }
