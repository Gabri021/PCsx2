# Branches and releases

This repository is for personal use on a Steam Deck. It uses Gitflow and only builds an AppImage for Linux.

| Branch | Made from | Goes into | For |
|---|---|---|---|
| `main` | | | Released versions only |
| `develop` | `main` | | The next version |
| `feature/<name>` | `develop` | `develop` | One change |
| `release/<version>` | `develop` | `main` and `develop` | Last fixes before a release |
| `hotfix/<version>` | `main` | `main` and `develop` | Urgent fix of a released version |

Merge with `--no-ff`. Versions are tagged on `main` as `deck-<major>.<minor>.<patch>`. Never use `v1.2.3`: that turns on
the updater, which would install the official PCSX2.

## Minor release

The owner of the repository decides when there's a new minor version. Nobody else tags one without asking first, AI agents
included.

```
git switch -c release/14.1.0 develop
# last fixes, tests
git switch main && git merge --no-ff release/14.1.0
git tag -a deck-14.1.0 -m "PCSX2 Deck 14.1.0"
git switch develop && git merge --no-ff release/14.1.0
git push origin main develop deck-14.1.0
```

The tag starts `release_appimage.yml`, which puts the AppImage on the Releases page. Only minor versions start it, not patch
versions (`deck-14.1.1`) or major ones (`deck-15.0.0`). If one of those needs an AppImage: Actions > Linux AppImage > Run
workflow.

## Dependencies

The browser engine takes hours to build, so the workflow downloads the finished libraries from this repository. This has to
be repeated only when `build-dependencies-qt.sh` or one of its patches changes. On Ubuntu 24.04 with Node.js 20
or newer (the one of Ubuntu 24.04 is too old):

```
BUILD_FFMPEG=1 BUILD_WEBENGINE=1 .github/workflows/scripts/linux/build-dependencies-qt.sh /w/deps
.github/workflows/scripts/linux/deck-deps.sh pack deps.tar.zst
```

Upload `deps.tar.zst` to a pre-release with the tag `build-deps-<id>`, where the id comes from `deck-deps.sh id`.
