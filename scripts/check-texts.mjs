// Checks the English texts (frontend/src/i18n/en): keys that nothing uses, t('…') without English,
// keys that stand in several files, and {placeholders} that differ. Needs frontend/node_modules.
//
//   node scripts/check-texts.mjs
//
// A key counts as used when any string in the app is exactly that text, not only inside t(): many texts sit in
// tables and go through t(name) later. Texts put together from pieces (`…${x}…`) are printed to look at by hand.
import { readdirSync, readFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

const src = resolve(dirname(fileURLToPath(import.meta.url)), '../frontend/src')
const ts = createRequire(join(src, '../package.json'))('typescript')
const files = readdirSync(src, { recursive: true }).map(String).filter((f) => /\.tsx?$/.test(f))
const english = files.filter((f) => /i18n.en.(?!index)/.test(f))
const parse = (f) => ts.createSourceFile(f, readFileSync(join(src, f), 'utf8'), ts.ScriptTarget.Latest, true, f.endsWith('x') ? ts.ScriptKind.TSX : ts.ScriptKind.TS)
const walk = (node, see) => (see(node), ts.forEachChild(node, (n) => walk(n, see)))
const isText = (n) => ts.isStringLiteralLike(n)

const keys = new Map() // text → [[file, English]]
for (const f of english)
  walk(parse(f), (n) => {
    if (ts.isPropertyAssignment(n)) keys.set(n.name.text, [...(keys.get(n.name.text) ?? []), [f.split(/[\\/]/).pop(), n.initializer.text]])
  })

const strings = new Set()
const called = new Map()
const composed = []
for (const f of files.filter((x) => !english.includes(x)))
  walk(parse(f), (n) => {
    if (isText(n)) strings.add(n.text)
    if (!ts.isCallExpression(n) || n.expression.getText() !== 't' || !n.arguments[0]) return
    walk(n.arguments[0], (a) => {
      if (isText(a) && !ts.isElementAccessExpression(a.parent) && !ts.isBinaryExpression(a.parent)) called.set(a.text, f)
      if (ts.isTemplateExpression(a)) composed.push(`${f}: ${a.getText()}`)
    })
  })

// {{…}} is not a placeholder but an example of a cloze
const holes = (s) => [...new Set(s.match(/(?<!\{)\{\w+\}(?!\})/g) ?? [])].sort().join()
const report = (title, list) => (console.log(`${title}: ${list.length}`), list.forEach((l) => console.log('  ' + l)), list.length)
report('put together from pieces', composed)
report('the same in German and English, or missing', [...called].filter(([k]) => !keys.has(k)).map(([k, f]) => `${f}: ${k}`))
const bad =
  report('used by nothing', [...keys].filter(([k]) => !strings.has(k)).map(([k, [[f]]]) => `${f}: ${k}`)) +
  report('in several files', [...keys].filter(([, v]) => v.length > 1).map(([k, v]) => `${k}: ${v.map(([f, e]) => `${f} “${e}”`).join(', ')}`)) +
  report('other placeholders', [...keys].flatMap(([k, v]) => v.filter(([, e]) => holes(k) !== holes(e)).map(([f, e]) => `${f}: ${k} → ${e}`)))
process.exitCode = bad ? 1 : 0
