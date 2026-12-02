- Unloading or reloading xiperf during `/xp bench` no longer turns the fixes back on first. On Ashita that was done
  from the thread the command came on, while the game drew (a rare crash).
- On Windower the fixes go on at the first frame after loading, not while Windower holds the game to load the addon.
- Texture reuse, the state-block guard and SSE skinning, when the game isn't ready for them at load (no graphics
  device yet, or its CPU table not made), are tried again over the next two minutes instead of staying off. SSE
  skinning is no longer said to be missing after a game update when it was only not ready.
- `/xp status` and `/xp report` say which thread the stall log and a running profile sample, and whether it's the
  one that draws the game.
