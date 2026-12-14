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

## 0b. The checks, on the commit to be tagged (every release, a prerelease too)

Why this section is here: rc2 shipped with cards showing online for nobody (12 Dec). Every check had passed, because
every check started the game on a fresh data folder, the one state players are never in after their first start, and
because the online checks only asked whether the two sides agreed, not whether what they agreed on was right. So:

1. **`make test`**, and the reference gate (the four reference runs identical, the stress clean).
2. **`tools/mac/online-battery.sh ROMS LOBBY`**: every step fresh and lived in, cards steps fail if the game didn't
   take the cards, and its canary (rc2's fault put back) must fail. "BATTERY PASSED" or no release.
3. **`tools/mac/card-matrix.sh ROMS LOBBY OUT`**, and every sheet looked at, not only results.txt: who has a card
   (both, each one, neither), lived-in and fresh folders, Evolution, a Quick match, the card text's languages.
3b. **`tools/mac/customize-memory.sh ROMS OUT`**: Customize opened and closed, the game played on: the memory given
   back (under 3 GB at the end), and its canary (the boards kept, VF4PLAY_NO_REST=1) still over 3.8 GB.
3c. **`VF4_TEST_LOBBY=... tools/mac/room-scenario.sh ROMS OUT`**, on a staging lobby, three times: as it is, with a
   120 ms link (`... vf4tuned 120`), and as a slow machine (`... vf4tuned 0 6`). A room of three through four
   matches, and what each player was shown: NEXT names the challenger, cards and records made again after each
   result, no step of a match over its limit, nothing compiled after the first match, the wait between matches.
   "ROOM SCENARIO PASSED" each time. (rc3's first day: every one of these was wrong or slow with two games in step.)
3d. **`tools/mac/budgets.sh ROMS OUT`**: numbers with limits, not opinions: Customize's memory, each version's
   loudness in a fight, the rollback stress's step, the start's worst step and memory.
3e. **`tools/mac/soak.sh ROMS OUT 30`**: half an hour's play with Customize opened every few minutes: no crash, and
   the memory at the end no more than 400 MB over the start's.
4. **Lived in, not fresh.** Any check written from now on runs on a data folder made by an earlier start as well as
   on a new one (the matrix's seed folders are the pattern). A feature checked only on a fresh folder isn't checked.
5. **The last release's folder.** Before publishing, the new Mac package is started once on a copy of a data folder
   the last release made and played in (settings.ini, looks.ini, the saves, as a player upgrading has them): it
   starts, the profile, looks and progress are there, and an offline versus and an online match show what they did
   in the last release. Keep that copy outside git (it holds the game's saves).
6. **What a check asserts.** A check that only compares two things with each other (two players, two runs) also
   needs one thing that says the result is right: a value read back, or a picture looked at. When a bug gets past
   the checks, the fix isn't done until a check fails without it (the battery's canary is that for rc2's).

## 1. The code

1. Merge the work into `main` and push.
2. Tag `main` and push the tag:
   ```
   git tag -a v1.0.0 -m "Virtua Fighter 4 Recomp v1.0.0" && git push origin v1.0.0
   ```

## 2. The downloads (from the tag, a clean checkout)

```
VF4_VERSION=v1.0.0 tools/mac/package.sh            # build/package/VirtuaFighter4Recomp-mac.zip (on a Mac)
VF4_VERSION=v1.0.0 tools/win/build-pgo.sh GAME.zip # build/win/VirtuaFighter4Recomp-windows.zip (with a profile; needs Wine)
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

**The notes carry screenshots** (every release, from rc3 on: the maintainer's rule): one for each thing that changed
or is new and can be seen, taken from the build being released, placed with its line. What can't be seen (a log
line, a crash fixed) has none. They go on the public repo's `media` branch (an orphan: pictures only, `rcN/` a
folder a release, `raw.githubusercontent.com/mr-finster/vf4-recomp/media/...` in the notes), not in the tree and not
among the release's files: there they sit in the downloads' list beside the four packages (rc3's did, for an hour).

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
