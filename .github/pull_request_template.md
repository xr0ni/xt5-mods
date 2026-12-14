## What this changes

<!-- One feature or fix. What it does on the camera, in a sentence or two. -->

## How it was checked

- [ ] `XCAPE_LEAN=1 bash tools/build.sh ...` passes the emulator check (number of `ok` lines: )
- [ ] The tests in CONTRIBUTING.md pass
- [ ] New hooks, addresses or stock words have an emulator assertion, and the assertion fails when the change is broken on purpose

## Camera test

<!-- Firmware 4.31. What you did on the camera and what happened. If you didn't test on the camera, say so. -->

- Tested on camera: yes / no
- What was tested:
- What wasn't:

## Before you push

- [ ] No firmware files (`ffboot.bin`, `marble_init.bin`, `*.DAT`, ELFs, RAM images)
- [ ] No home-folder paths, emails, card or device names in the diff or commit messages
- [ ] Changes synced from Xcape use `git cherry-pick -x`; nothing X-E5-only
