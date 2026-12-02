- The state-block guard no longer lets go of everything it keeps at once when you turn it off (`/xp blocks off`,
  `/xp off`) or unload or reload xiperf: that could free something a saved graphics state still pointed to, the
  crash the guard is for. What it keeps now goes as the game deletes each state.
- Before the game resets its graphics device (alt-tab out of full screen with Windows' own Direct3D 8 or dgVoodoo2),
  the state-block guard lets go of what would make the reset fail.
