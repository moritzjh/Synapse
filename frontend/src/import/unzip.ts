import { unzipSync } from 'fflate'
import { Decompress } from 'fzstd'
import { t } from '../i18n'

const MAX_BYTES = 2 * 1024 ** 3
const MAX_FILES = 200_000

/** How much one import may still unpack, shared by everything that is packed inside of each other. */
export interface Budget { bytes: number; files: number }
export const budget = (): Budget => ({ bytes: MAX_BYTES, files: MAX_FILES })

function take(left: Budget, bytes: number, files = 0) {
  left.bytes -= bytes
  left.files -= files
  if (left.bytes < 0 || left.files < 0) throw new Error(t('Die Datei ist zu groß zum Importieren. Teile den Export in kleinere Teile auf.'))
}

/** Unpacks a zip, but refuses one that claims to unpack to more than a browser tab can hold ("zip bomb"). */
export function unzip(data: Uint8Array, left = budget()): Record<string, Uint8Array> {
  return unzipSync(data, {
    // fflate never writes more than the size announced here
    filter: (f) => {
      take(left, f.originalSize, 1)
      return true
    },
  })
}

/** The same for zstd: piece by piece, because its size need not be announced. */
export function unzstd(data: Uint8Array, left: Budget): Uint8Array {
  const pieces: Uint8Array[] = []
  let size = 0
  const stream = new Decompress((piece) => {
    take(left, piece.length)
    size += piece.length
    pieces.push(piece)
  })
  for (let i = 0; i < data.length; i += 65536) stream.push(data.subarray(i, i + 65536), i + 65536 >= data.length)
  if (pieces.length === 1) return pieces[0]
  const out = new Uint8Array(size)
  let at = 0
  for (const p of pieces) {
    out.set(p, at)
    at += p.length
  }
  return out
}

/** Names of the files in a zip, without unpacking it. */
export function zipNames(data: Uint8Array): string[] {
  const names: string[] = []
  unzipSync(data, {
    filter: (f) => {
      if (names.length < MAX_FILES) names.push(f.name)
      return false
    },
  })
  return names
}
