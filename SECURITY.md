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
| Listening in on device sync | Two copies of Synapse that sync encrypt everything from end to end (Noise protocol, [Monocypher](https://monocypher.org)), also over plain `http://` and through a proxy. Both screens show a number to compare, so nobody can get in between. Only a device connected this way can sync; a paired phone or an MCP key cannot. Details: [docs/SYNC_DESIGN.md](docs/SYNC_DESIGN.md#encryption) |
| Guessing passwords and codes | Slow password hashes, waiting times after wrong attempts for whoever makes them and a limit for all strangers together, pairing codes that expire and work once. A browser that was signed in before is counted by itself, so strangers cannot keep you out. Changing or removing the password needs the current one |
| Slow or huge requests from strangers | Before the login only small requests are read, and a request that arrives too slowly is ended |
| A vault from somebody else | Links (symlinks) in it are not followed to files outside of it |
| Other websites in your browser | Requests from foreign websites and foreign host names are refused, the login cookie is `HttpOnly` and `SameSite=Strict`, Synapse cannot be put into a frame |
| Notes, imports and AI answers with hidden code | HTML is never taken over, dangerous links are removed, diagrams and formulas run in their safe modes. On top a strict Content-Security-Policy forbids scripts that are not part of Synapse, inline scripts and `eval` |
| Uploaded files | Only images and PDFs can be uploaded. SVG, HTML and unknown files in the vault are offered as a download and never run as a page |
| Broken or manipulated files | Limits for size and nesting; the parsers are tested with random input (fuzzing) and memory checks on every change |
| Visitors of a shared page | Links are off until you switch them on, and only exist on a server with a password. A link has a long random address and shows a saved copy of exactly one note, with its own images. It runs no scripts, sets no cookies, tells search engines to stay away unless you allow them, and slows down password guessing |
| Old copies on a phone | The copy for studying without a connection is deleted when you sign out, when the device was removed or the password changed (at its next contact with Synapse), and with a button in the settings. The part that starts the app offline keeps only the app itself, never notes or answers of the server |
| An AI that was tricked by a text | What it changes in a note cannot load anything from an address that was not there before: new images from websites become links, and diagrams that could load something stay text |
| AI providers | Keys stay on the server and are never sent to the browser. Text only goes to the provider you set up |
| Manipulated updates | Updates come from the GitHub releases of this project, and the SHA-256 checksum has to match. From 0.4.0 on, the app also asks for a signature made on the maintainer's own computer, so a stolen GitHub account is not enough, and never installs an older version |
| A damaged database | What was learned, exams and chats are copied every day into the config folder. A damaged database is replaced by its last good copy at the start. The copies contain your notes, are not encrypted and stay on the same computer |

## What is not protected

- **Your computer.** Notes are plain Markdown files and are not encrypted. Whoever can use your account or the disk can read
  them, and so can every program you run. Use the disk encryption of your system.
- **Without a password, everything on the same computer may use Synapse.** That is how MCP clients connect. On a computer
  shared with others, or on a server, set a password.
- **The network at home.** With a phone or browser as the other device, `http://` is not encrypted; somebody in the same network could read along.
  Use it only in networks you trust, otherwise Tailscale or a reverse proxy with HTTPS (see the [README](README.md#phone-and-other-devices)).
- **A phone or tablet that keeps a copy.** For studying without a connection, its browser stores your notes (up to 3000 notes and 20 MB), the
  cards of the next 7 days and up to 50 MB of images, not encrypted by Synapse. Phones and tablets do this unless you turn it off
  (Settings → General), other computers only if you turn it on, and never the computer Synapse runs on. Whoever can unlock
  the device can read the copy, so use a screen lock. A lost phone that you remove deletes its copy only when it reaches Synapse
  again; as long as it stays offline, the copy stays.
  Ratings and thoughts that were not sent yet survive being signed out by the server, because they exist nowhere else. Ratings contain no
  text of a card. The sign-in page only shows how many are waiting, and offers to delete them. If you sign out yourself with something still waiting, you are asked first.
- **A device you sync with.** It gets all your notes and may change them. Its data is checked like that of a stranger, more than a
  quarter of deleted notes needs your consent, and earlier versions help to undo changes. But remove a lost device on the others at once.
- **Shared pages.** Whoever has the link (and its password, if you set one) can read the page, save it and pass it on. Switching
  the link off does not bring copies back. Without HTTPS others in the network can read along.
- **Images from websites.** A note or a canvas can show an image from the internet. Its server then sees your IP address and when you
  opened the note.
- **What an AI does with your text.** An AI or MCP client that you connect can read and change notes. A manipulated note can
  try to give it instructions. An MCP client can also write images from websites into a note, and can send what it read elsewhere
  by its own means. Earlier versions of notes and the trash help to undo changes.
- **The apps are not signed** by Apple or Microsoft yet. Download them only from the releases of this repository.
- Synapse is made for one person. There are no separate accounts, and it is not made to be reachable from the whole internet
  without HTTPS and a password. Many slow connections at once can still make it unreachable for a while; put a reverse proxy in
  front that waits for the whole request (nginx does that by default).
