# Speed with many notes

Measured on 24 December 2026 with `scripts/speed/` (generated vaults, 5,000 cards, one note of 600 blocks).
Machine: 4 virtual processors (Intel Xeon 2.30 GHz), 15 GB memory, Linux 6.18, Chromium without a window. Others worked on it at the
same time, so differences below about a fifth mean nothing. "Before" is cfa1b98; both were measured one after the other.
"After" also contains what others changed on main until aab474e. Phone: 390×844, processor 4 times slower, 1.6 Mbit/s, 150 ms delay.

    node scripts/speed/server.mjs backend/build/synapse 10000
    node scripts/speed/app.mjs backend/build/synapse 2000 phone

| | Before | After |
|---|---|---|
| **Phone, 2,000 notes:** first page, nothing cached | 4.8 s, 453 KB | 2.1 s, 227 KB |
| first page, again | 3.7 s, 265 KB | 0.8 s, 33 KB |
| key in the long note, main thread | 63 ms | 35 ms |
| open the long note | 1.2 s | 0.7 s |
| requests per minute: start page / in a note / hidden | 66 / 84 / 60 | 15 / 12 / 0 |
| KB per minute: start page / in a note / hidden | 138 / 179 / 129 | 7 / 6 / 0 |
| open graph that nobody touches, main thread per minute | 32 s | 9 s |
| **Desktop, 10,000 notes:** requests per minute: start page / in a note / hidden | 72 / 80 / 60 | 24 / 12 / 0 |
| KB per minute: start page / in a note / hidden | 538 / 576 / 532 | 12 / 6 / 0 |
| key in the long note, main thread | 23 ms | 18 ms |
| … with 2,000 notes | 19 ms | 9 ms |
| open graph that nobody touches, main thread per minute | 12.8 s | 5.9 s |
| **Server:** idle without a window, 10,000 notes (median of 3) | 3.8 % | 1.9 % |
| … 2,000 notes | 0.8 % | 0.3 % |
| first start, reads all files, 10,000 notes (median of 3) | 9.8 s | 8.6 s |
| … 2,000 notes | 2.2 s | 1.5 s |

Not different within the noise: later starts (0.2 s with 10,000 notes), first page on the desktop, Ctrl+K, start of learning, saving, memory.
On the server with 10,000 notes: list of notes 50 ms, graph 100 ms, search 7–15 ms, exams 53 ms, review queue 58 ms.

## Decisions

- Windows ask for `/api/state`, a number of 50 bytes that changes with every write, and for the rest only if it is another one,
  or after a minute, because cards become due without a write. Not pushed: every open window would hold one of the server's threads.
- A hidden window asks for nothing and looks at once when it is shown again.
- Answers are compressed for other devices only (miniz, MIT), and not where access is concerned.
- The list of notes is asked for before the scripts of the app have run, which saves one wait on a slow connection.

## Left

- A phone still loads 4.5 MB after the first page: the other pages, and the copy for the time without a connection.
- `/api/tree` is put together in full (50 ms with 10,000 notes) even if the answer is "unchanged"; it is just asked for far less often.
- The first start could answer before all files are read.
- Not measured: a real phone, its battery, Windows, macOS, and indexing with an embedding model.

No sources are cited: the pages looked for could not be opened from the machine this was done on.
