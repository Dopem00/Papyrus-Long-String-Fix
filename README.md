# Papyrus Long String Fix

![Papyrus Long String Fix](docs/banner.png)

A small SKSE plugin for Skyrim Special Edition: AE 1.6.x / 1.7.x (built and checked against 1.7.104), SE 1.5.97 and
VR 1.4.15, in one DLL. It fixes a crash to desktop while a save loads: the game writes Papyrus strings of any length up to 65535 characters
into a save, but its loader can only read strings of up to 4095 characters. A save that holds a longer one crashes on
every load attempt.

**Download:** [Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/203904) · [GitHub releases](https://github.com/Dopem00/Papyrus-Long-String-Fix/releases)

**Also available in one file:** [Dopem's Fixes - All in One](https://github.com/Dopem00/Dopems-Fixes) ([Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/204402)) has this same fix together with FaceMorphLock Fix, Door Path Null Cell Fix and NPC Height and Weight Fix, with one switch per fix. If you want only this fix, stay here. You do not need both.

## The bug in plain words

Every save stores the strings that Papyrus scripts are holding at that moment (variables, properties, function
arguments). When the save loads, the game copies those strings into 4 KB blocks. It never checks whether a string fits
in one block. A string of 4096 characters or more runs past the end of its block, overwrites the block's own
bookkeeping, and the game crashes while the save is still loading.

Writing such a string is fine: the save code accepts lengths up to 65535. So the save looks normal, and only loading
it fails. Any script that builds a long text (a long log line, a JSON blob, a big UI text, a list joined into one
string) and happens to hold it when an autosave or quicksave is made can produce a save that will never load again.

To be exact, the game counts bytes, and 4,095 of them fit. An English letter is 1 byte. Letters like ä or я usually take
2, Chinese and Japanese signs mostly 3, so there a shorter text is enough. This README says "characters" for short.

This plugin gives such a string its own buffer of the right size. Every string under 4096 characters goes through the
game's own code, unchanged.

**You write scripts?** The game reads the strings of a compiled script (`.pex`) with the same function, and those
include `{}` comments. [Papyrus Pitfalls](https://github.com/Dopem00/Papyrus-Pitfalls) ([Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/204994)) is our
free checker: it finds strings that are too long before you release your mod. By the code, this fix should help with
such a script too. It is made for saves and was tested with saves; a script has not been tried in the game.

## How to recognise the crash

Crash Logger SSE AE VR shows on 1.7.104 (other plugins' frames left out):

```
Unhandled exception "EXCEPTION_ACCESS_VIOLATION" at 0x7FF... SkyrimSE.exe+14AA7ED	mov byte ptr [rbx+rax*1], 0x00 |  FUN_1414aa500_14AA7ED)

CALL STACK ([P]robable / [S]tack scan):
	[ 0][P] SkyrimSE.exe+14AA7ED	FUN_1414aa500_14AA7ED -> 104661+0x2ED	mov byte ptr [rbx+rax*1], 0x00
	[ 1][P] SkyrimSE.exe+14B7268	BSScript::IVMSaveLoadInterface::LoadGame_14B7268 -> 104829+0x108
	[ 3][P] SkyrimSE.exe+09E58DC	SkyrimVM::LoadGameRestore_9E58DC -> 54049+0x9C
	[ 4][P] SkyrimSE.exe+09E1C22	SkyrimVM::LoadPapyrus_9E1C22 -> 54018+0x22
	[ 5][P] SkyrimSE.exe+061C28E	anonymous_namespace::Win32FileType::LoadFile_61C28E -> 35641+0xEE
	[ 6][P] SkyrimSE.exe+0619326	BGSSaveLoadGame::LoadGame_619326 -> 35600+0x9B6

REGISTERS:
	RBX 0x13D3             (size_t) [5075]
```

The key signature is `SkyrimSE.exe+14AA7ED` (`104661+0x2ED`, `mov byte ptr [rbx+rax*1], 0x00`) under
`IVMSaveLoadInterface::LoadGame` while a save loads, with **RBX = 0x1000 or more** (RBX is the length of the string
being read). On 1.6.1170 the same crash is at `SkyrimSE.exe+143E7DD`, also `104661+0x2ED`. It happens on every attempt
to load that save, and other saves load fine.

On SE 1.5.97 the string is read by a small helper (ID 97939) called from the same loader (ID 97931), so the crash is
at `SkyrimSE.exe+12515D4` (`97939+0x44`, `mov byte ptr [rbp+rcx], 0`, RBP = the length, 0x1000 or more), with
`97931+0x161` one frame below it. On VR 1.4.15 it is `97939+0x44` as well.

## How to tell it works

Log: `Documents/My Games/Skyrim Special Edition/SKSE/PapyrusLongStringFix.log`.

- `applied: ID 104661 +0x296 ...`: the fix is active.
- `long string loaded: index N, length L (vanilla limit 4095)`: one line per long string in the save being loaded,
  while it loads. Each one would have been the crash.
- `save load finished: fixed N long strings (loaded)`: after every load. `fixed 0` is the normal case. From 1.2.0,
  when N is not 0, the lines after it say which scripts hold the strings (see "Which mod's string?" below), and an
  on-screen notice says it once per load.
- `freed N long string buffer(s) of the last load`: on the next load or new game.
- `not applied ...`: your game's code is different. Nothing was changed. If it says `(bytes differ)`, the next
  lines hold the bytes found (on SE / VR, the whole loader function between `code dump for the author` and
  `code dump end`); please send us the log. If another plugin has changed the same place, a line names it.
- SE / VR only: `... is also hooked by <plugin>`: that plugin has a hook at the start of the same function. Both work.
- SE / VR only: `SE runtime: ...` / `VR runtime: ...` first, then `applied: ID 97931 +0x107 ...` (VR:
  `applied: offset 0x12ABA50 +0x107 ...`). SE 1.5.97 is confirmed in game by BlockCode (20 Dec). VR has not been
  tested in game yet, so on VR the log asks you to tell us that it applied: please do.

## Which mod's string? (from 1.2.0)

After a load in which the fix repaired long strings, the game shows one notice:

```
Papyrus Long String Fix repaired 2 long strings in this save (biggest: SomeQuestScript.ChatHistory (SomeMod.esp)). See the log.
```

The log then lists each long string, for example:

```
owners: searched the variables, properties and string arrays of 41873 bound script(s)
long string 1 of 2: table index 18734, 7804 characters, starts "{\"entries\":[{\"speaker\":\"Lydia\",\"text\":..."
  held by script SomeQuestScript, property ChatHistory, on Quest 0A012345 SomeQuest (record in: SomeMod.esp)
```

What it can and cannot find:

- The fix steps in while the save's string table is read. At that moment a string is only an index, a length and its
  text: no script has been read yet. So the owners are looked up after the load, when every script is bound again.
- Found: a script variable, an auto property or an element of a string array, on any bound script. The line names the
  script, the variable or property, the element, and what the script is attached to: a quest, reference or other
  record (with the plugins that hold it), an alias and its quest, or a magic effect and its spell.
- Not found, and the log says so: a string held only by a function that was running when the game saved (an argument
  or local variable), or by an object that is no longer bound. The start of the text usually tells which mod wrote it.
- PapyrusUtil (StorageUtil, JsonUtil) and JContainers keep their values in their own co-save or files, not in this
  table, so they never cause this crash. If a script copied such a value into a variable, that variable is named.

- Owners are looked up in two steps: under the VM's script lock the plugin only reads the variables and notes which
  object holds a match; it gives the lock back before it asks the game what that object is (a quest, an alias, a magic
  effect). An object the game no longer has loaded is named by its handle, with "its object is no longer loaded".

### Settings (optional ini)

The download has no ini, so a mod manager update never overwrites your edits. Without one, these defaults apply. To
change them, create `Data/SKSE/Plugins/PapyrusLongStringFix.ini` (in MO2: in its own mod or in overwrite), or copy
[`PapyrusLongStringFix.ini`](PapyrusLongStringFix.ini) from this repository:

```ini
[Report]
bNotify=true
iLogTextChars=60
```

- `bNotify=true`: the notice; `false` turns it off. The log is written either way.
- `iLogTextChars=60`: how many characters of each string's start the log shows; `0` shows none (set it to 0 before you
  post a log if your scripts keep private text, such as chat lines).

The log's `report:` line says whether the ini was read.

## Runtime coverage

- **AE 1.7.104:** built against it and checked byte for byte; the site, the cave and the call it reuses were
  disassembled from the real executable.
- **Other AE builds (1.6.x / 1.7.x):** the Address Library IDs are the same (104661 and 104744; on 1.6.1170 they are at
  0x143E4F0 / 0x14428C0 with the same sizes). The plugin patches only if all 33 bytes of the site match exactly and its
  call lands on ID 104744; otherwise it logs `not applied (bytes differ)` and changes nothing.
- **SE 1.5.97:** IDs from public address data (Address Library), code read from the real 1.5.97 executable offline:
  the loader is ID 97931 and has the same bug. The plugin patches only if the prologue (or another plugin's hook over
  it), the 63-byte reserve step and the reader call all match exactly; otherwise it logs `not applied (bytes differ)` plus the function's bytes and
  changes nothing. Confirmed in game by BlockCode (20 Dec): 1.1.0 logged `applied: ID 97931 +0x107` and the code
  matched byte for byte.
- **VR 1.4.15:** addresses from the VR Address Library's public source table (the same three functions at the same
  sizes as SE). The three IDs are not in the database the VR Address Library ships, so VR uses fixed offsets, on
  1.4.15.0 only. The expected code is SE 1.5.97's; it is patched only on that exact match, else
  `not applied (bytes differ)` plus the bytes. Not tested in game yet: if it says not applied, send us the log.

## Compatibility with Open Papyrus

Compatible. Open Papyrus still hands save loading to the game's own string table reader, the code this fix patches,
and its pull request [#34](https://github.com/Nightfallstorm/OpenPapyrus/pull/34) showed the same crash at the same
address with Open Papyrus 1.1.2, so the fix applies the same way. That pull request is still open and not in Open Papyrus
1.1.4 (25 December 2026). If it is merged as it is now, the two should not clash: it replaces the whole function at its
start, so the place this fix patches is not used any more. Not tested together in game yet: if you run both, please post your `PapyrusLongStringFix.log`.

## Requirements

- [SKSE64](https://skse.silverlock.org/) (VR: [SKSEVR](https://skse.silverlock.org/))
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444): take the main file (All in One).
  The same file works for 1.5.97, 1.6 and 1.7. VR does not need the VR Address Library for this plugin.
- The [Microsoft Visual C++ Redistributable](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist) (x64,
  the latest 2015-2022 version; most setups have it already): since 1.2.0 the plugin uses the shared C runtime.
- A missing Address Library file or ID on SE is one `not applied` log line, never a crash or a message box.

No esp; an optional ini for the notice (not in the download, see "Settings"). Safe to install at any time. To uninstall, remove the DLL: the plugin writes nothing into saves.
A save made while it was installed loads without it, unless that save itself holds a string of 4096+ characters (the
same vanilla limit as before).

## Technical write-up

Address Library IDs are AE IDs (shared by 1.6.x and 1.7.x); addresses are from 1.7.104.

| ID | What it is |
|---|---|
| 104661 | Reads a Papyrus string table (`0x1414AA500`): of a save (104829 +0x103), and of a compiled script (104575 +0x14D, 104579 +0x18) |
| 104744 | Gives the string table its next 4 KB chunk (`0x1414AE8D0`) |
| 104679 | Writes the string table; accepts lengths up to 65535 |

A chunk is `alloc(0x1018)`: 0x1000 data bytes, `cur` at +0x1000, `end` at +0x1008. Per string, 104661 reads a u16
length into `bx` and reserves `len + 1` bytes in the current chunk (`rbp`). The reserve step, 33 bytes at +0x296:

```
+0x296  movzx ecx,bx
+0x299  inc rcx                    ; len + 1
+0x29C  add rcx,[rbp+0x1000]       ; cur + len + 1
+0x2A3  cmp rcx,[rbp+0x1008]       ; fits before end?
+0x2AA  jbe +0x2B7
+0x2AC  mov rcx,rsi
+0x2AF  call 104744                ; next chunk
+0x2B4  mov rbp,rax
+0x2B7  ...                        ; read len bytes at cur, store the terminator (+0x2ED), advance cur
```

A string with `len + 1 > 0x1000` does not fit even a fresh chunk. The read writes text over that chunk's own
`cur`/`end`, and the terminator store at +0x2ED faults.

The fix:

- The 33 bytes at +0x296 are checked byte for byte, including that the call lands on ID 104744. Only then are they
  replaced by a jump to a small cave (in the SKSE trampoline), which calls the plugin and jumps back to +0x2B7.
- `len + 1 <= 0x1000`: exactly the game's own step (keep the chunk if it fits, else ID 104744).
- Longer: first a fresh vanilla chunk, so the chunk list and its count move as the game would move them. Then the
  reader gets a shadow chunk whose `cur`/`end` frame a heap buffer of `len + 1` bytes. The game reads into that buffer,
  ends it, and makes its `BSFixedString` from it as usual.
- The next string sees the shadow in `rbp` and always takes a fresh vanilla chunk, so nothing else ever lands in a
  shadow. ID 104744 hands out only chunks of its own list and never reads `rbp`, so it cannot return a shadow.
- The buffers are freed on the next `kPreLoadGame` / `kNewGame`. The table's raw entry pointers are only read while
  the table lives (it is unloaded at the end of the load).
- Saving, the save format and every string under 4096 characters stay unchanged.

### SE 1.5.97 and VR 1.4.15

| ID | SE 1.5.97 | VR 1.4.15 | AE equivalent |
|---|---|---|---|
| 97931 | `0x141250FF0` (0x1D0 bytes) | `0x1412ABA50` (0x1D0) | 104661, the loader |
| 98028 | `0x1412556D0` (0xA0) | `0x1412B0070` (0xA0) | 104744, next chunk |
| 97939 | `0x141251590` (0xB0) | `0x1412ABFF0` (0xB0) | inline in 104661 (+0x2C5 .. +0x311) |

Sources: SE IDs from Address Library's `offsets-1-5-97-0` and meh321's SE/AE address match (`1412556D0,14137E400`,
the 1.6.318 start of 104744). 97931 is the only function in the 1.5.97 executable with this reserve step and the only
caller of 98028; 97939 is the reader it calls. VR addresses from the VR Address Library source table (`addrlib.csv`);
the plugin uses them as offsets from the image base on 1.4.15.0, because the shipped VR `database.csv` lacks the IDs.

97931 is 104661's loop with other registers: the chunk in `rbx`, the length in `di`, the list in `r13`, the index in
`esi`. One difference: SE's 98028 returns the new chunk without setting its `cur`/`end`, and 97931 sets them inline
after the call. So the reserve step is 63 bytes at +0x107:

```
+0x107  movzx ecx,di
+0x10A  inc rcx                    ; len + 1
+0x10D  add rcx,[rbx+0x1000]       ; cur + len + 1
+0x114  cmp rcx,[rbx+0x1008]       ; fits before end?
+0x11B  jbe +0x146
+0x11D  mov rcx,r13
+0x120  call 98028                 ; next chunk
+0x125  mov [rsp+0x20],rax         ; never read again
+0x12A  mov rbx,rax
+0x12D  test rax,rax
+0x130  je +0x144
+0x132  add rax,0x1000
+0x138  mov [rbx+0x1008],rax       ; end = data + 0x1000
+0x13F  mov [rax],rbx              ; cur = data
+0x142  jmp +0x146
+0x144  xor ebx,ebx
+0x146  ...                        ; 97939(rbx, stream, len, entry): read at cur, terminator, cur += len + 1
```

The cave calls the same plugin code with SE's registers and jumps back to +0x146; on SE/VR the plugin's call to 98028
also sets `cur`/`end`, exactly as 97931 does. Besides the 63 bytes, the plugin checks the prologue (5 pushes and
`sub rsp,0x40`, so the stack is aligned for the cave's call) and +0x146 .. +0x161 (the chunk in `rbx` goes to the
reader 97939 as its first argument).

## Building

CommonLibSSE NG (alandtse/CommonLibVR 12.1+, which reads Address Library format 5), vcpkg, MSVC, Ninja:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static-md -DCOMMONLIB_PATH=<CommonLibVR>
cmake --build build --target PapyrusLongStringFix test_longstring test_report
```

`test_report [<src/Report.cpp>]` (run from the repo root, or give the path) checks the ini reader, the variable names,
the text start and the notice line, and that no owner is read while the VM's script lock is held: the search order
with a fake lock (also: a search that throws still gives the lock back), and the lock part and the search step of
`src/Report.cpp` itself, found by function name with the comments left out (no type ID, handle policy or editor ID
call in them; `IsHandleObjectAvailable` before `GetObjectForHandle`).

Offline test: `test_longstring [<SkyrimSE.exe 1.7.104> <dump.bin> [<se_97931.bin> <se_dump.bin>]]`. It checks the reserve logic against the vanilla
expression over every u16 length and 2 million random cases, and simulates the reader loop with long strings (text
intact, no overrun, the same chunk count as vanilla, no shadow left in the list). With the exe, it also checks the real
site bytes, refuses changed bytes or a wrong call target, and writes the patch + cave for `tests/disasm_site.py`
(needs capstone). With `se_97931.bin` (SE 1.5.97 ID 97931's 0x1D0 bytes, which you read from your own 1.5.97
executable; not included here) it checks the SE pattern, the same code re-encoded at VR's addresses, the dump format,
and writes the SE patch + cave. Without it, it still runs the SE-shaped loop simulation.

## Licence

GPL-3.0-or-later (LICENSE, NOTICE, THIRD-PARTY-NOTICES.txt). Built on CommonLibSSE NG, spdlog, {fmt} and Xbyak;
their licences are in THIRD-PARTY-NOTICES.txt.

## Thanks

- BlockCode: tested 1.1.0 on Skyrim SE 1.5.97 and posted the log (applied), 20 Dec 2026.
