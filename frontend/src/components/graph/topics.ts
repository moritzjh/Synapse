/** Groups notes by what they are about: densely connected parts of the graph become a topic. */

interface Edge {
  source: number
  target: number
  weight: number
}

const MIN_TOPIC = 3
const MAX_PASSES = 20

/**
 * Greedy modularity clustering (the local-moving phase of Louvain): every note repeatedly joins the
 * neighbouring topic it is tied to most strongly, compared with what chance would give.
 * Returns note id → id of the note that names the topic (its best connected one). Notes in topics
 * of fewer than three are left out. The result does not depend on the order of the input.
 */
export function topics(ids: number[], edges: Edge[]): Map<number, number> {
  const adj = new Map<number, Map<number, number>>(ids.map((id) => [id, new Map()]))
  let total = 0
  for (const e of edges) {
    const a = adj.get(e.source), b = adj.get(e.target)
    if (!a || !b || e.source === e.target) continue
    a.set(e.target, (a.get(e.target) ?? 0) + e.weight)
    b.set(e.source, (b.get(e.source) ?? 0) + e.weight)
    total += 2 * e.weight
  }
  const strength = new Map([...adj].map(([id, n]) => [id, [...n.values()].reduce((s, w) => s + w, 0)]))
  const topic = new Map(ids.map((id) => [id, id]))
  const sum = new Map(strength)
  const order = [...ids].sort((a, b) => strength.get(b)! - strength.get(a)! || a - b)

  for (let pass = 0, moved = total > 0; moved && pass < MAX_PASSES; pass++) {
    moved = false
    for (const id of order) {
      const k = strength.get(id)!
      if (!k) continue
      const own = topic.get(id)!
      sum.set(own, sum.get(own)! - k)
      const ties = new Map<number, number>([[own, 0]])
      for (const [other, w] of adj.get(id)!) ties.set(topic.get(other)!, (ties.get(topic.get(other)!) ?? 0) + w)
      let best = own
      let bestGain = ties.get(own)! - (k * sum.get(own)!) / total
      for (const [c, w] of ties) {
        const gain = w - (k * sum.get(c)!) / total
        if (gain > bestGain + 1e-9) {
          best = c
          bestGain = gain
        }
      }
      sum.set(best, sum.get(best)! + k)
      if (best !== own) {
        topic.set(id, best)
        moved = true
      }
    }
  }

  const members = new Map<number, number[]>()
  for (const id of order) members.set(topic.get(id)!, [...(members.get(topic.get(id)!) ?? []), id])
  const out = new Map<number, number>()
  for (const ns of members.values()) {
    if (ns.length < MIN_TOPIC) continue
    const inside = (id: number) => [...adj.get(id)!].reduce((s, [o, w]) => s + (ns.includes(o) ? w : 0), 0)
    const hub = ns.reduce((a, b) => (inside(b) > inside(a) ? b : a))
    for (const id of ns) out.set(id, hub)
  }
  return out
}
