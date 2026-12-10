# ChatGPT project instructions — PES 2017 iOS

## Builds (owner's decision, 2026-12-10)

- Agents may start iOS/IPA builds on their own, without asking first, whenever a change is ready to test on the phone. No per-build confirmation is needed.
- `claude/project-thread-ruaa7d` builds automatically on every push (ios.yml `push` trigger; docs-only pushes are skipped). Other branches can be built with workflow_dispatch.
- After every build, report the source branch and commit, what the build contains, whether it succeeded (check the run's result), and the link to its release.
- Do not change the main/production workflow's triggers unless the owner asks.

## Safe development workflow

- Work on feature/ios-launcher-ui (or another isolated feature branch), not main, unless the user explicitly requests otherwise.
- Do not overwrite or remove user game data, releases, signing assets, or existing working builds without explicit approval.
- Report exactly what changed, which commit contains it, and whether a build was actually run. Never claim a build or test succeeded without checking its result.
