- Starting the stall log (`/xp sample`, `/xp on`, loading) no longer reads the light glare twice in that frame (a
  small hitch) or logs a frame of nearly 0 ms.
- The stall log can no longer crash the game on a long frame while a thread started in a module with a long name is
  calling into the graphics.
- A profile no longer ends at once with nothing sampled once Windows has been up for 49.7 days, and its report no
  longer names a function from an older game build's fixed address.
- xiperf's hooks on the graphics device take their place in the suite's order (under ximap's), so reloading xiperf
  and then xihdui no longer puts xihdui's above ximap's for a couple of seconds.
- A fix turned off puts the game's code back only where it is still xiperf's: another tool's change in the same place
  is left alone. The light glare fix always unlocks a lock it passed on to the game.
- For contributors: `xiperf_unload_now` turns every fix off in one call (for a loader that can hand one call to the
  thread that draws); `xiperf_stats` gives the threads sampled and the one drawing (`out[10]` to `out[12]`); the device
  test runs the state-block guard and texture reuse together with the guard off and on between.
