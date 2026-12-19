# Changelog

## 1.1.0

Skyrim SE 1.5.97 and VR 1.4.15 support, in the same DLL. AE behaviour, the AE patch and the AE log lines are unchanged.

- SE 1.5.97: the same loader is ID 97931 (the crash there is `SkyrimSE.exe+12515D4`, `97939+0x44`). Its 63-byte
  reserve step at +0x107 is patched with the same plugin code; on SE the plugin also sets the new chunk's cur/end,
  which SE's ID 98028 leaves to its caller. The expected bytes were read from the real 1.5.97 executable.
- VR 1.4.15: the same code at fixed offsets (0x12ABA50 / 0x12B0070 / 0x12ABFF0, from the VR Address Library's public
  source table), on 1.4.15.0 only: the three IDs are not in the VR Address Library's shipped database, and a missing
  ID would end the game. The VR Address Library is not needed.
- SE/VR are patched only when the prologue, the reserve step (call to 98028) and the reader call (97939) all match
  exactly. Otherwise: `not applied (bytes differ)` plus a dump of the whole function for the author, nothing written.
- SE: a missing Address Library file or ID is a `not applied` log line, not a crash or a message box.
- Neither SE nor VR has been tested in game yet; the log asks players to report when it applied.
- The DLL has a version resource (1.1.0).
- Tests: 43 (SE pattern against the real 1.5.97 bytes, the VR re-encoding, the dump, an SE-shaped load simulation,
  the ID lookup); the AE site, patch and cave are byte-identical to 1.0.0's.

## 1.0.0

First public release. One DLL for Skyrim AE 1.6.x / 1.7.x (built and checked against 1.7.104).

- Loads Papyrus strings of 4096 or more characters from a save (`ReadableStringTable` load, AE ID 104661 +0x296),
  the crash at `SkyrimSE.exe+14AA7ED` (`104661+0x2ED`, `mov byte ptr [rbx+rax*1], 0x00` with RBX >= 0x1000).
- Exact byte check of the 33-byte reserve step, including its call to ID 104744; on any mismatch nothing is written
  and the bytes found are logged. SE 1.5.97 and VR: "not applied", nothing patched.
- Strings under 4096 characters take the game's own step; saving and the save format are unchanged.
- Log: `PapyrusLongStringFix.log` with the applied line, one line per long string loaded (index and length) and a
  count after every load.
