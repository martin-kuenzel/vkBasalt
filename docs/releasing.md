# Releasing

## Branches

`main` <- `dev` <- `task/NN-name`

- Every task has its own branch that starts at `dev` and is merged back with a merge commit.
- `dev` goes to `main` through a pull request. `main` only contains released or releasable versions.
- `master` is the old default branch of the original project. GitHub only offers `Run workflow` and reads
  `.github/dependabot.yml` if the files are on the default branch, so `main` should be the default branch
  (*Settings > General > Default branch*, or `gh repo edit --default-branch main`).

## Versions

The versions follow [Semantic Versioning](https://semver.org/). For vkBasalt that means:

| Change | Example | While 0.y.z |
| --- | --- | --- |
| major | existing config files stop working or change their meaning | minor |
| minor | new effects, options or overlay features | minor |
| patch | only fixes | patch |

- `version` in `meson.build` is the only place that defines the version. It is always `X.Y.Z`.
- The tag of a release is `vX.Y.Z`. The workflow fails if it doesn't match `meson.build`.
- The tag of a release candidate is `vX.Y.Z-rc.N`, starting with `rc.1`. `meson.build` already contains the final
  `X.Y.Z` and is not changed between the candidates and the release, so the code that is released is the code that
  was tested.

## Checklist

1. Set the version and complete the changelog on `dev`. The heading needs the date for a release, for a candidate
   `Unreleased` is fine:

   ```
   git switch dev && git pull
   $EDITOR meson.build     # version : 'X.Y.Z'
   $EDITOR CHANGELOG.md    # ## X.Y.Z - YYYY-MM-DD
   tools/release.sh check vX.Y.Z
   tools/release.sh notes X.Y.Z
   git commit -am "release X.Y.Z" && git push origin dev
   ```

2. Optional: publish a release candidate from `dev` and test it with real games.

   ```
   git tag -a vX.Y.Z-rc.1 -m "vkBasalt X.Y.Z-rc.1" && git push origin vX.Y.Z-rc.1
   ```

3. Open the pull request, wait for the CI and merge it with a merge commit:

   ```
   gh pr create --repo martin-kuenzel/vkBasalt --base main --head dev --title "release X.Y.Z" --body ""
   gh pr checks --repo martin-kuenzel/vkBasalt --watch dev
   gh pr merge --repo martin-kuenzel/vkBasalt --merge dev
   ```

4. Tag `main`:

   ```
   git switch main && git pull
   git tag -a vX.Y.Z -m "vkBasalt X.Y.Z" && git push origin vX.Y.Z
   ```

5. Wait for the workflow and [verify](#verifying) the release:

   ```
   gh run list --repo martin-kuenzel/vkBasalt --workflow release.yml
   gh run watch --repo martin-kuenzel/vkBasalt
   ```

6. The next change on `dev` sets the next version in `meson.build` and adds a `## X.Y.Z - Unreleased` section to
   `CHANGELOG.md`.

`--repo` is needed because `gh` might use the original project otherwise. `gh repo set-default martin-kuenzel/vkBasalt`
makes it unnecessary.

## What the workflow does

`.github/workflows/release.yml` starts when a tag `v*` is pushed. `tools/release.sh` contains the actual steps.

1. Check the tag against `meson.build` and `CHANGELOG.md`. The commit of a release has to be on `main`.
2. Build the 64 bit and the 32 bit library and `vkbasalt-shader-check` on Ubuntu 22.04 and run the tests. The result needs glibc 2.34 and
   the libstdc++ of GCC 11 or newer.
3. Create a GitHub release with the notes from `CHANGELOG.md`, `vkBasalt-X.Y.Z-x86_64.tar.gz` and `SHA256SUMS`.
   Release candidates are marked as pre-release.

Only the last job can write to the repository.

For a dry run that only uploads the files as an artifact of the run:

```
gh workflow run release.yml --repo martin-kuenzel/vkBasalt --ref dev
```

To build the tarball locally, install the packages listed in `release.yml` and run `tools/release.sh build X.Y.Z out`.
It needs the glibc of your own distro then.

## Verifying

```
gh release download vX.Y.Z --repo martin-kuenzel/vkBasalt --dir release && cd release
sha256sum --check SHA256SUMS
mkdir -p ~/.local && tar -xzf vkBasalt-X.Y.Z-x86_64.tar.gz -C ~/.local
VK_LOADER_DEBUG=layer ENABLE_VKBASALT=1 vkcube 2>&1 | grep -i vkbasalt
```

The output has to contain `Insert instance layer "VK_LAYER_VKBASALT_post_processing"` with a path in `~/.local`.

The tarball can be extracted into any prefix. The Vulkan loader looks for layers in `~/.local`, `/usr/local` and `/usr`.
For other prefixes add `PREFIX/share` to `XDG_DATA_DIRS`. If the layer is also installed by the distro, only one of
them is loaded. To uninstall it again:

```
tar -tzf vkBasalt-X.Y.Z-x86_64.tar.gz | (cd ~/.local && xargs rm)
```

## If a release fails

- **A problem of GitHub**, e.g. a failed download: `gh run rerun RUN_ID --failed --repo martin-kuenzel/vkBasalt`.
- **The workflow failed before the release was published:** nobody has used the tag yet, so it can be replaced.
  Delete it, fix the problem and continue with step 3 of the checklist, or step 2 for a candidate:

  ```
  gh release delete vX.Y.Z --repo martin-kuenzel/vkBasalt --yes    # only if a draft was left behind
  git push origin :refs/tags/vX.Y.Z && git tag -d vX.Y.Z
  ```

- **The release is published but broken:** never move or reuse its tag. Fix it in a new patch version, and mark the
  broken one:

  ```
  gh release edit vX.Y.Z --repo martin-kuenzel/vkBasalt --prerelease --notes "Broken, use a newer version instead."
  ```
