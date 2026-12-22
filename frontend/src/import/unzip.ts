import { unzipSync } from 'fflate'
import { t } from '../i18n'

const MAX_BYTES = 2 * 1024 ** 3
const MAX_FILES = 200_000

/** Unpacks a zip, but refuses one that claims to unpack to more than a browser tab can hold ("zip bomb"). */
export function unzip(data: Uint8Array): Record<string, Uint8Array> {
  let bytes = 0
  let files = 0
  return unzipSync(data, {
    // fflate never writes more than the size announced here
    filter: (f) => {
      bytes += f.originalSize
      if (bytes > MAX_BYTES || ++files > MAX_FILES) throw new Error(t('Die Datei ist zu groß zum Importieren. Teile den Export in kleinere Teile auf.'))
      return true
    },
  })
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
