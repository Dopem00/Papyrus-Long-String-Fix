# Papyrus Long String Fix

![Papyrus Long String Fix](docs/banner.png)

A small SKSE plugin for Skyrim Special Edition (Anniversary Edition 1.6.x / 1.7.x; built and checked against 1.7.104).
It fixes a crash to desktop while a save loads: the game writes Papyrus strings of any length up to 65535 characters
into a save, but its loader can only read strings of up to 4095 characters. A save that holds a longer one crashes on
every load attempt.

**Download:** [Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/203904) · [GitHub releases](https://github.com/Dopem00/Papyrus-Long-String-Fix/releases)

## The bug in plain words

Every save stores the strings that Papyrus scripts are holding at that moment (variables, properties, function
arguments). When the save loads, the game copies those strings into 4 KB blocks. It never checks whether a string fits
in one block. A string of 4096 characters or more runs past the end of its block, overwrites the block's own
bookkeeping, and the game crashes while the save is still loading.

Writing such a string is fine: the save code accepts lengths up to 65535. So the save looks normal, and only loading
it fails. Any script that builds a long text (a long log line, a JSON blob, a big UI text, a list joined into one
string) and happens to hold it when an autosave or quicksave is made can produce a save that will never load again.

This plugin gives such a string its own buffer of the right size. Every string under 4096 characters goes through the
game's own code, unchanged.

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

## How to tell it works

Log: `Documents/My Games/Skyrim Special Edition/SKSE/PapyrusLongStringFix.log`.

- `applied: ID 104661 +0x296 ...`: the fix is active.
- `long string loaded: index N, length L (vanilla limit 4095)`: one line per long string in the save being loaded
  (the index and the length, never the text). Each one would have been the crash.
- `save load finished: fixed N long strings (loaded)`: after every load. `fixed 0` is the normal case.
- `freed N long string buffer(s) of the last load`: on the next load or new game.
- `not applied ...`: your game's code is different, or you run SE / VR. Nothing was changed. If it says
  `(bytes differ)`, the next line holds the bytes found; please send us the log.

## Runtime coverage

- **AE 1.7.104:** built against it and checked byte for byte; the site, the cave and the call it reuses were
  disassembled from the real executable.
- **Other AE builds (1.6.x / 1.7.x):** the Address Library IDs are the same (104661 and 104744; on 1.6.1170 they are at
  0x143E4F0 / 0x14428C0 with the same sizes). The plugin patches only if all 33 bytes of the site match exactly and its
  call lands on ID 104744; otherwise it logs `not applied (bytes differ)` and changes nothing.
- **SE 1.5.97 and VR 1.4.15:** not supported. The plugin loads, logs `not applied` and changes nothing.

## Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444) (AE version)

No esp, no settings. Safe to install at any time. To uninstall, remove the DLL: the plugin writes nothing into saves.
A save made while it was installed loads without it, unless that save itself holds a string of 4096+ characters (the
same vanilla limit as before).

## Technical write-up

Address Library IDs are AE IDs (shared by 1.6.x and 1.7.x); addresses are from 1.7.104.

| ID | What it is |
|---|---|
| 104661 | Reads the Papyrus string table of a save (`0x1414AA500`) |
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

## Building

CommonLibSSE NG (alandtse/CommonLibVR 12.1+, which reads Address Library format 5), vcpkg, MSVC, Ninja:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static -DCOMMONLIB_PATH=<CommonLibVR>
cmake --build build --target PapyrusLongStringFix test_longstring
```

Offline test: `test_longstring [<SkyrimSE.exe 1.7.104> <dump.bin>]`. It checks the reserve logic against the vanilla
expression over every u16 length and 2 million random cases, and simulates the reader loop with long strings (text
intact, no overrun, the same chunk count as vanilla, no shadow left in the list). With the exe, it also checks the real
site bytes, refuses changed bytes or a wrong call target, and writes the patch + cave for `tests/disasm_site.py`
(needs capstone).

## Licence

GPL-3.0-or-later (LICENSE, NOTICE, THIRD-PARTY-NOTICES.txt). Built on CommonLibSSE NG, spdlog, {fmt} and Xbyak;
their licences are in THIRD-PARTY-NOTICES.txt.
