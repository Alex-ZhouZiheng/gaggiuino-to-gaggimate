---
name: upstream-sync
description: Finish or review an upstream GaggiMate sync in this Gaggiuino port. Use when resolving an issue titled "Upstream GaggiMate <version> needs a manual merge", working on a sync/upstream-* branch, or reviewing a PR labelled upstream-sync or safety. Not for users building their own firmware from a newer upstream.
---

# Upstream GaggiMate sync

This repository ports GaggiMate to Gaggiuino Gen3 hardware, which switches 230 V loads. The boiler SSR is on PA15,
the pump triac gate on PA1 and the solenoid on PC13. `.github/workflows/upstream-sync.yml` merges every upstream
release into `sync/upstream-<label>` each week. When the merge needs a person, it opens an issue; otherwise it opens
a PR. This skill covers those two human steps. Read `AGENTS.md` first: its rules apply to every line you touch.

## Hard limits

- Never merge into `main`, never push to `main`, never release, never tag, never force-push.
- Push a `sync/upstream-*` branch or post anything on GitHub only after the maintainer says yes in this conversation.
- Stop before merging. Merging and releasing follow the maintainer procedure (#23): review, a Wi-Fi flash, one shot
  and one steam on the machine, then `scripts/release_gaggiuino.sh`.
- Do not use `git stash`: the stash is shared between worktrees.
- Fetch upstream with `--no-tags`, and never push tags. Upstream tag names look like this repository's release tags.

## Facts

- Upstream is `https://github.com/jniebuhr/gaggimate.git`. The port started from its `master` at `27fe64d9`.
- `scripts/upstream_sync.sh` does the merge. It needs `UPSTREAM_REF`, and `UPSTREAM_URL` is optional. The outcome
  is one of `up-to-date`, `existing-branch`, `clean` or `conflict`, and the outputs go to
  `$(git rev-parse --git-path upstream-sync)/`. On `clean` it leaves `sync/upstream-<label>` checked out.
- The merge always keeps `main`'s `.github/workflows/`. Upstream's workflows are its own release pipeline. Our
  `firmware-builds.yml` is unrelated to upstream's `build.yml`.
- `scripts/upstream_safety_report.sh FROM..TO [repo URL]` prints the safety report and the checklist. The watched
  paths are in `.github/upstream-safety-paths`.
- Mains pins are defined only in `lib/Stm32EspCompat/src/GaggiuinoPins.h`. Safe-off, `coffee::Guard`, the fault
  latch, the per-actuator `generation[]` and the supervisor/IWDG are in `lib/Stm32EspCompat/src/GaggiuinoSafety.*`.
  The pump gate is in `GaggiuinoPsm.*`.
- Gaggiuino behaviour in shared files sits under `#ifdef ARDUINO_ARCH_STM32`. The ESP32 path stays as upstream wrote
  it, and both must keep building.
- The reverse-engineering notes are in `~/gaggimate/research/`. They are not in git and exist only on the
  maintainer's machine. If they are missing, any question about hardware is a stop.

## A. Finish a manual-merge issue

1. Read the issue. It gives the outcome, the upstream range, the conflicted files, and the commands to run.
2. Start clean on an up-to-date `main`, then run the commands from the issue:
   `git fetch origin`, `git switch main && git pull --ff-only`, then
   `UPSTREAM_REF=<ref> UPSTREAM_URL=<url> scripts/upstream_sync.sh`.
   - **`clean`** (the token push was refused because upstream commits touch workflows): there is nothing to
     resolve. Go to step 5.
   - **`conflict`**: restart the merge exactly as the issue shows, so that `.github/workflows/` is restored from
     `origin/main`.
3. Resolve each conflicted file. First read why each side changed it:
   - Upstream's intent: `git log -p <merge_base>..<upstream_sha> -- <file>`.
   - The port's intent: `git log -p <merge_base>..origin/main -- <file>`. Also read the commit messages, and
     `docs/gaggiuino-bring-up.md` when it is relevant.

   Then apply these rules in order:
   1. **Keep the port's STM32 code.** Code under `ARDUINO_ARCH_STM32` and in `lib/Stm32EspCompat/` stays as it is,
      unless upstream's change has to reach the STM32 path too.
   2. **Take upstream's change for the ESP32 path** as upstream wrote it.
   3. **When upstream's change must also apply on the STM32 path** (new behaviour, a bug fix in shared logic),
      port it inside the STM32 branch:
      - Every write to a mains output still goes through `coffee::Guard`, and checks the fault latch and that
        actuator's `generation[]` inside the guard.
      - No direct pin writes.
      - No blocking call on a control path: no `Serial.write`, waiting mutex or `delay` inside a `Guard`.
   4. **Never weaken anything that protects the machine** to make the merge or the build pass: safe-off, the output
      interlock, fault latching, the supervisor or IWDG, or the limits (the 15 bar pressure ceiling, the 12 mL/s
      flow ceiling, the pressure scale ignoring the 16 bar default, the temperature and sensor-fault shutdowns).
   5. **Never guess a hardware fact.** If the resolution depends on a pin, polarity, timing, calibration or chip
      behaviour that `~/gaggimate/research/` or the existing code does not settle, stop and ask the maintainer.
      Keep every `// UNVERIFIED:` comment. A newly unproven assumption gets one.
   6. **Protocol (`lib/NanoPbComm/`):** keep `gaggimate.proto` field numbers stable, and keep the Gaggiuino
      additions. If the protocol changes, the screen and the controller must update together. Write that in the PR.
   7. **When the right resolution is not clear, stop and ask.** Do not choose the side that merely compiles.
4. Finish the merge:
   - `git add` only the files you resolved, then check that nothing is still unmerged with
     `git diff --name-only --diff-filter=U`.
   - Check that `git diff --cached --quiet origin/main -- .github/workflows/` succeeds.
   - Commit with the message `Merge upstream GaggiMate <label>`.
5. Build all six environments (below). Every one must pass. A failure that needs a hardware decision is a stop
   (rule 5).
6. Report to the maintainer:
   - the outcome;
   - each conflicted file and how it was resolved, with the reason, under `file:line` headings;
   - the build results;
   - the safety report with each checklist item answered (part B, steps 2–3).

   Then ask whether to push `sync/upstream-<label>`. After a yes, run `git push origin sync/upstream-<label>`
   (no `--force`, no `--tags`). After that, `gh workflow run "Sync upstream GaggiMate" -f upstream_ref=<ref>`, or
   the next Monday run, builds the branch and opens the PR.

## B. Review a sync PR (or your own resolved branch)

1. Get the safety report. It is at the top of the PR. Locally, run
   `scripts/upstream_safety_report.sh origin/main..origin/<branch> https://github.com/jniebuhr/gaggimate`.
   Read the changes with `git diff origin/main origin/<branch> -- <paths>` and with the per-commit logs.
2. Answer every checklist item with evidence. For each one, write **OK**, **Concern** or **Needs the machine
   test**, citing `file:line` from the branch. Checks for the shared items:
   - **Guard and generations:** search the diff for new writes to the mains pins (the names from `GaggiuinoPins.h`,
     `digitalWrite`, the HAL GPIO writes, `BSRR`/`ODR` access). Each one must sit inside `coffee::Guard`, after the
     fault-latch and `generation[]` checks.
   - **Blocking calls:** look for `delay`, `Serial.`, mutex waits and long loops in the heater, pump, pressure and
     controller loops, and inside any `Guard` scope.
   - **Safe-off and the watchdog:** any change to `GaggiuinoSafety.*`, `GaggiuinoPsm.*`, the task setup in
     `src/controller/`, `heartbeat`/`supervise`, or task priorities and stacks.
   - **STM32 isolation:** shared files where upstream code now reaches the STM32 build outside
     `ARDUINO_ARCH_STM32`, or where an `#ifdef` block was moved or lost.
   - **Hardware assumptions:** new pins, timings or constants that affect the Gaggiuino build.

   Then answer each category item the report added.
3. Builds: check that the PR's firmware build passed for all six envs, and rebuild locally whatever you changed.
4. Write the review as a reply in the conversation. Post it on the PR only if the maintainer asks. Never approve,
   merge, or tick the PR's checkboxes for the maintainer. The machine test (one shot, one steam) is theirs.

## Building the six environments

```
source ~/.venvs/pio/bin/activate        # maintainer's machine; elsewhere: pip install platformio
pio run -e controller-gaggiuino
pio run -e controller-gaggiuino-dev
pio run -e display-sunton8048
pio run -e display-sunton8048-gaggiuino
pio run -e controller
scripts/build_webui.sh                  # the simulator needs the real web UI (Node 22+); SDL2 must be installed
pio run -e display-sim-8048
```

## Stop and ask when

- a resolution needs a hardware fact you cannot prove;
- an upstream change would weaken a safety mechanism or a limit;
- the protocol's wire format changes;
- upstream touched `lib/Stm32EspCompat/`;
- a build fails for a reason you do not understand;
- you are about to push, post or dispatch anything.
