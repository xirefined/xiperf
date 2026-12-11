- The light glare fix stays off by itself under VanaCore's own D3D11 and D3D12 renderers, where it only slowed the
  game (about 25% in Al Zahbi on D3D12). `/xp status` says `Off here: light glare`, not that something is broken.
  With Windows' Direct3D 8, DXVK, d3d8to9 and dgVoodoo2 nothing changes.
- `/xp report` names the module the game's graphics device lives in, and on Ashita Ashita's own too.
- For contributors: `xiperf_glare` returns -1, and writes nothing, when the loader's device (on Ashita
  Ashita's own, given by `xiperf_glare_device`) isn't the loaded `d3d8.dll`'s; TECHNICAL.md's "Light glare" says how, and "Measured" has VanaCore's own renderers.
