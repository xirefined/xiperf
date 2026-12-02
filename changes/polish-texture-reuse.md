- Texture reuse: after `/xp blocks off` and `on` (or `/xp off` and `on`), a texture the game let go of could be
  counted with a vertex buffer's code; it now always uses the texture's own.
- Texture reuse trims what it keeps only on the game's own calls, never from another thread, and lets all of it go
  if the game ever makes its graphics device again, so a texture is never handed to a device that did not make it.
