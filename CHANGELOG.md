# Changelog (fastdxt until 2.0)

## 2.34 (2026-11-25)

- Unloaded during a profile, its hooks come out at once.
- The state-block guard, switched off and on again under another addon's hook, puts back those of its hooks that came out.
- A profile, the addon test and the benchmark are not run at once.
- `update` says why a check failed (no connection, timed out), not "none published", and switched on it checks the same session.
- `report` lists xikeys.

## 2.33 (2026-11-24)

- `/xp addons` tests the addons loaded now (it always took the startup script's list: Ashita's addon list was asked for
  the wrong way), and `/xp report` lists them. A name or folder with a space is taken out of the report whole.

## Earlier versions

Earlier changes are in the git history.
