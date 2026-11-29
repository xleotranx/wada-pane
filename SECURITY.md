# Security Policy

## Supported versions

Only the latest published release receives security fixes. Pre-1.0 builds are provided as-is; see the [releases page](https://github.com/xleotranx/wada-pane/releases) for the current version.

## Reporting a vulnerability

Please **do not open a public issue** for a security problem. Report it privately through GitHub:

1. Go to the repository's **Security** tab.
2. Choose **Report a vulnerability** (Private vulnerability reporting).
3. Describe the issue, the affected version and platform, and the steps to reproduce.

If private reporting is unavailable, contact the maintainer through the GitHub profile [@xleotranx](https://github.com/xleotranx) and ask for a private channel before sharing details.

You can expect an acknowledgement within a few days and an assessment with a fix plan. Please give us a reasonable window to ship a fix before publishing details.

## What is in scope

Wada Snap is a local desktop app with no network service. Issues of interest include:

- memory-safety bugs reachable from window metadata, saved layouts, workspaces, imported JSON, or SQLite files,
- privilege or permission bypasses (for example snapping elevated windows without consent),
- path handling in import/export or the data directory that could write outside the intended location,
- supply-chain concerns in the build or release workflow.

Reports about third-party components should follow the upstream project's process; they are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
