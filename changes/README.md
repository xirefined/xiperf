# What's changing

One small file per change, named after it (`pads-hitch.md`), holding the changelog's lines exactly as they should read:

    - No hitch every 1.5 s while the gamepad is missing: the game looks for it only when a device is plugged in or out.

Lines only contributors care about start `- For contributors: `. No heading and no version: the files wait here until a release, which gathers them into CHANGELOG.md under its version, in the order they came onto main, and deletes them ([TECHNICAL.md](../TECHNICAL.md#releases)). `python tools/xiver.py pending` shows what is waiting. Nobody edits CHANGELOG.md or `addon.version` by hand, so two changes never collide there.
