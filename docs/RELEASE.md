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
   back (under 2.4 GB at the end), and its canary (the boards kept, VF4PLAY_NO_REST=1) still over 2.9 GB.
3c. **`VF4_TEST_LOBBY=... tools/mac/room-scenario.sh ROMS OUT`**, on a staging lobby, three times: as it is, with a
   120 ms link (`... vf4tuned 120`), and as a slow machine (`... vf4tuned 0 6`). A room of three through four
   matches, and what each player was shown: NEXT names the challenger, cards and records made again after each
   result, no step of a match over its limit, nothing compiled after the first match, the wait between matches.
   "ROOM SCENARIO PASSED" each time. (rc3's first day: every one of these was wrong or slow with two games in step.)
3d. **`tools/mac/budgets.sh ROMS OUT`**: numbers with limits, not opinions: Customize's memory, each version's
   loudness in a fight, the rollback stress's step, the start's worst step and memory.
3e. **`tools/mac/soak.sh ROMS OUT 30`**: half an hour's play with Customize opened every few minutes: no crash, and
   the memory with none of Customize's boards alive no more than 300 MB over the start's. (`--judge LOG` reads a log
   again.)
3f. **`tools/win/customize-cycle.sh PACKAGE.zip ROMS OUT`**, on the Windows package to be released, under Wine, and
   again with `canary` (the fix taken out: it must fail). Customize opened and closed six times, the game played on
   between: every board let go, no freeze, a clean quit. "CUSTOMIZE CYCLE PASSED" and the canary failing, or no
   release. (rc3 and rc4 froze on Windows after Customize; every Customize check until then had run the Mac's build.)
   And **`tools/linux/customize-cycle.sh PACKAGE.tar.gz ROMS OUT [IMAGE] [PLATFORM]`** on each Linux package, in
   Docker (software GL: the program's own part, not a driver's). It holds the memory to a limit too (rc5 and before kept
   what each visit freed: 7.4 GB): once as it is, and `NO_TRIM=1` must fail. OUT in a folder Docker sees.
   And **`tools/mac/customize-late-done.sh ROMS OUT`**: a board ended while its last picture is being told of, both ways
   of drawing, and its canaries crashing.
   And **`tools/release/check-lobby.sh`** on all four packages: the lobby's address is in each. Every Linux package to
   rc5 had none (Docker can't follow the link .lobby-url is), so no rooms and no Quick match, and every check passed,
   each naming a staging lobby of its own. And **`VF4_TEST_LOBBY=... tools/linux/room.sh PACKAGE.tar.gz ROMS OUT
   [IMAGE] [PLATFORM]`** on each Linux package: it makes a room, the Mac's build enters, two matches in step.
   And **`tools/linux/overlay-check.sh PACKAGE.tar.gz ROMS OUT IMAGE`** on the ARM64 one, with its `canary`: Customize
   with a Vulkan overlay on that knows one device alone.
3g. **`VF4_TEST_LOBBY=... tools/mac/room-solo.sh ROMS OUT`**, and again with `canary`: a room's holder alone at the
   table gets their own game back at the game's rate, twice (before a first match and after one), and each
   challenger's match still begins. "ROOM SOLO PASSED" and the canary failing. And
   **`tools/test/one-costume-items.sh GAME.zip OUT`** on Final Tuned, Evolution and the first VF4. And
   **`tools/mac/room-repick.sh ROMS OUT`** plain, with `PING_MS=120`, on `vf4evo` and `vf4` too, and `off` (the control). And
   **`VF4_TEST_LOBBY=... tools/mac/room-next.sh ROMS OUT`**, and with `vf4tuned canary`: nothing of one room's left in the next.
3h. **`gh workflow run d3d12-warp.yml`** (the private repo, Actions > Direct3D 12 on WARP), when a shader, SDL or the
   3D's GPU code changed: GitHub's Windows machine has no graphics card, so Direct3D 12 there is WARP, under Windows'
   own Direct3D 12 runtime. gpucheck and crttest pass and the canary (rc7's shaders) fails, or no release. It takes
   its SDL3.dll from the last public release: after a new SDL, give it the new DLL first (tools/win/gpucheck.sh).
3i. **`tools/mac/typed-color.sh ROMS OUT`**, and again with `canary`: a hair color typed in Customize and the menu
   closed half a second later is in the fight (till rc10 it was in none). "TYPED COLOR PASSED" and the canary seeing none.
   And **`tools/mac/pads-test.sh ROMS OUT`**: virtual pads coming and going in the game, each player's theirs.
   And **`tools/win/restart-check.sh PACKAGE.zip ROMS OUT`** (OUT a short path) with its `canary`, under Wine: a restart
   comes back as the first copy, its log in log.txt. And, when a menu text changed, one start with
   `VF4PLAY_TEST_HELPS=1` and a page of the menu open: "(test) helps: ... 0 cut" in the log.
`tools/mac/customize-switch.sh ROMS OUT`: fighters switched quickly in Customize, each the one asked for in its own textures (108 pictures; 1.0's code fails 28)
`VF4_TEST_LOBBY=... tools/mac/boot-ahead.sh ROMS OUT`: a slow processor's first online match: a room's holder with its boot slowed to 20 s (1.0's way, the canary, comes to a void match)
4. **Lived in, not fresh.** Any check written from now on runs on a data folder made by an earlier start as well as
   on a new one (the matrix's seed folders are the pattern). A feature checked only on a fresh folder isn't checked.
5. **The last release's folder.** Before publishing, the new Mac package is started once on a copy of a data folder
   the last release made and played in (settings.ini, looks.ini, the saves, as a player upgrading has them): it
   starts, the profile, looks and progress are there, and an offline versus and an online match show what they did
   in the last release. Keep that copy outside git (it holds the game's saves).
6. **What a check asserts.** A check that only compares two things with each other (two players, two runs) also
   needs one thing that says the result is right: a value read back, or a picture looked at. When a bug gets past
   the checks, the fix isn't done until a check fails without it (the battery's canary is that for rc2's).

7. **Every platform's package, through what players do in it.** Starting a package and letting it play proves it
   starts. Each package (Windows under Wine, both Linux ones in Docker, the Mac's) is also taken through the menus'
   heavy places before a release: Customize opened, a fighter changed, closed, the game played on, a clean quit. The
   Mac's build is not the others': its boards draw through another rasterizer, its threads end by other rules, its
   memory is counted another way. A feature checked only on the Mac is not checked for Windows or Linux.
8. **A tester's fault is fixed when it's been seen here and then seen gone.** Before a fix is called a fix in the
   notes: the fault reproduced on the reporter's platform (Wine for Windows, Docker for Linux), then gone with the
   change, and a check that fails without it (6). Where that can't be done, the notes say "should fix, not
   confirmed" and the reporter is asked. One real cause found (rc4: Customize's memory) is not all of them: a log
   that fits the cause loosely is not evidence it was that.
9. **A log that just stops is not a crash until something says so.** No crash line means unknown: a freeze, a kill,
   an exit. Ask first whether the game froze or vanished, and on Windows for the Event Viewer's entry (Application
   Hang 1002 is a freeze, Application Error 1000 a crash with its module). The game says a freeze itself since rc5's
   successor ("freeze:" in log.txt, vf4play.cpp's freeze_watch), and a board's thread that doesn't end.
10. **Where one thread waits for another to end, the wait is watched.** A join in a destructor that runs as a
   thread or the program is taken down (a thread_local's, a static's) is not allowed: on Windows it never returns.
   Helpers are ended by their owner, by name, before it ends (Renderer::thread_end).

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
