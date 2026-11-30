# Held Up opens the Sport menu, on the ready screen and during an activity

- Status: Accepted
- Date: 2026-11-30 17:29 UTC
- Decided by: maintainer

## Context
The Sport apps had no settings: Up on the ready screen opened the heart rate strap's list, and
held Up and Down zoomed the map. Garmin watches open their menu by holding Up, wherever they are.

## Decision
- Holding Up opens the menu from the ready screen and from every screen of an activity, the map
  included. Short presses keep their meaning: Up and Down change screens, Select pauses, Back
  closes a lap.
- The top of the menu shows the time of day, the battery, the GPS (off, searching with the
  satellites, or a fix with satellites and HDOP and a quality bar of four), the wrist's heart
  rate and the strap's (name, connected, contact, rate).
- Below: Data screens, Heart rate strap (pair or forget, moved here from Up on the ready screen),
  Auto pause, Auto lap, and during an activity Zoom the map; with a route stored, Route shown
  or hidden and Clear the route.

## Consequences
The ready screen says "Hold UP: menu". The map's zoom moved into the menu (261130-172939-03).
Recording carries on while the menu is open; its status refreshes every second.
