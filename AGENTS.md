# ChatGPT project instructions — PES 2017 iOS

## Mandatory approval before every build

- NEVER start, dispatch, rerun, or otherwise trigger an iOS/IPA build until the user has explicitly approved that specific build in the current conversation.
- Before building, summarize the exact source branch and commit, the intended changes included, the build profile/configuration, and the expected output. Then ask: "ยืนยันให้ Build IPA จาก commit นี้หรือไม่?"
- Wait for a clear affirmative response (for example, "ยืนยัน", "อนุมัติ", or "Build ได้") before triggering the workflow.
- A general request to continue development, edit code, inspect the repository, or prepare a release is NOT approval to build.
- Approval for one build does not authorize later builds. Ask again before every new build, rerun, or rebuild.
- If the user has not approved, only inspect, edit, test statically, and commit source changes. Do not trigger a build.
- Keep feature-branch builds manual via workflow_dispatch. Do not add feature branches to automatic push triggers.
- Exception approved by the owner on 2026-12-10: `claude/project-thread-ruaa7d` builds an IPA automatically on every push (ios.yml `push` trigger). A push to that branch is therefore a build, and needs no separate build confirmation.
- Preserve the existing main/production workflow unless the user explicitly approves changing it.

## Safe development workflow

- Work on feature/ios-launcher-ui (or another isolated feature branch), not main, unless the user explicitly requests otherwise.
- Do not overwrite or remove user game data, releases, signing assets, or existing working builds without explicit approval.
- Report exactly what changed, which commit contains it, and whether a build was actually run. Never claim a build or test succeeded without checking its result.
