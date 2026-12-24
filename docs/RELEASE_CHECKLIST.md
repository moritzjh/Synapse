# Before a release

About 20 minutes. Do not release while a point under *Must* is open.

## Must

- [ ] **Checks are green** on the commit that gets the tag: *CI*, *Security*, *Desktop app*, *Docker image*.
- [ ] **Security tab** on GitHub: no open report, no open CodeQL or Dependabot alert that affects what we ship. Close false
      alarms with a reason.
- [ ] **Libraries:** `cd frontend && npm audit --omit=dev` shows nothing high or critical.
- [ ] **Libraries copied into the repository** are not seen by Dependabot. Look for newer versions and advisories:

  | Library | Where | Changed by us |
  |---|---|---|
  | [cpp-httplib](https://github.com/yhirose/cpp-httplib/security/advisories) 0.70.0 | `backend/third_party/httplib.h` | `close_connections()` and a time limit for request bodies, marked `Synapse` |
  | [md4c](https://github.com/mity/md4c/releases) 0.5.3 | `backend/third_party/md4c/` | no |
  | [miniz](https://github.com/richgel999/miniz/releases) 3.0.2 | `backend/third_party/miniz/` | no |
  | [Monocypher](https://monocypher.org/changelog) 4.0.2, release archive SHA-256 `38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c` | `backend/third_party/monocypher/` (with `src/optional/monocypher-ed25519`) | no |
  | [nlohmann/json](https://github.com/nlohmann/json/releases) 3.11.3 | `backend/third_party/json.hpp` | a missing key throws, marked `Synapse` |
  | [ONNX Runtime](https://github.com/microsoft/onnxruntime/releases) 1.22.0 | `scripts/setup_onnxruntime.sh` | no |
  | [webview](https://github.com/webview/webview/releases) 0.12.0 | `backend/CMakeLists.txt` | no |

- [ ] **New since the last release** (`git diff v<last>..HEAD`):
  - every new route in `server.cpp` is behind the guard, and it was decided whether paired devices may use it
  - `public_page.cpp` still is the only way in without a login, and shows nothing but the published page
  - input is checked for type, size and nesting; no file path is built from it unchecked
  - no new `dangerouslySetInnerHTML`, `innerHTML` or `href` with text from notes, imports or an AI
  - no key, password or note text in logs or error messages
  - new places that show notes, imports or AI text are part of `scripts/security-check/run.mjs`
- [ ] **By hand**, with the packages of the draft release: start, open an old vault, pair a phone, log in with a password,
      update from the previous version.

- [ ] **Sign it** with the key whose public part is in `backend/src/update_signature.cpp`. Without this, copies from 0.4.0 on refuse the update:
  1. Download all files of the draft release into an empty folder.
  2. Open your own copy of `scripts/sign-release.html` from your disk (not from GitHub), choose key, version and files.
  3. Upload the `SIGNATURES.txt` it makes to the draft, then publish.

  The key and its password never go to GitHub, into a chat or into this repository. To replace a key, first release a
  version that knows both, signed with the old one.

## If something was found

1. Fix it in the private fork of the advisory, not in a public branch.
2. Add a test that fails without the fix.
3. Release, then publish the advisory with the affected versions and what users should do.

## Run the checks yourself

```bash
# hostile notes, imports and AI answers in a real browser (needs Playwright, see the file)
node scripts/security-check/run.mjs && WITHOUT_CSP=1 node scripts/security-check/run.mjs

# tests with memory checks, then random input (needs clang)
cmake -S backend -B backend/build-dbg -G Ninja -DSYNAPSE_FUZZ=ON -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build backend/build-dbg && ./backend/build-dbg/synapse_tests
mkdir -p /tmp/corpus && FUZZ_TARGET=markdown ./backend/build-dbg/synapse_fuzz -max_total_time=300 /tmp/corpus demo/vault
```
