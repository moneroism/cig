# Dependencies: how smoke resolves them, and what it does not do

Reviewed for 0.6.1 (2026-12-23), after someone called cig's dependency resolution bad without saying
why. The review found that the criticism was partly right. Every case below is a test in
`src/smoke/test/deps.sh` (`make -C src/smoke test`): made-up packages, a throwaway root.

## What was wrong up to 0.6.0

smoke worked out dependencies *while* installing. Ordering, shared dependencies and long chains
were right, but 11 of the first 20 test cases failed (the last row
was found later, on the installed release candidate):

| Case | 0.6.0 | 0.6.1 |
|---|---|---|
| `add`: what comes along | not shown before the question | shown: runtime, and "only to compile" |
| two packages that need each other | endless recursion | refused, the circle named |
| a dependency has no recipe | found half-way, the first ones already installed | refused with the path (`a -> c -> gone`), nothing changed |
| a prebuilt dependency cannot be had | the same | everything is fetched first; nothing changed |
| `remove b a` (a needs b) | refused, `remove a b` worked | the order of the names does not matter |
| `remove a b`, b refused | a was gone already | nothing removed |
| `update`, one package cannot be had | the ones before it were updated | nothing changed |
| `update a`, which needs a newer b | b stayed old | b is updated too |
| recipes became circular | noticed as "updating it anyway" | refused before anything changes |
| a dependency is no longer needed after an update | silent (`smoke audit` showed it) | named, with `smoke autoremove` |

| `remove musl` (or busybox, bash, linux, ...) | removed: the system was dead | refused; `--essential` if you mean it |

Found by the second review of the new code: the order of an update followed the *old* dependencies;
an installed build tool was not updated before what it compiles; a pool package built for every
GPU needs more than its recipe says on this machine (now fetched, shown and asked about).

## How it works now

`src/smoke/plan.c`: one `cigbuild depends` call returns the recipes of everything involved. The plan
is checked (circles, missing recipes), printed, and asked about; prebuilt packages are then all
fetched and their own dependency lists read; only then does the first package go in. An update
looks up all installed packages with one process instead of one each.

## By design

- **No version constraints** (`depends="foo>=2"`). A cig release is one tested set of recipes, and a
  prebuilt package is used only if its version and rel are the recipe's. What a constraint
  would catch, a library whose version changed, is checked on the real files: `smoke update` ends with
  the library check of `smoke audit`, and `scripts/check-deps.sh` runs before a release.
- **No alternatives, no "provides", no solver.** Every name is one recipe. Two packages with the same
  file: the second is refused, both are named, nothing is overwritten.
- **Orphans are named, not removed**, after an update. `smoke remove` takes the ones it made itself.
- **`smoke add a b`** is two requests, each complete in itself, each with its own question.

## Known limits, and the plan

For 0.7.0, in this order:

1. **File conflicts** (done, `src/smoke/claims.c`): before the first install the files of every package
   that goes in are compared with those of the installed ones and with each other, in the order they go
   in. Whole-folder links (`link_dirs`), real copies, and a file where another package has a folder
   count too. In an update a file may move from one package to another, whichever goes in first; a
   folder with files no package owns is never replaced. A compiled package's files are not known before
   it is built: it is checked right before it goes in.
2. **A change that stops halfway** (done, `src/smoke/pending.c`): a failed `smoke add` names the packages it
   installed that nothing needs now, and `smoke autoremove` takes them, build tools too. While an add or
   update changes the system there is a note in `/usr/pkg/PENDING`; after a power cut or a failed
   update `smoke audit` and the next command report it, and `smoke update` finishes the rest.
3. **Undoing an update** (done, `src/smoke/rollback.c`; off by default, it needs disk space for one old copy
   of what is updated). Each package switches atomically, the set does not. With `rollback=yes` in
   `/etc/smoke/smoke.conf` an update writes `/usr/pkg/ROLLBACK` before its first change and keeps the old
   package folders until the next update has finished. `smoke rollback` checks first (kept files intact,
   dependencies there, no file that belongs to another package now), then puts the whole update back, in the
   reverse order: also one that failed halfway. Files the user edited stay, as in an update. The kernel
   before keeps its modules and gets an entry in the firmware's boot menu.
4. **What the pool's packages need, known before a download** (done; in the pool from the first
   publication with 0.7.0 on): a list `DEPENDS`, whose SHA256 is in the signed index as a comment line that
   0.6 ignores (a fifth field would have broken its reader). One signature covers both, so an old list
   cannot be served with a new index. If a package still needs more than was shown, smoke shows that too
   and asks again.
5. **gcc's runtime libraries** (done): a package of their own, `gcc-libs`, out of the same build as `gcc`
   (`split=` in a recipe). An imported Alpine program used to bring Alpine's `libgcc`, `libstdc++` or
   `libgomp`, and `smoke add build-tools` then stopped at the same files (seen 2026-12-23). It gets
   `gcc-libs` now, if cig's libraries are at least as new as the ones it was built with (`own_libs` in
   `lib/alpine.sh`). Still open: the same with Alpine's `libltdl`, `libdrm` and `mesa` next to cig's
   (games, Firefox).
6. **A program that is installed but cannot start** (done, `src/smoke/symbols.c`): `smoke audit`, `smoke
   update` and `smoke add` check that every program finds each function it needs in the libraries it
   loads, not only the libraries' names. Example: Alpine's `mpv` needs an X11 function that cig's
   `vulkan-loader` is built without. It is said right after the installation, not before; plugins are
   not checked, theirs may come from the program that loads them. Alpine packages now go through the
   same conflict check as cig's own.
7. **Alpine 3.25 is out**, cig imports from 3.24. Changing the branch may need a new signing key, which
   the developer has to check first.
