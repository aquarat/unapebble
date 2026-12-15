# Try the Pebble app's Gabbro setting before changing the watch identity

- Status: Accepted
- Date: 2026-12-15 09:36 UTC
- Decided by: agent

## Context

The released v4.47.0-una.2 reports hardware platform zero. The version
reply also describes the Gabbro app platform, but the Pebble app at
`coredevices/mobileapp` revision `1117046` uses the hardware number for
this lookup. It defaults to Emery for unknown hardware.

## Decision

Test the phone's **Watch type for unknown devices** setting with GABBRO.
Keep the hardware number distinct from any production Round 2 revision.

## Consequences

The phone can select round apps without treating UNA as a target for
Round 2 firmware updates. The setting affects other unknown watches too.
Test notifications separately: both types use the same pairing choices.
The result on a watch is still pending.
