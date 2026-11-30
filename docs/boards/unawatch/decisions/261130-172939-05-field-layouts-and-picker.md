# Layouts of 1 to 4 fields on the round display, and the field picker

- Status: Accepted
- Date: 2026-11-30 17:29 UTC
- Decided by: agent

## Context
The round 240×240 display is narrow at the top and bottom. Three stacked fields fill it; a
fourth stacked row would leave values too small to read in motion.

## Decision
- 1, 2 or 3 fields: one row each, stacked, each value in the largest font that fits its band
  of the circle, as before.
- 4 fields: one on top, two side by side in the middle row, where the circle is widest, one at
  the bottom (Garmin's usual four-field layout). The two middle fields' labels drop the unit and
  the heart rate's source, which do not fit.
- A screen's fields are listed in the menu by their place: Top, Middle, Bottom; Left and Right
  for the middle of four.
- Choosing a layout keeps the first fields; added ones get metrics not on the screen yet
  (timer, distance, pace, heart rate, ...). A new screen starts with timer, distance and pace,
  speed on the bike.
- The metric is picked in two steps: the group, then the metric in a radio list with the current
  one marked, the system's option menu. MenuLayer and OptionMenu throughout, with the sport's
  colour for the highlight, following the system theme otherwise.

## Consequences
No new fonts or drawing code; the values fit as the existing fitting chooses.
