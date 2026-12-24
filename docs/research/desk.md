# Synapse on the computer, and accessibility (December 2026)

Marked **[read]**: the page itself was opened. Marked **[summary]**: only the summary of a web search was seen, because the
site could not be reached from here. Check those before quoting them. NotebookLM: nothing useful found. Things and Craft: not looked at.

## What the sources say

- Text needs a contrast of 4.5:1, large text 3:1; placeholders count, switched-off buttons do not. [read] [WCAG 1.4.3](https://github.com/w3c/wcag/blob/main/understanding/20/contrast-minimum.html)
- Things to click are at least 24 × 24 px or have that much room around them. [read] [WCAG 2.5.8](https://github.com/w3c/wcag/blob/main/understanding/22/target-size-minimum.html)
- Everything done by dragging also works with simple clicks; keys alone are not enough. [read] [WCAG 2.5.7](https://github.com/w3c/wcag/blob/main/understanding/22/dragging-movements.html)
- A tree is one stop for Tab; arrows, Home, End and first letters move in it. [read] [ARIA practices, tree view](https://github.com/w3c/aria-practices/blob/main/content/patterns/treeview/treeview-pattern.html)
- A dialog keeps Tab inside, closes with Escape and gives the focus back. [read] [ARIA practices, dialog](https://github.com/w3c/aria-practices/blob/main/content/patterns/dialog-modal/dialog-modal-pattern.html)
- Empty pages should say what is going on and lead straight to the first task. [summary] [Nielsen Norman Group](https://www.nngroup.com/articles/empty-state-interface-design/)
- Beginners in Anki report 20–45 minutes until they find simple functions; experienced users call the same window efficient. [summary] [Anki forum](https://forums.ankiweb.net/t/17042), [on first steps](https://forums.ankiweb.net/t/43692)
- Beginners in Obsidian get stuck in the empty vault. [summary] [Obsidian forum](https://forum.obsidian.md/t/111825)
- Linear's redesign: clearer hierarchy, fewer icons, less noise around the content. [summary] [Linear](https://linear.app/now/how-we-redesigned-the-linear-ui)
- 50–75 characters per line are recommended; the evidence is disputed. [summary] [Baymard](https://baymard.com/blog/line-length-readability)
- Recalling beats rereading, more so with feedback and spacing. [summary] [Roediger & Butler 2011](https://pubmed.ncbi.nlm.nih.gov/20951630/)

## What I conclude (own opinion)

Beginners need one next step, not an explanation; experienced users need keys, not more buttons. Both allow fewer things on
the screen. Accessibility and speed for keyboard users are mostly the same work.

## Decided for Synapse

- An empty page has one sentence and one main button. Lists have one main button at most.
- Rare things of a folder are in "⋯". Save appears when there is something to save. The language switch leaves the sidebar with the first note (it stays in the settings).
- Text colours reach 4.5:1 in light and dark; icons have their own, lighter colour.
- Tree, menus, tabs, toolbar and dialogs follow the ARIA patterns. "Move…" lists the folders, so nobody has to drag.
- From 1800 px width the text of a note is 17 px, about 75 characters per line, instead of a wider column.
