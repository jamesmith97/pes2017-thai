# Reusable Game Installer Architecture

## Goal

Evolve the PES 2017 installer into a reusable, title-agnostic installation pipeline that can be configured for future game-port projects. The engine must not contain PES-specific filenames, hashes, archive rules, URLs, or UI strings. A game integration supplies those policies.

## Current implementation (baseline)

- `install::Source` is already a random-access source abstraction: enumerate relative files and read a byte range from a file.
- The XDVDFS image and extracted-folder readers implement that abstraction in `launcher/disc.cpp`.
- The Android installer currently owns PES-specific executable validation, CPK selection, destination policy, free-space checks, temporary-file writes, cancellation, and progress reporting in `runtime/install/install.cpp`.
- The current installer copies selected files in chunks and atomically renames each completed `.part` file. This is safe chunked copying, **not** streaming installation from an unfinished network download.
- XDVDFS requires random access to directory metadata and file extents. A network-backed source therefore needs a seekable/range-capable transport or a completed local image; a sequential HTTP stream cannot safely pretend to be a random-access source.

## Target module boundaries

1. **Source adapters** — local ISO/XISO, extracted folder, archive, and (later) HTTP range source. Contract: enumerate immutable file metadata and provide bounded random reads.
2. **Game profile** — title-specific rules only: required files, allowed extensions, executable identity/hash checks, destination layout, and optional post-install steps.
3. **Install planner** — validates paths, detects case-insensitive collisions, calculates required bytes, identifies reusable destination files, and produces an immutable plan before writing.
4. **Install executor** — copies plan entries in bounded chunks, supports cancellation, writes to temporary siblings, verifies completed output, and atomically publishes files.
5. **Storage backend** — destination creation, free-space reporting, safe path resolution, atomic replace, and cleanup. Platform-specific implementation for iOS/Android/desktop.
6. **Progress/event reporter** — typed phase, current item, bytes completed/total, throughput samples, and structured errors. UI is a subscriber, not part of the engine.
7. **Recovery journal** — records plan identity and completed entries so an interrupted install can resume only after revalidating source identity and destination contents.

## Required invariants

- Never mark an installation ready until every required entry is verified and the install journal/guard is finalized.
- Never follow source or destination symlinks outside the selected roots.
- Never trust file size alone as proof that an existing destination file matches.
- Never report a percentage using a total from a different phase.
- Cancellation leaves either the prior complete file or no published replacement; temporary files are cleaned up.
- Source adapters must reject out-of-range reads and malformed metadata.
- A profile cannot bypass common path, space, or integrity checks.

## Streaming terminology

- **Chunked copy**: read a completed source in bounded blocks and write the destination incrementally. The current code does this.
- **Install while downloading**: requires a seekable partial-file source or HTTP range support plus a source manifest/known length. It is not implemented yet.
- **Play before all game data is local**: requires the game runtime to support on-demand asset reads and tolerate missing/not-yet-fetched content. This is a separate runtime/VFS feature, not just an installer optimization.

## Implementation sequence

1. Separate generic plan/execution from PES profile rules without changing current validation behavior.
2. Introduce typed phase/progress events and ensure each phase has its own denominator.
3. Add deterministic unit tests for path validation, plan generation, cancellation, partial writes, and resume.
4. Add a seekable partial-image source and only enable it when the downloader can prove byte-range support and stable object identity.
5. Benchmark on-device read/write throughput and tune chunk size based on measurements.
6. Consider on-demand game asset streaming only after confirming the game filesystem access path can be virtualized safely.

## Acceptance criteria

- Existing PES 2017 ISO and extracted-folder installation remain compatible.
- Interrupted installs never launch as complete.
- Reinstall skips only byte-identical verified files.
- Progress is monotonic within each phase and labels the active phase.
- Automated tests cover malformed images, short reads, low storage, cancellation, and recovery.
- A second game can provide a profile and source adapter without copying PES-specific installer logic.
