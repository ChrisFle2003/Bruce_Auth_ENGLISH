# Historical Auth implementation and audit records

These reports describe the state and results at their respective dates. Their counts are not current certification or results of this documentation review. Their old `build-auth-*` paths refer to relocated build trees listed in the [archive manifest](../../../archive/2026-12-02/README.md); the binary trees and logs are absent from this copy. Rebuild with the current presets. Follow the [current Auth guide](../README.md) for operation.

| Report | Subject |
|---|---|
| [Implementation ledger](implementation.md) | Initial design and early verification |
| [Verification](verification.md) | Official headers, sanitizers, fuzz and reference comparisons |
| [Production audit](production-audit.md) | Restrictive-umask availability fix and focused boundaries |
| [Resource audit](resource-audit.md) | Snapshot resource use, history and lock duration |
| [Lock audit](lock-audit.md) | KDF slots and optimistic active capture |
| [Stress audit](stress-audit.md) | Interrupted lock publication and synthetic load |
| [Legacy lock recovery](legacy-lock-recovery.md) | Limited automatic repair and manual investigation |

The [power-loss plan](../power-loss-preparation.md) remains unexecuted. None of these historical campaigns was rerun for the current documentation work.
