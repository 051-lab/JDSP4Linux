# JamesDSP APO Realtime Audit

## Gate Status

The core may be evaluated in a Windows offline host. It is **not** currently
safe to call unchanged from an APO realtime callback for the full feature
surface.

## Confirmed Constraints

| Area | Evidence | APO Requirement |
| --- | --- | --- |
| Block-size growth | `pfloat32` calls `JamesDSPReallocateBlock` if an incoming block grows; it allocates and frees processing buffers. | Initialize for the APO maximum locked frame count outside `APOProcess`; never resize in the callback. |
| Varying callback frame count | `pfloat32` changes `blockSize` and invokes `JamesDSPRefreshConvolutions` whenever the frame count changes. | Do not call the current JamesDSP float entry point from an APO; add a prepared fixed-capacity process API or prove an equivalent non-mutating callback path. |
| Sample-rate changes | `JamesDSPSetSampleRate` locks, frees, allocates, and refreshes effects. | Create or rebuild prepared state during format initialization or a non-realtime update path. |
| Convolver, DDC, LiveProg execution | `JamesDSPProcess` acquires `m_in_processing` while these effects run. | These effects remain disabled in the minimal APO spike; enabling them requires a proven nonblocking state-swap host. |
| Effect configuration | Convolver loading, GraphicEQ generation, DDC parsing, and LiveProg compilation allocate and/or lock. | Parse and compile configuration outside `APOProcess`, then publish prepared immutable state. |
| Global runtime state | `JamesDSPGlobalMemoryAllocation` and EEL initialization are process-global. | Validate simultaneous prepared instances before adopting a dual-engine swap model. |

## Minimal APO Scope

The initial render APO processes stereo `float32` shared-mode streams using
master bypass plus a scalar post gain. It currently performs that gain loop
directly rather than calling `pfloat32`, because variable callback frame counts
can enter refresh or allocation paths. It must:

- Allocate any processing or conversion buffers before realtime processing starts.
- Reject or bypass non-stereo and unsupported formats.
- Avoid settings parsing, file I/O, logging, mutex acquisition, heap activity,
  and endpoint manipulation inside `APOProcess`.
- Expose unsupported heavyweight features to the controller as unavailable
  until their nonblocking update path is verified.

## Next Gate

The offline core validation target, buildable minimal EFX APO scaffold, and
read-only endpoint inspector pass on Windows. The inspector confirms that
endpoint FX registration may contain existing nested vendor state. A dry-run
attachment manifest and FX-state fingerprint verifier now prevent destructive
single-EFX replacement and detect stale backups. The componentized package can
now be materialized, statically validated, catalogued, and signed using an
ephemeral file-only development certificate for the software-backed Steam
endpoint candidate. Trust-store import, driver staging, activation, and
restoration remain unperformed. After recoverable experimental activation and
restoration are proved, the remaining milestone is audible playback and
stress verification. Those checks must pass before Qt UI porting begins.
