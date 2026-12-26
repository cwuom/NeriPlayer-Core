# Dependency updates

English | [中文](./README_ZH.md)

[Renovate](https://docs.renovatebot.com) looks for new versions and opens pull requests. It never merges anything. [policy.json5](./policy.json5) holds the rules for all three repositories. Each repository adds its own groups and version ties in `.github/renovate.json5`:

- [NeriPlayer](https://github.com/cwuom/NeriPlayer/blob/master/.github/renovate.json5)
- [NeriPlayer Desktop](https://github.com/cwuom/NeriPlayer-Desktop/blob/main/.github/renovate.json5)
- [this repository](../.github/renovate.json5)

A change in `policy.json5` takes effect in all of them after the merge.

## What it does

| Update | What happens |
| --- | --- |
| Patch and minor versions | Monday morning (UTC+8), one pull request for patches and one for minor versions, once a version is seven days old |
| Major versions, and minor versions of 0.x | Listed in the dashboard, no pull request until someone ticks the box |
| Build tools, playback, storage and other parts that CI cannot judge | The same, together with everything that has to move at the same time. The pull request says what to check by hand |
| Known vulnerabilities | A pull request right away, five at a time |

At most three ordinary pull requests are open at once. The dashboard is an issue named "Dependency Dashboard" in each repository. It lists everything Renovate has found.

## Everyday use

- **Start an update that waits for approval**: tick its box in the dashboard. The pull request appears on the next run, whatever the day.
- **Refuse a version**: close the pull request. Renovate does not open it again for that version.
- **Never take a dependency beyond some version**: add a rule with `allowedVersions` or `enabled: false`, and write the reason in `description`.
- **Update a version by hand**: just do it, Renovate notices.

## Changing the rules

- Rules further down override the ones above. The rules of a repository come after the shared ones.
- A rule with `dependencyDashboardApproval: true` also needs a `groupName` (`null` for a pull request of its own). Without it, the whole group the dependency belongs to waits for approval.
- Versions in scripts, workflows and container files are followed when the line above names the source. The pattern is in `customManagers`:

  ```bash
  # renovate: datasource=github-releases depName=pytorch/executorch extractVersion=^v(?<version>.+)$
  readonly EXECUTORCH_VERSION=1.5.1
  ```

- CI checks the syntax. To see which updates the rules lead to, run this in a checkout. It only reads, and the list is under `packageFiles with updates`:

  ```bash
  LOG_LEVEL=debug npx --yes --package renovate@45 -- renovate --platform=local --dry-run=lookup
  ```

  GitHub Actions and other versions hosted on GitHub are skipped unless `GITHUB_COM_TOKEN` holds a token. One without any permission is enough.

Automatic merging is off. None of the repositories has required checks, so an automatic merge would not wait for CI. Set those up first, then start with test and lint tools only.

## Not covered

| What | Why | Who moves it |
| --- | --- | --- |
| `NeriPlayer-Core` submodule in the clients | Only commits, no versions | Dependabot, see `.github/dependabot.yml` in the clients |
| Other submodules | The lyrics and interface forks are pinned to branches that are ahead of their `main`. The Listen Together server has to match the protocol of the app | By hand |
| JDK, Android NDK, CMake and SDK levels | They define the build target | By hand |
| Ubuntu 22.04 in the desktop builds | Sets the oldest supported glibc | By hand |
| `dtolnay/rust-toolchain` | Uses branch names as versions | By hand, together with the Rust version |
| llvm-mingw, Flatpak runtime and shared modules | Pinned with a checksum or commit that has to be checked | By hand |
| Models and their runtimes | Released separately, with checksums in the clients | By hand |
