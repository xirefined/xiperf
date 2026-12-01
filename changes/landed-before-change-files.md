- The first release published on GitHub: a preview, for testing, and reports are what it is for. What it does is in the
  README ("What you get"); the changes before it are in the sections below (2.50 was not published).
- **No hitch every 1.5 s while the gamepad is missing.** When the gamepad is on in the game's settings and the pad
  they name is unplugged, switched off or replaced, the game looks for it about every 1.5 s. On Windower each look
  took 0.1 to 0.4 s in one frame (it loads its XInput DLL twice and asks Windows about every input device). xiperf
  now lets the game look only after Windows says a device was plugged in or out, so a pad plugged in is still found
  as quickly. `/xp pads off` puts the game's way back.
- The update check costs a frame almost nothing once it is done: whether the release it found is newer than yours
  is worked out once, when it is read or found, not every frame, and whether you are in game is asked only while
  there is something to say (about 2 microseconds less a frame, in each of the suite's addons).
- The profile (`/xp profile`) and the stall log sample the thread that draws the game, whichever thread the command
  came on. On Ashita a profile could sample a thread that only waited the whole run (100% in one wait) while the
  game drew on another. Its report says which thread asked for it, and whether that one draws.
- (2.50.4 was a test build only.)
