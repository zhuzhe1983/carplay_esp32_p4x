# iAP2 DataStream protocol sources and license

Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI)

Copyright (C) 2025-2026 Lasse Heitgres. LIVI is licensed under
GPL-3.0-or-later, with additional attribution terms under GPL section 7(b).
The repository's [LICENSE](../../LICENSE) contains the GPL text.
The C component adapts protocol framing and package handling from these pinned
sources; bounded buffers, socket ownership, queues, and generation fencing are
local implementations.

- LIVI commit `6f08c8c82634d3ec661b164df91d191c984267bf`:
  [iap_tunnel.rs](https://github.com/f-io/LIVI/blob/6f08c8c82634d3ec661b164df91d191c984267bf/native/crates/livi-cp/src/iap_tunnel.rs),
  [control_cipher.rs](https://github.com/f-io/LIVI/blob/6f08c8c82634d3ec661b164df91d191c984267bf/native/crates/livi-cp/src/control_cipher.rs),
  [NOTICE](https://github.com/f-io/LIVI/blob/6f08c8c82634d3ec661b164df91d191c984267bf/NOTICE).
- Cross-check only: PlayPort commit `9a0882dd0ffe48e467b59d58b12d81391df55ade`,
  [IapTunnel.kt](https://github.com/youcci/playport/blob/9a0882dd0ffe48e467b59d58b12d81391df55ade/protocol/src/main/java/com/shilapi/xcertplay/airplay/IapTunnel.kt)
  and [AirPlayIapTunnelStream.kt](https://github.com/youcci/playport/blob/9a0882dd0ffe48e467b59d58b12d81391df55ade/protocol/src/main/java/com/shilapi/xcertplay/airplay/AirPlayIapTunnelStream.kt).
  This source receives `comm` on type130 and sends iAP bytes through the
  authenticated event-channel `iAPSendMessage` command, unlike LIVI duplex.

LIVI requires the attribution above to remain in documentation and the work's
Appropriate Legal Notices, such as an About screen. The integrating application
must retain that notice; this component does not own an About screen.

This is a source-backed interoperability implementation, not an Apple protocol
specification or an MFi certification claim. The outbound `asyn/cmnd` duplex
profile is retained as an optional generic codec path. Actual iAP integration
uses authenticated event `iAPSendMessage` for uplink, matching both pinned iAP
implementations; the type130 socket supplies authenticated comm downlink.
Hardware/phone interoperability still needs testing. It must not be advertised
as ready based only on portable tests.
