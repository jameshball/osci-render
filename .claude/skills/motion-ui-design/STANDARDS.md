# osci-motion design standards

These are the numbers and rules a proposal is judged by. Cite them in findings
instead of guessing. Where the app already ships a value, the value is given.
Reuse it before inventing a new one.

## Should it animate?

How often someone meets it decides this.

| Frequency | Examples | Rule |
|---|---|---|
| Every keystroke or shortcut | switching a tool by key, play/pause, undo, nudging a key | No animation. The result is instant. |
| Tens of times a session | hover feedback, the scene tools' names, choosing a row | Short and quiet, 80–170 ms; or none. |
| Occasionally | menus, a panel opening, a sheet, moving the divider | A normal transition, 150–250 ms. |
| Once or rarely | first launch, the start screen, a finished export | Can take longer and carry some character. |

Motion must have a job. The valid jobs are:
- acknowledging an action;
- showing that a state changed, and where;
- keeping track of something that moved;
- pointing at the one place to look.

"It looks nice" is not a job for something seen tens of times a session.

## Timing

| Use | Duration | Shipped value |
|---|---|---|
| Hover wash, press, switch knob | 100–150 ms | `Fade` 120 ms ease-out; switch 140 ms ease-out |
| Tooltip, small popover | 125–200 ms | |
| A container opening | 150–250 ms | scene tools 220 ms |
| A container closing | faster than it opened | scene tools 170 ms |
| A highlight gliding between targets | 150–200 ms | scene tools ring 170 ms |
| Several items appearing together | 8–40 ms between items, total ≤ 100 ms | scene tools names 10 ms apart, 60 ms after the opening starts |

- Keep UI motion under 300 ms in total, delays included.
  - The one exception is an attention flash: a colour change only, played
    once, long enough for the eye to arrive from the edge of the screen.
    The status bar's problem pill holds its peak for 250 ms, then eases out
    over 550 ms, 800 ms in all. A repeat flashes again from the peak.
- An exit is always faster than its entrance.
- A rest before an optional reveal, such as names appearing after the pointer
  rests on the strip, stops accidental triggers. Keep it about 150–200 ms
  (the scene tools wait 180 ms).
- A shorter rest before closing (150 ms) is fine where it stops flicker as
  the pointer crosses a gap. Leaving must never feel held.

## Curves

| Movement | Curve | Shipped |
|---|---|---|
| Entering, opening | a strong ease-out | `cubic-bezier(.22, .8, .25, 1)` |
| Moving across the screen | a strong ease-out glide | `cubic-bezier(.25, .9, .3, 1)` |
| Leaving, closing | ease-in-out with a quick start | `cubic-bezier(.4, 0, .2, 1)` |
| A colour or opacity change on hover | `ease` or ease-out | `Easings::createEase()`, `createEaseOut()` |
| Constant motion (progress) | linear | |

- Never use plain ease-in on UI: it delays the moment the user is watching.
- No bounce or overshoot on chrome.
- Nothing grows from zero size. Start from a scale of about 0.95, with
  opacity, and grow from the trigger rather than from the centre.

## Interruption

People change their mind halfway, so every animation must handle it.

- Animate from where the thing is now, never from where the last animation
  would have ended.
- The state changes on the click or hover; the animation only shows it.
  Never ignore or queue input until an animation finishes.
- Test every animation:
  - reverse it at about 30% and at 70% of the way;
  - toggle it five times quickly (it must end in the last state asked for);
  - retarget it mid-glide.

  Do this in the mockup's scenarios and in the app with
  `OSCI_MOTION_SLOW_ANIMATIONS`.

## Hover and pointer

- Hover never moves a neighbour or pulls a target out from under the pointer.
  Overlays expand over content, not by pushing the layout.
- A hover highlight must read over every fill it can sit on: over a selected
  tool's accent, and over the Scene's picture.
- Everything that responds to hover also responds to being pressed, and
  shows when it is disabled.

## Tooltips

- A tooltip says only what a visible name or icon can't. Examples: a
  consequence ("moving the view moves the camera"), or a key that isn't shown
  elsewhere.
- A tooltip that restates the name is deleted.
- Help that matters while doing something goes where the work is: the
  Scene's hint bar at its bottom, as free look already does. It does not go
  on the button that started it, because the pointer has usually left the
  button by then.
- A tooltip must never cover the next control the user is likely to want.
  If it would, cut it or move the text.

## Words

- Name things by what the user does and sees, not by how the code works:
  "Look through camera", not "Drive camera".
- Use sentence case. No trailing full stop on a short label. No exclamation
  marks.
- An action keeps one name everywhere: in the menu, the button, the undo
  history and the search results.
- Help text answers a question the control raises. If it repeats the
  control, cut it.
- An error says what failed and what to do next. An empty state says what
  to do first.
- Show shortcuts as the app's keycaps, from `motion::ui::keysAtPositions`
  for letter keys, so they follow the keyboard layout.

## The visual floor

- **Tokens only.** Use colours from the palette and sizes from
  `MotionStyle.h`: gap 4, padding 8, control height 24, Properties row 28,
  radii 2/4/6, icons 14/16/18. In mockups use the `motion.css` variables. A
  literal value is a finding.
- **Nested radii.** An inner radius is the outer radius minus the padding
  between them, and never below the small radius.
- **One accent.** Green means on, selected or live. It is never decoration
  and never a second meaning.
- **States.** Every control has idle, hover, pressed, selected or on,
  disabled and keyboard focus. A control that does nothing in the current
  context is hidden or disabled, never left looking live.
- **Fit.** Text fits at the smallest window the app allows, and in a long
  project or file name. Check legibility at 1× as well as 2×.
- **Alignment.** Labels, values and keys each sit in one column. Equal
  things have equal sizes.

## Warning signs in an existing screen

- The same setting reachable in two places that look different. Example: a
  Scope row and a Format setting for one property.
- Icons with no visible name in a place people have to learn.
- A tooltip that repeats the name, or covers the next control.
- A panel, dialog or popup holding something a Properties row could hold.
- A modal where an inline change would do.
- Controls on show when they do nothing in the current context.
- More than one accent colour, or the accent used as decoration.
- A size, colour or font size that isn't a token.
- Motion on a keyboard action, motion over 300 ms, or motion that can't be
  reversed halfway.
- A screen that would make sense in any app. osci-motion's should show the
  picture.

## Review output

Give findings as a numbered list (F1, F2, …), most severe first. Each has:
- a severity:
  - **blocker:** wrong, broken or misleading;
  - **major:** costs the user time or confusion;
  - **minor:** polish;
- where it is;
- what is wrong;
- the fix.

For changes to the existing app, use a table with Before, After and Why
columns, one row each:

| Before | After | Why |
|---|---|---|
| Solid view tooltip "Faces hide the lines behind them" | No tooltip | Clicking it shows the same thing instantly; it covered Free look |
| Strip closes in 220 ms | 170 ms | An exit is faster than its entrance |

Say what was checked: which pictures, frames, sizes and scenarios. Name
anything that was left unchecked.
