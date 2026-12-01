# Code Signing Policy

Free code signing provided by SignPath.io, certificate by SignPath Foundation.

## Scope

This policy applies to official Windows release artifacts of **Finily**, specifically:

- `Finily-Setup-x64.exe` (Windows x64 per-user installer)

All signed artifacts are built exclusively by automated GitHub Actions workflows (`.github/workflows/release.yml`) on GitHub-hosted `windows-latest` runners directly from tagged commits in the public repository (`https://github.com/Yorditry2/Finily`). No local or manually built binaries are submitted for signing.

## Team Roles

- **Committers:** [Yorditry2](https://github.com/Yorditry2) (repository owner and maintainer). External contributions may only be submitted through pull requests and are never granted direct commit or signing permissions.
- **Reviewers:** [Yorditry2](https://github.com/Yorditry2) (repository owner and maintainer) reviews all changes and pull requests before they are merged into `main`.
- **Approvers:** [Yorditry2](https://github.com/Yorditry2) (repository owner and maintainer) approves release tags and signing requests for official builds.

## Privacy Policy

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.

For complete details on Finily's offline-first architecture and optional GitHub Releases update checks, see [PRIVACY.md](PRIVACY.md).
