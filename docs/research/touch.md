# Synapse on phones and tablets

Only pages that were opened are cited. The grip studies, WCAG 2.2, and the reviews and forums of other card apps could not be opened from here, so nothing below rests on them.

## What the sources say

- Flashcard apps make little use of the "short, sparse, and mobile opportunities" of a day; adaptive cards worked even while walking and distracted. [Microsoft Research, MemReflex](https://www.microsoft.com/en-us/research/publication/memreflex-adaptive-flashcards-for-mobile-microlearning/) (abstract only)
- Touch targets: at least 48 × 48 dp on [Android](https://developer.android.com/guide/topics/ui/accessibility/apps); 44 × 44 pt by default and 28 × 28 pt at least on [iOS and iPadOS](https://developer.apple.com/design/human-interface-guidelines/accessibility), which also asks for alternatives to gestures.
- Gestures add to visible controls, do not replace them, and stay clear of those of the system. [Apple, Gestures](https://developer.apple.com/design/human-interface-guidelines/gestures)
- Show what an undo brought back. [Apple, Undo and redo](https://developer.apple.com/design/human-interface-guidelines/undo-and-redo)
- Respect safe areas, and decide by the size of the window, not by the device. [Apple, Layout](https://developer.apple.com/design/human-interface-guidelines/layout)
- List and detail side by side only on wide windows. [Android, Canonical layouts](https://developer.android.com/develop/ui/compose/layouts/adaptive/canonical-layouts) Navigation at the bottom when narrow, a rail at the side when wide. [Android, Adaptive navigation](https://developer.android.com/develop/adaptive-apps/guides/build-adaptive-navigation)
- Developers report that on iOS 26 fixed elements can stay out of place after the keyboard closes. [Apple forum](https://developer.apple.com/forums/thread/800125)

## What we conclude (our judgement, not measured)

- An interruption is the normal case: the app has to come back to the same card.
- One thumb has to be enough, and a wrong tap must be easy to take back.
- A tablet should use its width for two things that belong together, not for bigger margins.

## What was decided

| | Decision |
|---|---|
| Phone, studying | Tap shows the answer. After that a swipe to the right is "Gut", to the left "Nochmal"; the four buttons stay. Swipes from the edge of the screen are left to the system. |
| Undo | The last rating waits on the device until the next one, or until the app is left. So undo needs nothing from the server. The last card of a round has no undo. |
| Interruption | The page and the round are kept on the device for 30 minutes, and deleted when signing out. |
| End of a round | What was done, "Fertig", and the difficult cards again if there were any. No streaks and no reminders. |
| Phone on its side | The card at the left, the buttons at the right. |
| Writing | One bar above the keyboard: card, insert, undo. With a selection the format bar takes its place. |
| Lists | Holding a row opens its menu from the bottom on a phone, also where the browser reports no long press. On tablets the open row shows "⋯". |
| Tablet | A rail instead of the sidebar while studying. On its side, a PDF opens next to the note. |

## Needs a real iPhone, iPad and Android phone

The keyboard and the iOS 26 report above, the notch on its side, card swipes next to the back gesture, the system's own text menu over the format bar, coming back after the system has closed the app, and an iPad with a hardware keyboard.
