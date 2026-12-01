# Releasing MacAndreas

A release is one notarized `MacAndreas.zip` on GitHub, plus `appcast.xml` (Sparkle's update feed)
and `MacAndreas-dSYM.zip` (symbols for crash reports). Installed copies read
`https://github.com/chocoguy/MacAndreas/releases/latest/download/appcast.xml`, so publishing a
normal release updates everyone. Signing and notarizing happen on your Mac, never in CI.

```bash
tools/release.sh 0.1.0 --notes notes.md
```

## What the script does

1. Checks that you are on `main`, the tree is clean and pushed, the tag is new, the analysis data
   is committed, `ld64.lld` (Homebrew `lld@22`) and Remill are present, the Sparkle key is set,
   a Developer ID certificate is in the keychain, the notary profile works and `gh` is signed in.
2. Builds the release preset into `build/release-app` with `MACANDREAS_VERSION`. The bundle must
   contain `ld64.lld`, Remill's `x86.bc` and the analysis data, and nothing in it may link into
   Homebrew or `.cache/`.
3. Runs `tools/repo-guard/repo_guard.py --release` on the bundle: binaries only at the paths in
   `tools/repo-guard/release-allow.txt`, no PE files, game assets or conversion outputs.
4. Signs inside out with hardened runtime and a timestamp: the dylibs in `Frameworks/`, Sparkle's
   XPC services, `Autoupdate`, `Updater.app` and framework, `ld64.lld`, `sa-recomp`, `sa-verify`,
   `sa-host` (with `launcher/sa-host.entitlements`, which disables library validation so it can
   load the game library each player converts and signs ad hoc), then the app.
5. Zips with `ditto`, notarizes with `notarytool --wait`, staples, checks with `spctl` and zips
   the stapled app again.
6. Writes `appcast.xml` with Sparkle's `generate_appcast` (EdDSA-signed with the key in your
   keychain, release notes embedded).
7. Asks before tagging `vX.Y.Z`, pushing the tag and creating the GitHub release with the zip,
   the appcast and the dSYM. The release notes get a link to the tagged source.

`--dry-run` does all of the checks and the build, signs ad hoc, and skips notarizing, the
appcast, tagging and publishing. Release candidates use `0.1.0-rc1 --prerelease`. GitHub's
"latest" ignores pre-releases, so installed copies don't see them; to test an update, point a
test copy at the candidate's feed:

```bash
defaults write org.macandreas.launcher SUFeedURL https://github.com/chocoguy/MacAndreas/releases/download/v0.1.0-rc2/appcast.xml
```

```bash
defaults delete org.macandreas.launcher SUFeedURL
```

## One-time setup

1. **Developer ID certificate.** In Xcode → Settings → Accounts → Manage Certificates, add a
   "Developer ID Application" certificate. `security find-identity -v -p codesigning` should list it.
2. **Notary profile.** Create an app-specific password at account.apple.com, then:

   ```bash
   xcrun notarytool store-credentials macandreas-notary --apple-id YOUR_APPLE_ID --team-id YOUR_TEAM_ID
   ```

   Set `MACANDREAS_NOTARY_PROFILE` to use another name.
3. **Sparkle keys.** Build once (`cmake --build --preset release`) so Sparkle is downloaded, then:

   ```bash
   build/release/_deps/sparkle-src/bin/generate_keys
   ```

   It stores the private key in your login keychain and prints the public key. Put the public
   key on the first line of `launcher/sparkle-public-key.txt` and commit it. Back the private key
   up somewhere safe; without it you can never ship an update to existing installs:

   ```bash
   build/release/_deps/sparkle-src/bin/generate_keys -x sparkle-private-key.txt
   ```

   Builds with an empty key file (local builds) never offer to update themselves.
4. **Tools.** `brew install llvm@22 lld@22 gh`, `tools/recomp/setup-remill.sh`, and
   `gh auth login`.

## Before the first public release

- Run a release candidate on a clean macOS 26 machine (a second user account without Homebrew
  or Xcode, or a macOS 26 virtual machine): download the zip from GitHub, open it with no
  Gatekeeper warning, convert, play, and export a bug report.
- Remill's static libraries must be built for macOS 26.0. `tools/recomp/setup-remill.sh` pins
  that, but a checkout built before it did targets the build Mac's macOS: if the linker warns
  that `libremill_*.a` objects were "built for newer 'macOS' version", delete `.cache/remill` and
  run the script again before releasing.
- Test an update from one candidate to the next with the `SUFeedURL` override above.
