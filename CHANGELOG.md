# Changelog

## 1.0.0

First public release. One DLL for Skyrim AE 1.6.x / 1.7.x (built and checked against 1.7.104).

- Loads Papyrus strings of 4096 or more characters from a save (`ReadableStringTable` load, AE ID 104661 +0x296),
  the crash at `SkyrimSE.exe+14AA7ED` (`104661+0x2ED`, `mov byte ptr [rbx+rax*1], 0x00` with RBX >= 0x1000).
- Exact byte check of the 33-byte reserve step, including its call to ID 104744; on any mismatch nothing is written
  and the bytes found are logged. SE 1.5.97 and VR: "not applied", nothing patched.
- Strings under 4096 characters take the game's own step; saving and the save format are unchanged.
- Log: `PapyrusLongStringFix.log` with the applied line, one line per long string loaded (index and length) and a
  count after every load.
