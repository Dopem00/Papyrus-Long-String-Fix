# TODO for the next DLL version (not built yet)

- `src/main.cpp:189`, the SE runtime log line: SE 1.5.97 is confirmed in game (BlockCode, 20 Dec 2026:
  `applied: ID 97931 +0x107`, the code matched byte for byte). Change "not tested in game yet" to "confirmed in game".
- `src/main.cpp:217`: drop the "please tell the author (GitHub or Nexus) that it applied on your runtime" line for SE
  1.5.97; keep it for VR 1.4.15 (line 187), which is still not tested in game.
- Then a new release (zip + pdb) on GitHub, Nexus 203904 and Dwemer 6846, each on the user's OK.
- Done in 1.2.0 (20 Dec 2026, not released yet): both lines above (the SE line says "confirmed in game", the request
  stays for VR only).
