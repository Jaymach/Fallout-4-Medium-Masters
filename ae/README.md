# MediumMasters (JAMMY) for Fallout 4 Anniversary Edition

**0.1.4, test version. It has not been run in the game yet.** For Fallout 4 **1.11.240** with F4SE **0.7.9** only. The OG
version (1.10.163) is a different DLL: don't mix them up.

It is meant to do what the OG version (beta 12) does: up to 256 medium plugins in slot FD, separate from light plugins, 65,535 new
records each. The plugin format is the same, so the FO4Edit script and the converter should need no AE version.

## First test

Use a test profile and a throwaway save.

1. Install the zip and enable `MediumTest.esp` and `MediumTestPatch.esp`, in that order.
2. Start the game through F4SE and look at `Documents\My Games\Fallout4\F4SE\MediumMasters.log`. It should say
   `patched 26 core sites` and list `medium 00: MediumTest.esp`, and have no line with ERROR.
3. Load a save or start a game, save, quit, and load that save again.
4. Then try a converted plugin, and one that adds a worldspace.

If the plugin can't find its core code, it changes nothing and says so on screen.

## Known limits

- At most 253 full plugins (00-FC) together with medium ones.
- Every game update needs a check and a new version, even though the code is found by pattern: an update can add places that
  need a patch. On any other version F4SE doesn't load it.
- Saves made with medium plugins need this DLL. Keep the `.f4se` and `.fos.mm` files with your saves.
- The game's own comparison of a save's plugins with the loaded ones only covers full plugins, so it doesn't notice a missing medium
  plugin, as with light ones.
- As with light plugins, the lists for hiding objects in distant LOD only know full plugins.
- Other F4SE plugins may not know medium plugins (Base Object Swapper, SPID, RobCo Patcher and others on OG).

## Changes

0.1.4 (Npc19's audit, pull request #6)

- Fixed: a possible crash, or another plugin's fix being undone, if that plugin changed one of the optional places after this one had
  found it at startup. Such a place is now left alone, and the log says which fix is left out.
- Fixed: with 254 full plugins and no medium ones, the last full plugin was treated as medium in terrain, previs, precombines and doors.

0.1.3 (what changed in OG beta 12)

- Fixed: scripts that find a record of their own plugin by calculating with form IDs (`Game.GetForm(self.GetFormID() - ... + ...)`)
  could get another medium plugin's record, or none, depending on the load order. `bScriptIDs=0` in `MediumMasters.ini` turns this off.

0.1.2 (what changed in OG beta 11)

- Fixed: loose objects and doors listed in a medium plugin's own previs (the cell's `XPRI` list) were not drawn while previs was active.
- Added: a message box if there are 254 full plugins together with medium ones, because their form IDs clash.

0.1.1

- Fixed: cells of every medium plugin after the first looked for their previs (`.uvd`) under the wrong file name when the cell loaded.
  The game makes that name in four places, and 0.1.0 only had three.
- Removed: a patch to the comparison of a save's plugins with the loaded ones. It did nothing useful, because that list only has
  full plugins.
- The tests now also cover the medium list that goes with each save.

## Building and testing

`sh build.sh test` (MinGW-w64). `tools/gen_signatures.py Fallout4.exe` makes `src/signatures.h`. In `build`:

```
harness.exe <Fallout4.exe 1.11.240> MediumMasters_test.dll <output folder> [plain|coreclash|optclash|lateclash] [base address]
```

It maps the game twice, patches one copy, runs the same game code in both and compares the results. The Steam exe can be used as it
is. Never commit game files or the harness's output.
