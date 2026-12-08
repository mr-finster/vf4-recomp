# Releasing

The steps for a release. The version comes from `VF4_VERSION` (or, without it, `git describe --tags`): the menu's
footer, log.txt, the Mac app's Info.plist and the Windows exe's details all read it, and Game > Check for updates
compares it with GitHub's latest release.

## 1. The code

1. Merge the work into `main` and push.
2. Tag `main` and push the tag:
   ```
   git tag -a v1.0.0 -m "Virtua Fighter 4 Recomp v1.0.0" && git push origin v1.0.0
   ```

## 2. The downloads (from the tag, a clean checkout)

```
VF4_VERSION=v1.0.0 tools/mac/package.sh            # build/package/VirtuaFighter4Recomp-mac.zip (on a Mac)
VF4_VERSION=v1.0.0 tools/win/build.sh              # build/win/VirtuaFighter4Recomp-windows.zip
VF4_VERSION=v1.0.0 tools/linux/build.sh x86_64     # build/linux-x86_64/VirtuaFighter4Recomp-linux-x86_64.tar.gz
VF4_VERSION=v1.0.0 tools/linux/build.sh arm64      # build/linux-arm64/VirtuaFighter4Recomp-linux-arm64.tar.gz
```

Check each opens and plays, and that the menu's footer says the version (not a commit).

## 3. The GitHub release

New release from the tag, titled `Virtua Fighter 4 Recomp v1.0.0`, with the four packages attached under exactly
those names. A beta is marked as a pre-release; Check for updates only offers pre-releases to builds that are
pre-releases themselves.
