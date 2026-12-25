# Changelog

## 1.2.2

- Fixed: the plugin did not start when the path to your Documents folder has letters that Windows can't write in its
  own language (a Chinese user name on an English PC, for example), or when the log file could not be written.
- No change to the fix itself, its settings or its log lines. If the plugin starts for you now, you notice nothing.

## 1.2.1

- SE / VR: when another plugin has a hook at the start of the loader function, the fix now works next to it. Before, it
  stayed off, although the two do not touch the same bytes. The log names the other plugin. No plugin that does this is
  known; the check was too strict. AE was never affected.
- When another plugin has changed the exact place this fix patches, the fix still stays off, and the log now names that
  plugin where it can be found out.

## 1.2.0

The fix now says what it repaired. The patch sites, the byte checks and the cave are unchanged from 1.1.0.

- After a load that repaired long strings, the log lists each one: its table index, its length, the start of its text,
  and the script variable, property or string array element that holds it, with the record it is attached to (quest,
  reference, alias and quest, or magic effect and spell) and that record's plugins. A string that only a running
  function held at save time is listed as not found, with its text start.
- One on-screen notice per such load: "Papyrus Long String Fix repaired N long strings in this save (biggest: <owner>).
  See the log."
- Optional `PapyrusLongStringFix.ini`: `bNotify` (default true) and `iLogTextChars` (default 60, 0 = no text in the
  log). Missing = defaults. The download does not include it, so a mod manager update never overwrites a player's
  edits; the README and the repository's sample file show the keys.
- The owners are read after the load from the VM's bound scripts, with plain reads and virtual calls only, under SEH
  and a bounded lock; DebugNotification and the VM singleton are looked up without the fatal Address Library path (AE
  52933 / 400475, SE 52050 / 514315, VR offsets 0x908170 / 0x1F889D8). A missing one only turns that part off.
- Two steps around the VM's script lock: under it, only the scripts' variables are read, and a match keeps its object's
  handle and class names; the owner reads (type IDs, the handle policy, editor IDs), which take other locks, run after
  the lock is given back. The handle policy is asked IsHandleObjectAvailable before GetObjectForHandle, as
  Object::Resolve does. The list's size is read under the lock.
- The script lock is given back by a scope guard, so it is released on every way out of the search step, a C++
  exception included (the exception then goes on to the caller, and the owner reads do not run). Nothing new runs
  under the lock, and players see no change.
- Built with the shared C runtime (`/MD`, the Microsoft Visual C++ Redistributable) instead of building it into the
  DLL. A DLL with the C runtime built in takes fiber local storage (FLS) slots, and Windows 7 and 8 allow only 128 per
  process; when a setup runs out, the game crashes at launch. Needs the latest Visual C++ 2015-2022 Redistributable
  (x64), which most setups already have.
- SE 1.5.97: the log now says "confirmed in game" (BlockCode, 20 Dec) and no longer asks to report it. VR 1.4.15 still
  asks.
- Tests: test_longstring 45 (+2: the pool's snapshot of index, length and text; the report's IDs and offsets),
  test_report 40 (new; 17 of them check the script lock: the search order with a fake lock, a search that throws
  gives the lock back, and the lock part and the search step of src/Report.cpp itself, found by function name with
  the comments left out).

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
