# Releasing

The steps for a release. The version comes from `VF4_VERSION` (or, without it, `git describe --tags`): the menu's
footer, log.txt, the Mac app's Info.plist, the Windows exe's details and the site all read it, Game > Check for
updates compares it with GitHub's latest release, and the site's build stops if a package isn't that version's build.

Betas go to testers as pre-releases. The launch (v1.0.0) is the first full release, with the site: the steps below
are in order, and the ones marked **(the maintainer)** are the maintainer's to do or approve.

## 0. Before the launch

- The prerelease went well: the testers' notes are in, and nothing open blocks a release (docs/HANDOVER.md, Open).
- **(the maintainer)** The version: `v1.0.0`.
- **(the maintainer)** The trailer (`build/trailer/out/rough13.mp4`, the approved cut) uploaded to YouTube; its video ID for
  the site.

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

## 3. The public repo (mr-finster/vf4-recomp)

The public tree is `main` without the working notes and tester scripts in `tools/release/public-exclude.txt`:

```
P=$(mktemp -d) && git archive v1.0.0 -- . $(sed '/^#/d;/^$/d;s/^/:!/' tools/release/public-exclude.txt) | tar -x -C $P
```

Build it there (`make -j build/bin/vf4play`) to prove it stands on its own, and grep it for anything private (names,
emails, the private repo's name, the lobby's address). Then commit it to the public repo and push.

## 4. The GitHub release

New release from the tag, titled `Virtua Fighter 4 Recomp v1.0.0`, with the four packages attached under exactly
those names. A beta is marked as a pre-release; **v1.0.0 is not:** the site's buttons link to
`releases/latest/download/...`, and GitHub's "latest" skips pre-releases, so they would 404. Check for updates
offers pre-releases only to builds that are pre-releases themselves.

**(the maintainer)** Then make the repository public (Settings > General > Danger Zone > Change visibility): the site, the
README and the trailer link to it.

## 5. The site (vf4-recomp.pages.dev, Cloudflare Pages)

The page is VF3's, in VF4's purple (`tools/site`): an arcade cabinet whose screen plays the trailer's fights, the
download menu, and the info panels from the README. Nothing from the game is in git: the media and the build are in
`build/site` only.

```
tools/site/media.py build/trailer/out/rough13.mp4               # the cabinet's screen, its poster, the link preview
tools/site/build.py --youtube <the trailer's video ID>           # build/site, checked against the tag
npx wrangler pages project create vf4-recomp --production-branch main    # (the maintainer: once, the first time)
npx wrangler pages deploy build/site --project-name vf4-recomp --branch main
```

`build.py` needs the four packages from step 2 (it checks they carry the version; the files themselves are on
GitHub). The referrer count works as VF1-3's: a `.refhit-url` at the repo root, and the `REF_KEY` secret on the
Pages project (`npx wrangler pages secret put REF_KEY --project-name vf4-recomp`); without them the page works and
only the count is off. "Online now" reads the shared lobby's counts for VF4's five sets.

## 6. After

- The README: a link to https://vf4-recomp.pages.dev/ and the trailer.
- **(the maintainer)** The VF1, VF2 and VF3 sites' More ports menus: Virtua Fighter 4 linked to https://vf4-recomp.pages.dev/
  (their repos and deploys, by their sessions).
- **(the maintainer)** The announcement (Discord and the rest).

## Never re-spin a release

Once a release is published, its files and its tag never change: a fix is a new version (v1.0.1, ...). Quiver checks
releases, and swapping the files of a published one, or moving its tag, put VF1 and VF2 on hold there.
