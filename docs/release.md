# Releasing MacAndreas

A release is one notarized `MacAndreas.zip` on GitHub, plus `MacAndreas-dSYM.zip` (symbols for
crash reports). Installed copies ask the GitHub releases API once a day (Updates tab → "Check for
new versions once a day") and, when a newer version is out, show a notification and a Download
button for `MacAndreas.zip`; players replace the app themselves. Signing and notarizing happen on
your Mac, never in CI.

```bash
tools/release.sh 0.1.0 --notes notes.md
```

## What the script does

1. Checks that you are on `main`, the tree is clean and pushed, the tag is new, the analysis data
   is committed, `ld64.lld` (Homebrew `lld@22`) and Remill are present, a Developer ID certificate is in the keychain, the notary profile works and `gh` is signed in.
2. Builds the release preset into `build/release-app` with `MACANDREAS_VERSION`. The bundle must
   contain `ld64.lld`, Remill's `x86.bc` and the analysis data, and nothing in it may link into
   Homebrew or `.cache/`.
3. Runs `tools/repo-guard/repo_guard.py --release` on the bundle: binaries only at the paths in
   `tools/repo-guard/release-allow.txt`, no PE files, game assets or conversion outputs.
4. Signs inside out with hardened runtime and a timestamp: the dylibs in `Frameworks/`,
   `ld64.lld`, `sa-recomp`, `sa-verify`,
   `sa-host` (with `launcher/sa-host.entitlements`, which disables library validation so it can
   load the game library each player converts and signs ad hoc), then the app.
5. Zips with `ditto`, notarizes with `notarytool --wait`, staples, checks with `spctl` and zips
   the stapled app again.
6. Asks before tagging `vX.Y.Z`, pushing the tag and creating the GitHub release with the zip
   and the dSYM. The release notes get a link to the tagged source. The asset must stay named
   `MacAndreas.zip`: that is what the app's Download button looks for.

`--dry-run` does all of the checks and the build, signs ad hoc, and skips notarizing, tagging
and publishing.

Release candidates use `--prerelease` and a dotted suffix, so they sort by number:
`0.1.0-rc.1`, `0.1.0-rc.2`. Builds of a normal version never hear about pre-releases; builds of a
pre-release see both, so candidates update to the next candidate and to the final release. To
test a check by hand:

```bash
/Applications/MacAndreas.app/Contents/MacOS/MacAndreas --headless check-updates
```

## One-time setup

1. **Developer ID certificate.** In Xcode → Settings → Accounts → Manage Certificates, add a
   "Developer ID Application" certificate. `security find-identity -v -p codesigning` should list it.
2. **Notary profile.** Create an app-specific password at account.apple.com, then:

   ```bash
   xcrun notarytool store-credentials macandreas-notary --apple-id YOUR_APPLE_ID --team-id YOUR_TEAM_ID
   ```

   Set `MACANDREAS_NOTARY_PROFILE` to use another name.
3. **Tools.** `brew install llvm@22 lld@22 gh`, `tools/recomp/setup-remill.sh`, and
   `gh auth login`.

## Before the first public release

- Run a release candidate on a clean macOS 26 machine (a second user account without Homebrew
  or Xcode, or a macOS 26 virtual machine): download the zip from GitHub, open it with no
  Gatekeeper warning, convert, play, and export a bug report.
- Remill's static libraries must be built for macOS 26.0. `tools/recomp/setup-remill.sh` pins
  that, but a checkout built before it did targets the build Mac's macOS: if the linker warns
  that `libremill_*.a` objects were "built for newer 'macOS' version", delete `.cache/remill` and
  run the script again before releasing.
- Publish two candidates and check that the first one's Updates tab offers the second.
