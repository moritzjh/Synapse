# Security review, December 2026

What others learned, what it means for Synapse, and what was decided. Only pages that were opened are cited.

## Facts

- A lockout after wrong passwords must not turn into a way to lock the owner out, and changing a password needs the
  current one: [OWASP Authentication Cheat Sheet](https://raw.githubusercontent.com/OWASP/CheatSheetSeries/master/cheatsheets/Authentication_Cheat_Sheet.md),
  [ASVS 5, chapter 7](https://raw.githubusercontent.com/OWASP/ASVS/v5.0.0/5.0/en/0x16-V7-Session-Management.md).
- Slow requests keep a server busy; a minimum data rate helps:
  [OWASP Denial of Service Cheat Sheet](https://raw.githubusercontent.com/OWASP/CheatSheetSeries/master/cheatsheets/Denial_of_Service_Cheat_Sheet.md).
- Hidden instructions can make an AI write an image address that carries data away when it is shown:
  [OWASP LLM Prompt Injection Prevention Cheat Sheet](https://raw.githubusercontent.com/OWASP/CheatSheetSeries/master/cheatsheets/LLM_Prompt_Injection_Prevention_Cheat_Sheet.md).
- Containers should drop all capabilities and add back what they need, with `no-new-privileges`:
  [OWASP Docker Security Cheat Sheet](https://raw.githubusercontent.com/OWASP/CheatSheetSeries/master/cheatsheets/Docker_Security_Cheat_Sheet.md).
- Joplin ([advisories](https://github.com/laurent22/joplin/security/advisories)) and Memos
  ([advisories](https://github.com/usememos/memos/security/advisories)) both had sessions or tokens that outlived a password change.
- Anki's recent advisories are mostly hostile decks that run code, and a local web server that did not check paths and the
  origin of requests well enough ([advisories](https://github.com/ankitects/anki/security/advisories)).
- Outline's are mostly missing checks of what a key may do, and imports or public pages that take far too long
  ([advisories](https://github.com/outline/outline/security/advisories)).
- Mermaid had several cases of CSS injection through settings and `classDef` in 2026
  ([advisories](https://github.com/mermaid-js/mermaid/security/advisories)).
- The newest advisory for cpp-httplib is fixed in 0.51.0 ([GHSA-vq69-f637-8fhr](https://github.com/yhirose/cpp-httplib/security/advisories/GHSA-vq69-f637-8fhr)); Synapse uses 0.70.

## Conclusions for Synapse

- Imports and the origin check hold up against the kinds of attack Anki had: they are part of `scripts/security-check`.
- The links between files in a vault were not looked at before. A vault is something people download and open.
- The AI may write into a note by itself, so its text is a stranger's text, even if the note is the user's own.

## Decided

- Links that lead out of the vault are not followed, neither for reading nor for writing.
- Wrong passwords are counted per address (behind a proxy the one it reports), for all strangers together, and separately for
  browsers that were signed in before.
- The body of a request has to arrive at 8 KB/s, with a few seconds to spare.
- New images from websites in what an AI writes become links. A diagram that could load something stays text. Asking before
  every change was rejected: the changes can be undone, and people stop reading such questions.
- Keys for AI programs stay valid when the password changes, because every program would have to be set up again. The dialog says so.
- The container keeps four capabilities, which its start script needs. A read-only file system was left out: it was not tested.
