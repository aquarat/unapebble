# Distinguish Weather setup from a missing forecast

- Status: Accepted
- Date: 2026-12-15 09:36 UTC
- Decided by: agent

## Context

An empty forecast list used to tell the wearer to add a location even
when the phone had provided location keys. Gadgetbridge can send those
keys before a weather provider has supplied any data.

## Decision

When there are no usable forecasts, check phone support and the location
preferences before suggesting a refresh. Don't infer a clock sync failure
from an empty list.

## Consequences

The extra preferences read is confined to the warning path. Missing,
expired and invalid forecasts share a message because the list excludes
all three. Keep the existing checks on timestamps and record contents.
