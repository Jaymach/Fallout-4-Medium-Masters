# MediumMasters for Fallout 4 (OG 1.10.163)

Starfield-style **medium master** plugins for old-gen Fallout 4 with F4SE 0.6.23.

| | Full plugin | Medium plugin | Light plugin (ESL) |
|---|---|---|---|
| Load-order slot | its own (00-FC) | shared slot **FD** | shared slot FE |
| How many | 253 | **256** | 4096 |
| New records each | ~16 million | **65,535** (object IDs 0001-FFFF) | 4,095 (001-FFF) |
| Form IDs | `xxyyyyyy` | **`FDxxyyyy`** | `FExxxyyy` |
| Header flag | none | **TES4 flag 0x400** (Starfield's medium flag) | 0x200 |

Medium plugins don't use up the full slots 00-FC, but they can hold 16 times as many new records as a light plugin.
That covers most mods too big to ESLify (quest mods, companions and large interiors).

## Install

1. Put `F4SE\Plugins\MediumMasters.dll` in `Data\F4SE\Plugins\` (or install the zip with Vortex).
2. Start the game through F4SE. `Documents\My Games\Fallout4\F4SE\MediumMasters.log` lists every medium plugin and its
   index, for example `medium 00: MediumTest.esp (form IDs FD000001-FD00FFFF)`. Check it once: every plugin it lists
   should be one you converted.

## Make a plugin medium

`MediumMasters - Set Medium Flag.pas` is adapted from Exo-ESLifier v3 (priority version), with the IOVR baking of
eXoFilenameOverride. Load the plugin in FO4Edit with every plugin that uses it as a master, select the plugin itself
and apply the script. It:

1. refuses `.esl` files, flagged or not (the game always loads them as light plugins), ESL-flagged plugins (remove the
   flag, save, restart FO4Edit, run again), and a selection that leaves out some of the plugin's own records. It also
   refuses a plugin that another loaded plugin injects records into above FFFF; IDs
   of records injected at 0001-FFFF are left alone. Plugins with new worldspaces are fine. If plugins in the `Data` folder
   use this one as a master but aren't loaded, it lists them and asks whether to stop: they would keep the old IDs and point
   to the wrong records in game
2. plans every ID before changing anything: records at 0001-FFFF that a save can know keep their IDs; everyone else
   tries to keep its lower 4 hex digits, by priority (things saves store by ID first, then object mods and static
   collections, loose mods and effects, then the rest); records that lose out take the lowest free ID from 0800 up
3. gives every new INFO an IOVR (Override FileName) of `00` plus its current ID, in the plugin and in its overrides, so
   voice files keep their names. An INFO that already has an IOVR keeps it
4. moves records to free IDs first, then gives the keepers their slots, updating overrides and references in all loaded
   plugins. Links to records that don't exist stay dead: where another record gets that ID, or the ID is above FFFF (the game
   would cut it to four digits), they are set to an ID that no record has
5. reads the plugin again and stops, without setting the flag, if any of its own records is still outside 0001-FFFF or is
   missing
6. sets the header version to 1.0, Next Object ID, and the medium flag (TES4 0x400), and prints the raw flags value,
   because FO4Edit doesn't display that flag. If the plugin has records below 0800, plugins that depend on it and have an
   older header version get 1.0 too, because FO4Edit takes such IDs for the base game's in older ones
7. logs every renumbered record to `Edit Scripts\MediumMasters - <plugin>.log`, one file for each plugin. A later run that
   changes IDs is added to it; a run that changes none leaves it alone

Save the plugin and the plugins whose references changed. Check the log for NPCs (their face files, in
`FaceGenData\FaceGeom` and `FaceCustomization`, are named by FormID),
cells (precombined meshes and previs files are named by the cell's FormID, and the `.cdx` file has it inside: build them again
for renumbered cells; the script says how many there are), static collections (`Meshes\SCOL\<plugin>\CM<FormID>.NIF`), and
anything a script or DLL config names by its ID. Renumbered forms are new forms to an existing save.

Navmeshes list the placed objects that cut them (`MNAM`). FO4Edit's Simple Records option (on by default) hides that list's
FormIDs, so the script changes them itself. Versions of the script up to beta 11 left them as they were: a plugin converted with one of
those may have links above FFFF in its navmeshes, which MediumMasters logs as "above the medium limit". Convert it again from
the original file to put them right.

The script can be run again on a plugin it has already converted, for example after the Creation Kit dropped the flag.

## Test it (MediumTest.esp and MediumTestPatch.esp)

1. Copy both test plugins to `Data` and enable them, with MediumTestPatch.esp after MediumTest.esp.
2. The log should show `medium 00: MediumTest.esp`.
3. Open the console and run:
   - `help MMTest 4`: the three globals should show form IDs **FD000801, FD00F00D, FD00FFFF**.
     F00D and FFFF are beyond a light plugin's limit.
   - `GetGlobalValue MMTestGlobalLow` should be 7, and `GetGlobalValue MMTestGlobalMax` should be 65535.
   - `GetGlobalValue MMTestGlobalHigh` should be **99**, from MediumTestPatch.esp. That proves a normal plugin can
     override a record in a medium plugin.
4. Saves: run `set MMTestGlobalLow to 123`, save, quit to the main menu and load that save.
   `GetGlobalValue MMTestGlobalLow` should still be 123. A `<save>.fos.mm` file should be next to the save.

## What it changes in the game (all checked byte for byte against 1.10.163 before patching)

The 31 core sites are all-or-nothing: if any of them differs because another mod patched the same code, the plugin
patches nothing, says so in a message box and the log, and medium-flagged plugins load as ordinary full plugins. The
FaceGen mesh-name site, the check whether any mod is loaded and the deferred groups (precombine lookup, terrain, previs
and .cdx) are checked on their own: a mismatch there skips only that fix and is logged.

- **Header read** (`TESFile::LoadTESInfo`): keeps the 0x400 flag, which the engine would otherwise throw away.
- **Load order** (`CompileFiles` twice, `AddCompiledFile`, `HotLoadPlugin`): medium plugins go in a list of their own,
  256 long, and take no place among the full or the light plugins. The engine's loops over its own two lists include the
  medium ones where that matters: opening the files (`CompileFiles`), emptying the lists for a reload (`ClearData`),
  deleting one (`RemoveListFile`) and the check whether any mod is loaded (`CheckModsLoaded`). Buffout 4 and Addictol
  replace that last check to keep achievements on; if they have, it is left as they made it.
- **Index fields**: a medium plugin has compile index `FD` and small index `medium index << 4`, so the usual sum
  `compileIndex << 24 | smallIndex << 12 | ID` gives its real form ID. The game would give all files with index `FD` one
  disk page cache; medium files get none, as light files do.
- **Plugin list in saves** (`SavePluginList`, `BGSFormStreamer::WriteHeader`): a save has room for full and light
  plugins only. The medium ones are written after all the light ones, so light plugins keep their numbers and the save
  still names every plugin. Saves of beta 4 and older, where they stand between the light ones, still load.
- **Form IDs** (`TESFile::AdjustFormIDFileIndex`): every load-time form ID goes through this function, and records in
  medium plugins get `FDxxyyyy` there.
- **New or override reference** (`TESObjectREFR::InitItemImpl`): the engine compares a reference's top byte with its
  plugin's slot number, which is `FD` for medium plugins.
- **Form ID to plugin** (7 places): `FD` IDs find their medium plugin. These are the lookups in:
  - file collections
  - `GetCompiledFileForFormID`
  - `BGSConstructFormsInAllFilesMap`
  - save loading
  - form streaming
  - precombined-mesh folder names
  - voice-file folder names
- **Plugin's own object ID** (9 places): masked with 0xFFFF for medium plugins. These are:
  - static-collection mesh names (2)
  - FaceGen face texture names (2: `FaceCustomization\<plugin>\%08X_*.dds`)
  - FaceGen head mesh name (`FaceGenData\FaceGeom\<plugin>\%08X.NIF`, `TESNPC::GetFaceGenGeomFileName`)
  - voice-file names
  - holotape text
  - cell grouping keys (2)
- **Mods-menu reloads**: the medium list is emptied and filled again with the engine's own, also when you change mods in
  the in-game Mods menu.
- **F4SE co-saves**: F4SE's `ResolveFormId` and `ResolveHandle` are wrapped so that medium form IDs and object
  handles map by plugin name too. That covers other F4SE plugins' co-save data and F4SE's own: its saved script
  event registrations (remote events, key, control, camera and furniture events) resolve through the same interface
  table (`PapyrusEvents.h` in F4SE 0.6.23). IDs of a plugin that was full or light in the save and is medium now are
  mapped too: F4SE itself would give them a light plugin's ID. After each load the log reports how many medium form IDs
  F4SE resolved and how many it dropped, because their plugin is no longer loaded or has no room for them in its new type.
- **Accidental flags**: a plugin with the 0x400 flag whose header says it has used object IDs above FFFF (Next
  Object ID above 010000) loads as a full plugin, with a warning in the log. A stray flag can't make its records
  collide. The FO4Edit script sets Next Object ID when it converts a plugin.
- **If the core patches can't be installed**, a message box says so at startup: saves made with medium plugins must not
  be loaded then, because their records would be lost.
- **Integrity check**: once every F4SE plugin has loaded, and again when game data has loaded, the log confirms the
  patches are still intact. If another plugin has overwritten one, the log reports an error; for a core patch, a message
  box says so too, because saves are at risk.
- **Saves**: every save records its medium plugins in index order, twice: in F4SE's co-save (`<save>.f4se`) and in a
  `<save>.fos.mm` text file. On load, a medium form ID maps to its plugin by name, so adding, removing or reordering
  medium plugins mid-playthrough is handled. A medium plugin that was removed drops its forms, as any removed plugin
  does. If one of the two is missing, the other is used. If they differ, one was left over from another save of that name:
  the one that fits the plugin list inside the save is used, and the co-save's if that doesn't settle it. From beta 10 a
  list that can't be that save's is never used, even when it is the only one, and a save with 254 full plugins keeps its
  FD form IDs with the 254th plugin. An incomplete list
  is never used, except that a beta 1 list cut off between two lines can't be recognised. The log says which list was
  used, and when there is none while a medium plugin is loaded. Saves made with beta 1 or 2 have only the `.fos.mm`,
  which is still read.
- **Plugins that became medium, or stopped being medium, since the save**: form IDs map to the same object ID in the
  plugin's new range. That is the right record as long as the plugin's records kept their object IDs. An ID that doesn't
  fit the new type is dropped, because cutting it would give another record: above FFFF for medium, above FFF for light.

## Limits and untested areas

- **Saves made with medium plugins need this DLL.** Without it those plugins load as full plugins and the save's
  form IDs no longer match.
- Object and tree LOD stores 24-bit form IDs without the plugin's index, and the game tries them against full plugins only
  (`BGSDistantObjectBlock::Prepare`, `BGSDistantTreeBlock::UpdateTreeVisibility`). LOD of a medium plugin's own references
  may therefore stay visible when the reference is disabled, as with light plugins.
- At most 253 full plugins (00-FC) together with medium ones. A 254th would share slot FD with them; a message box and the
  log say so. Without medium plugins, 254 full ones work as they do without MediumMasters.
- **Forms in medium plugins in DLL config files.** Checked by running the lookup code of these versions outside the game,
  not in game. Write only the last four digits of the ID (`F00D`, not `FD01F00D`).
  - Base Object Swapper 1.1.0: works.
  - Spell Perk Item Distributor 2.0: IDs work. A filter by plugin name matches the records of every medium plugin.
  - RobCo Patcher 6.0.6: not reliable. IDs resolve to medium plugin 00, and a config file named after a medium plugin is
    skipped.
  - Mod Configuration Menu 1.39, Extended Dialogue Interface, Pip-Boy Tabs, Deadeye, Bullet Counted Reload and a number of
    others look records up the way RobCo Patcher does: right for medium plugin 00 only. An MCM menu that names records of
    its own plugin (`MyMod.esp|F00D`) therefore breaks when that plugin becomes medium, unless it is medium 00.
  - Others: a DLL that adds both index fields to the ID gets the right form; one that uses only the compile index gets a
    form of medium plugin 00.
- **Plugins that go through the game's lists don't see medium plugins**, because they are in neither. That includes
  two functions F4SE adds to Papyrus, `Game.GetInstalledLightPlugins` and `Game.GetPluginDependencies`, and probably the
  plugin list in crash logs. The game's own `Game.IsPluginInstalled` and `Game.GetFormFromFile` work: they look the
  plugin up by name in the list of all plugins.
- **Terrain, precombines and previs** in medium plugins (below) were tested in the emulator and test harness, not yet
  in game with a real medium worldspace mod. That medium objects stay visible when kept out of the previs table, and
  that medium terrain is drawn in a worldspace with previs, is reasoned from the game code, not yet seen in game.
- **The Creation Kit drops the flag** when it saves a plugin. Run the FO4Edit script again after CK edits.
- **Converting a plugin you already use** mid-playthrough keeps its save data only if its records all keep their IDs
  (object IDs already 0001-FFFF, which every light plugin's are). Renumbering breaks references in existing saves, just
  as ESL compaction does.
- **Tools** see medium plugins as ordinary plugins. FO4Edit, the Creation Kit, LOOT and Vortex don't know the flag:
  FO4Edit keeps it when saving, and Vortex may warn about the full-plugin count.

## Terrain, precombines and previs for medium plugins

MediumMasters makes new-worldspace terrain, precombined meshes, previs and the `.cdx` index work for **medium**
plugins. It does **not change anything for light (ESL-flagged) plugins**: keep ESLTerrainFix.dll installed for those.
The two work together in either load order. MediumMasters patches these sites after every F4SE plugin has loaded. Where
ESLTerrainFix has patched a site, MediumMasters takes medium (FD) form IDs and hands everything else to ESLTerrainFix's
code. Without ESLTerrainFix, everything that isn't medium runs the game's original code.

- **Terrain**: while the game reloads a cell's LAND, the form/group-label check (0x1401547E0) matches a medium form by
  its 4-digit object ID.
- **Precombined meshes**: folder names use `& 0xFFFF` for medium cells.
- **Previs (.uvd)** names (3 sites): the same mask for medium cells.
- **.cdx**: a medium plugin's index is `FD | medium index << 8`, and its keys get the medium index in bits 48-55, so
  they match the runtime FormIDs. The cell IDs the game reads back from it get their medium index again; up to beta 3
  they didn't, so only the first medium plugin's precombined meshes in new cells could load.
- **Doors with previs**: the game keeps a set of closed doors, keyed by form ID, and looks a door up there by the ID in the
  `.uvd`, which has no medium index. A medium door is now filed under its 4-digit ID, so previs sees it closed (site
  0x1427B0337). Up to beta 6 only the first medium plugin's closed doors were found; the others counted as open, so the
  game drew what is behind them.
- **`coc` to an exterior cell by name**: the game searches full plugins only; medium ones are now searched after them
  (calls at 0x140D3F65D and 0x140E9A9F3). Console `help` still doesn't list the cells of light or medium plugins.

- **Scripts that work out form IDs**: some scripts find a record of their own plugin with
  `Game.GetForm(self.GetFormID() - <own old ID> + <other old ID>)`. In a medium plugin the result can land in another medium
  plugin's IDs (or outside slot FD) when the two old IDs differ above their last four digits, so whether it worked depended on
  the plugin's place in the load order. `GetFormID` (0x1413EE8C0) now remembers, for each script call stack, the medium forms it
  gave IDs of, and `GetForm` (0x1413C5850) turns such an ID back into one of the script's own plugin. It does so only if the
  script asked for no ID in the plugin it landed in, no script was ever given that ID, and its own plugin has a record with those
  last four digits. As with `GetFormFromFile`, the record must have kept the last four digits of its old ID. The log lists
  the first 20 (`script lookup: ...`).

Settings, in `Data\F4SE\Plugins\MediumMasters.ini` (all default to on; they only affect medium plugins):

```ini
[Fixes]
bTerrain=1
bPrecombinesPrevis=1
bScriptIDs=1
```

Each group is checked byte for byte on its own: every site must hold either the 1.10.163 bytes or ESLTerrainFix 1.2's
patch (for terrain also that of ESLTerrainFix 1.0.0, which patched only one of the three sites; the door site, a group of its
own, is patched by ESLTerrainFix from 1.3 on). If one doesn't, only that group is skipped and the log says so. The log also says whether ESLTerrainFix was
found and chained to.

For precombines and previs in a medium plugin, generate them in the Creation Kit while it is an ordinary plugin, with
its object IDs already in 0001-FFFF (run the FO4Edit script first). Ship the generated files unchanged.

**What previs does for a medium plugin:** its precombined meshes are culled by its previs. Its loose references are not in
the previs lookup; they are dynamic objects, as loose references of other mods are.

The game keeps one table that matches previs IDs to loaded 3D. It files its own precombined meshes there under
`FD000000 | (cellX & 31) << 19 | (cellY & 31) << 14 | index`, with x = y = 0 for interior cells, and its previs
culling never builds a medium form ID (`FDmmyyyy`). A medium reference or LAND record filed under its own ID could
therefore replace or remove a precombine's entry, and nearby vanilla precombines could flicker or vanish. MediumMasters
keeps medium form IDs out of that table at all 10 places that file real form IDs; the 4 places that file precombines
are unchanged. Without this, a collision needed a medium object ID whose lower 14 bits are below a loaded cell's
precombine count: `4000-40xx`, `8000-80xx` and `C000-C0xx`, and for medium index 00 in interiors also `0001-00xx`.

**Terrain in a medium worldspace with previs:** while previs is active the game draws only what it finds in that table
and what is on its list of dynamic objects, and medium LAND would be in neither: no terrain, and no grass, because the
visibility callback that turns grass on is keyed the same way. `TESObjectLAND::Attach3D` therefore registers medium LAND
as a dynamic object, with its callback keyed by its node. That is what the game does itself for LAND created at run time.
It is always drawn when in view, not culled by previs.

**References in a medium cell's own previs** (the cell's `XPRI` list: statics too large or awkward to precombine, and
doors): the game doesn't put these on the list of dynamic objects, because it expects to find them in the table by the ID in
the `.uvd`. It tries that ID with slots 01-FE but leaves out FD, so it never found a medium plugin's, and nothing drew them:
up to beta 10 such objects were missing while previs was active. `TESObjectREFR::RegisterWithPrecomputedVisibility` now
registers them as dynamic objects (call at 0x140401687), and still files closed doors for previs. This is always on.

The log line "previs map: N medium registrations kept out so far this session; M medium terrain cells and R medium previs
references drawn as dynamic" (after each load) shows these working. In game, check that a medium plugin's objects in a vanilla exterior cell with
previs stay visible, that nearby vanilla buildings don't flicker, and that a medium worldspace with previs has terrain
and grass.

## Repository layout, building and testing

- `src/MediumMasters.cpp`: the whole F4SE plugin.
- `dist/F4SE/Plugins/MediumMasters.ini`: its settings file. A release zip is `F4SE/Plugins/MediumMasters.dll` plus this.
- `tools/MediumMasters - Set Medium Flag.pas`: the FO4Edit script. `tools/fpcheck/check.sh` syntax-checks it with Free
  Pascal against stub declarations of the xEdit script API (it does not run it).
- `tools/scripttest/run.sh` runs that script, with Free Pascal, on plugins built in memory. Its stand-in for xEdit
  follows xEdit 4.1.5's source, but it is not xEdit.
- `tools/make_test_plugins.py` writes the two test plugins in `testplugins/`.
- `test/harness.cpp`: the test program. `test/fake_f4se.cpp`: its stand-in for F4SE's serialization interface.
- `release/MediumMasters-1.0.0-beta.13.zip`: the plugin built from this source, ready to install with Vortex. Beta 9 was
  tested in game with small test plugins: quests find unloaded references of the second medium plugin (interior and
  worldspace), closed medium doors are filed under the ID previs looks up, and `coc` finds a medium plugin's worldspace.
  Beta 10 changed how saves are read (see Saves above). Beta 11 draws the references in a medium cell's own previs, and
  warns on screen about 254 full plugins. Beta 10 and 11 have run with a full mod list (238 full, 23 medium and 3,054 light
  plugins) next to ESLTerrainFix. Beta 12 helps scripts that work out form IDs; that hasn't been tested in game.
  Beta 13 leaves the last of 254 full plugins alone when there are no medium ones; not tested in game either.

**Build** with MinGW-w64: `sh build.sh` (add `-DMM_TEST` for the build the harness loads, `MediumMasters_test.dll`).

**Test:** the harness needs your own Fallout4.exe 1.10.163 with Steam's DRM wrapper removed. It isn't included and must
never be committed. Build `test/harness.cpp` with `-Wl,--image-base,0x10000000`, and `test/fake_f4se.cpp` as
`f4se_1_10_163_fake.dll` (`-shared`) next to `MediumMasters_test.dll`. Run it on Windows or under Wine:

```
harness.exe <unpacked Fallout4.exe> <MediumMasters_test.dll> <output folder> [plain|esl|esl130|geomclash|visclash|landclash|achievements|esl100] [base address]
```

The base address (such as `0x7FF6A0000000`) maps the game somewhere else than at 140000000 and applies its relocations, as
Windows does. Run `plain` and `esl` that way too: a patch that forgets to relocate an address only fails there.

`plain` tests MediumMasters alone, `esl` applies ESLTerrainFix 1.2's patches first, `esl130` also the door and mesh-owner
patches of 1.3, and `geomclash`, `visclash` and
`landclash` simulate another plugin having patched the FaceGen mesh site, a previs map site or the terrain callback site
first. `achievements` applies the achievements patch of Buffout 4 and Addictol first, `esl100` that of
ESLTerrainFix 1.0.0. The output folder receives the log
and dumps of the patched game code: keep them private, as they contain game code.

## Known issues

- **A save that has lost both its `.f4se` co-save and its `.fos.mm` file** falls back to the save's own plugin order. That
  is wrong if a medium plugin was added, removed or converted since. The log says when it happens, if a medium plugin is
  loaded. Keep the `.f4se` file with its save when you copy it.
- **A medium plugin that is light now** drops saved forms with object IDs above FFF: a light plugin has no room for them.
- **Light and full plugins that became the other** (no medium involved) convert as they do without MediumMasters.
- **IDs below 0800** can't be given out by the FO4Edit script while the plugin's header version is below 1.0: FO4Edit
  treats them as the base game's. That leaves 63,488 new records. A plugin with more needs a master and version
  1.0 first: set File Header > HEDR > Version to 1.0, save, restart FO4Edit and run the script.
- **Records injected above FFFF:** the FO4Edit script refuses a plugin that another loaded plugin injects records into
  above FFFF, because a medium plugin has no room for them. Plugins that aren't loaded in FO4Edit can't be checked.
- **The FO4Edit script** only recognises an earlier conversion by the IOVRs it finds. If an INFO was renumbered by
  another tool that didn't set one, its voice file has to be renamed by hand.
