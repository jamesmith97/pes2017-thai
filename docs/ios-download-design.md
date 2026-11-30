# iOS Game Download and Install Design

## Scope

Add a native iOS download flow to the existing UIKit launcher. Do not use the desktop SDL/ImGui launcher for iOS. The existing iOS app is `runtime/ios/app.mm`; CMake already includes `runtime/ios/*.mm`.

The flow has two sources:
1. A project-provided PES 2017 ISO URL.
2. A URL entered by the player.

The downloaded image is passed to the existing `install::InstallFrom` implementation. Do not duplicate XDVDFS parsing or file extraction in the downloader.

## Existing integration points

- `PESViewController::showGameManager` owns the current Game Manager action sheet.
- `g_paths.cache` is the app's Caches directory; use it for temporary download data.
- `g_gameFolder` is `Documents/game`.
- `install::InstallFrom(path, error, report, user)` validates the disc, checks the expected XEX, requires non-empty CPK content, checks destination free space, writes an `.installing` guard, and atomically commits extracted files.
- `InstallReport` and `g_installText` already provide the install-progress path.
- iOS sources are picked up by the CMake glob for `runtime/ios/*.mm`.

## Required implementation

### Native download manager

Implement a dedicated Objective-C++ module using `NSURLSessionDownloadTask`:
- Accept HTTPS URLs only.
- Reject URL user-info, localhost, loopback, link-local and private literal IP addresses.
- Revalidate every redirect; permit HTTPS redirects only.
- Enforce a configurable maximum download size (initial default 20 GiB).
- Check available Caches volume space before starting; when Content-Length is known, require that size plus a safety margin.
- Track received bytes, expected bytes, elapsed time and current speed.
- Support pause/resume using NSURLSession resume data when the origin supports byte ranges. Clearly report when resume data is unavailable.
- Download to a temporary `.part` file; only publish a completed file after the HTTP response and file-size checks pass.
- Never treat a filename or Content-Type as proof that the file is a valid ISO.
- Calculate SHA-256 while reading the completed file. If a trusted expected digest is configured/provided, compare it before installation. A locally calculated digest alone is an integrity record, not proof of authenticity.
- Do not persist user-entered URLs or credentials.

### UIKit flow

Add a Game Store entry under Game Manager, not a fourth home-screen button:
- Project download action.
- Text field for a player's own URL.
- URL validation error shown before download.
- Progress percentage, downloaded/total size, speed, and state.
- Pause, resume and cancel controls.
- Completion state with the calculated SHA-256.
- Start installation only after download validation succeeds.
- Keep the existing manual ISO import option as a fallback.

### Install handoff

- Download to Caches, not Documents, to avoid permanently retaining an 8.7+ GB duplicate.
- Check free space for both the download and the installer's extracted game files before starting.
- On successful download validation, invoke the existing `install::InstallFrom` on a worker thread.
- Preserve the downloaded image only if the user explicitly chooses to keep it; otherwise remove it after a successful install.
- On install failure, keep the completed image long enough to allow retry, and show the installer's exact error.
- Never mark the game ready until the existing `IsGameInstalled()` check passes.

## Acceptance tests (must run before an IPA build)

1. Valid HTTPS direct-download URL: completes, correct byte count and SHA-256.
2. Project Google Drive URL: handles confirmation/quota/permission pages; rejects HTML responses instead of saving them as ISO.
3. User URL returning 403/404/5xx: clear error; no installer invocation.
4. Redirect to HTTP or local/private address: rejected.
5. Unknown Content-Length: bounded download still works and enforces maximum size.
6. Insufficient storage: rejected before downloading.
7. Pause/resume with Range-capable origin: resumes without restarting and final hash matches.
8. Origin without resume support: resume is reported unavailable; no corrupted partial file is installed.
9. Truncated/corrupt/non-Xbox ISO: existing installer rejects it; game-ready state remains false.
10. Valid ISO: existing installer extracts the game and `IsGameInstalled()` returns true.
11. Cancel during download/install: no partial file is treated as complete; installer guard behavior remains correct.
12. App termination/relaunch: stale partials are safely detected and never auto-installed.

## Build gate

This design and source work do not authorize an IPA build. Build only after implementation review and the user's separate explicit approval.
