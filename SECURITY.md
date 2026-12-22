# Security

## Reporting a vulnerability

Please do **not** open a public issue. Use **[Report a vulnerability](https://github.com/moritzjh/Synapse/security/advisories/new)**
(tab *Security* of this repository): only the maintainers can read it. German and English are both fine.

Helpful: the version (Settings → Updates), desktop app or Docker, the steps, and what somebody could do with it. A note or a
file that shows the problem is best. Please leave out your own notes and keys, and test only on your own installation.

Synapse is a spare-time project: you should hear back within a week. When the fix is released, the advisory is published and
names you if you like.

## Supported versions

Only the latest release gets security fixes. The app shows when there is a new one; with Docker run
`docker compose pull && docker compose up -d`.

## What is protected

| Against | How |
|---|---|
| Other people in your network | By default Synapse only listens on the computer itself. Other devices have to be paired, or need the password. Paired devices cannot change settings, switch the vault, see AI keys or empty the trash |
| Guessing passwords and codes | Slow password hashes, waiting times after wrong attempts, pairing codes that expire and work once |
| Other websites in your browser | Requests from foreign websites and foreign host names are refused, the login cookie is `HttpOnly` and `SameSite=Strict`, Synapse cannot be put into a frame |
| Notes, imports and AI answers with hidden code | HTML is never taken over, dangerous links are removed, diagrams and formulas run in their safe modes. On top a strict Content-Security-Policy forbids scripts that are not part of Synapse, inline scripts and `eval` |
| Uploaded files | Only images and PDFs can be uploaded. SVG, HTML and unknown files in the vault are offered as a download and never run as a page |
| Broken or manipulated files | Limits for size and nesting; the parsers are tested with random input (fuzzing) and memory checks on every change |
| Visitors of a shared page | Links are off until you switch them on, and only exist on a server with a password. A link has a long random address and shows a saved copy of exactly one note, with its own images. It runs no scripts, sets no cookies, tells search engines to stay away unless you allow them, and slows down password guessing |
| AI providers | Keys stay on the server and are never sent to the browser. Text only goes to the provider you set up |
| Manipulated updates | Updates come from the GitHub releases of this project, and the SHA-256 checksum has to match |

## What is not protected

- **Your computer.** Notes are plain Markdown files and are not encrypted. Whoever can use your account or the disk can read
  them, and so can every program you run. Use the disk encryption of your system.
- **Without a password, everything on the same computer may use Synapse.** That is how MCP clients connect. On a computer
  shared with others, or on a server, set a password.
- **The network at home.** Between paired devices, `http://` is not encrypted; somebody in the same network could read along.
  Use it only in networks you trust, otherwise Tailscale or a reverse proxy with HTTPS (see the [README](README.md#phone-and-other-devices)).
- **Shared pages.** Whoever has the link (and its password, if you set one) can read the page, save it and pass it on. Switching
  the link off does not bring copies back. Without HTTPS others in the network can read along.
- **Images from websites.** A note or a canvas can show an image from the internet. Its server then sees your IP address and when you
  opened the note.
- **What an AI does with your text.** An AI or MCP client that you connect can read and change notes. A manipulated note can
  try to give it instructions. Earlier versions of notes and the trash help to undo changes.
- **The apps are not signed** by Apple or Microsoft yet. Download them only from the releases of this repository.
- Synapse is made for one person. There are no separate accounts, and it is not made to be reachable from the whole internet
  without HTTPS and a password.
