# Wine patch for Rosetta

On Apple Silicon, Wine's 64-bit Windows code runs under Rosetta 2. Rosetta can
leave a thread in 32-bit mode right after Wine's wow64 32→64-bit switch, and
the program then crashes. `wow64cpu-rosetta.dll` is Wine 11.18's
`wow64cpu.dll` (from Gcenx's `wine-devel-11.18-macos-x64.tar.xz`) with
[`patch_wow64cpu.py`](patch_wow64cpu.py) applied: each switch target becomes a
small stub that switches again if it finds itself still in 32-bit mode.

| | SHA-256 |
|---|---|
| `wow64cpu.dll` as shipped | `1479d4dc375016cdc0f9417663169da08a9a761714c72f4a8fe346c6540922af` |
| `wow64cpu-rosetta.dll` (patched) | `fa7ac04e2b3aa68386a774140653f681e16c47925c266a53018d8979695c9a0f` |

The installer only replaces a `wow64cpu.dll` whose hash is the first one, and
only with a file whose hash is the second. CI downloads Wine, applies the
patch, and checks that the result is byte for byte this file.

The patch script is from
[hardparking/link-ecu-linux-tuning](https://github.com/hardparking/link-ecu-linux-tuning/blob/b0bf6edf21738858b91a7ae48296905517378dc1/macos/wine-patch/patch_wow64cpu.py)
(MIT). Wine is LGPL 2.1; its source is at
[gitlab.winehq.org/wine/wine](https://gitlab.winehq.org/wine/wine) (tag
`wine-11.18`), and the patch above is the complete set of changes.
