{$mode delphi}
// Runs "MediumMasters - Set Medium Flag.pas" on small plugins built in memory. See run.sh.
program runtest;
uses SysUtils, Classes, xeditapi, scriptcheck;
var nPass, nFail: Integer;

procedure Check(const what: string; ok: Boolean);
begin
  if ok then begin Inc(nPass); WriteLn('PASS ', what); end
  else begin Inc(nFail); WriteLn('FAIL ', what); end;
end;

// As FO4Edit does: every record of the selected plugin, then Finalize. skip: a record left out of the selection
procedure RunScript(f: TElem; skip: TElem = nil);
var i: Integer; list: TList;
begin
  scriptcheck.Plugin := nil; Messages.Clear;
  if Initialize <> 0 then Exit;
  list := TList.Create;
  for i := 0 to f.Records.Count - 1 do list.Add(f.Records[i]);
  for i := 0 to list.Count - 1 do
    if (list[i] <> Pointer(skip)) and (Process(TElem(list[i])) <> 0) then Break;
  Finalize;
end;

function Snapshot(f: TElem): string;
var i, j: Integer; r: TElem;
begin
  Result := IntToHex(f.Flags, 8) + ' ' + FloatToStr(f.Version) + ' ' + IntToHex(f.NextID, 6);
  for i := 0 to f.Records.Count - 1 do begin
    r := TElem(f.Records[i]); Result := Result + '|' + IntToHex(r.ID, 8) + r.IOVR;
    for j := 0 to High(r.Refs) do Result := Result + ',' + IntToHex(r.Refs[j], 8);
  end;
end;

// Every reference in every file leads to an existing record
function NoBrokenRefs: Boolean;
var i, j, k, n: Integer; r: TElem; found: Boolean;
begin
  Result := True;
  for i := 0 to Files.Count - 1 do for j := 0 to TElem(Files[i]).Records.Count - 1 do begin
    r := TElem(TElem(Files[i]).Records[j]);
    for k := 0 to High(r.Refs) do begin
      found := False;
      for n := 0 to Files.Count - 1 do found := found or (FindRec(TElem(Files[n]), r.Refs[k]) <> nil);
      if not found then begin WriteLn('  broken reference in ', r.EDID, ' to ', IntToHex(r.Refs[k], 8)); Result := False; end;
    end;
  end;
end;

var
  fo4, p, d, d2: TElem;
  kywd, weap, weapHi, clash, info, info2, scol, ovr, ref, dinfo, armo, inj, r: TElem;
  before, before2, after: string;
  i: Integer;

// A plugin file with nothing but a header, in the Data folder
procedure PluginFile(const aName: string; const masters: array of string);
var s: string; i: Integer; f: TFileStream;
begin
  s := 'TES4'#0#0#0#0'................HEDR'#12#0'............CNAM'#2#0'x'#0;
  for i := 0 to High(masters) do s := s + 'MAST' + Chr(Length(masters[i]) + 1) + #0 + masters[i] + #0'DATA'#8#0#0#0#0#0#0#0#0#0;
  f := TFileStream.Create(DataPath + aName, fmCreate); f.WriteBuffer(s[1], Length(s)); f.Free;
end;

function LogText(const plugin: string): string;
var l: TStringList;
begin l := TStringList.Create; l.LoadFromFile(ProgramPath + 'Edit Scripts/MediumMasters - ' + plugin + '.log'); Result := l.Text; l.Free; end;

procedure Base(version: Double; const masters: array of string);
begin
  ResetAll;
  fo4 := NewFile('Fallout4.esm', [], 1.0);
  NewRec(fo4, 'WEAP', $00012345, 'VanillaGun', []);
  p := NewFile('Test Mod.esp', masters, version);
  NewRec(p, 'TES4', 0, '', []);
end;

begin
  ProgramPath := IncludeTrailingPathDelimiter(ParamStr(1));
  DataPath := ProgramPath + 'Data' + PathDelim; Answer := mrYes;

  // ---- 1. A plugin with everything, and two plugins that depend on it
  Base(0.95, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $00012345, 'VanillaGun', []);                          // override: not the plugin's own
  kywd := NewRec(p, 'KYWD', $01000900, 'kw', []);                          // in range, rank 3: gives way to weapons
  weap := NewRec(p, 'WEAP', $01000801, 'gun', [$01000900, $00012345]);     // in range: keeps its ID
  weapHi := NewRec(p, 'WEAP', $01010900, 'gunHigh', [$01000801]);          // wants 0900, which the keyword has
  clash := NewRec(p, 'MISC', $01020801, 'miscClash', [$01010900]);         // wants 0801, taken: moves
  armo := NewRec(p, 'ARMO', $0101F00D, 'armor', [$01020801]);              // keeps F00D
  info := NewRec(p, 'INFO', $01030A00, 'line', [$0101F00D]);
  info2 := NewRec(p, 'INFO', $01030B00, 'lineOwn', []); info2.HasIOVR := True; info2.IOVR := '00ABCDEF';
  scol := NewRec(p, 'SCOL', $01000A00, 'scol', []);                        // in range: file name uses its ID
  NewRec(p, 'STAT', $01000123, 'low', []);                                 // below 0800 with an old header
  p.Flags := 1;
  d := NewFile('Patch.esp', ['Fallout4.esm', 'Test Mod.esp'], 1.0);
  NewRec(d, 'TES4', 0, '', []);
  ovr := NewRec(d, 'WEAP', $01010900, 'gunHigh', [$01000900]);             // override of a record that changes
  dinfo := NewRec(d, 'INFO', $01030A00, 'line', []);
  ref := NewRec(d, 'COBJ', $02000800, 'recipe', [$01010900, $01020801]);   // references to changed records
  inj := NewRec(d, 'KYWD', $01000802, 'injected', []);                     // injected in range: its ID is taken
  d2 := NewFile('Other.esp', ['Test Mod.esp'], 1.0);
  d2.RefsBuilt := False;                                                   // as with Shift held at startup
  r := NewRec(d2, 'FLST', $03000800, 'list', [$01020801, $0101F00D, $01030A00]);
  NewRec(d2, 'WEAP', $01010900, 'gunHigh', []);                            // a second override of the same record
  RunScript(p);
  Check('converted: success message', HasMessage('Success: Test Mod.esp is a medium master'));
  Check('converted: no errors', not HasMessage('Error'));
  Check('converted: flags 1 -> 401', p.Flags = $401);
  Check('converted: header version 1.0', p.Version = 1.0);
  Check('override of a vanilla record untouched', FindRec(p, $00012345) <> nil);
  Check('in-range weapon keeps 0801', weap.ID = $01000801);
  Check('weapon 010900 gets 0900 from the keyword', weapHi.ID = $01000900);
  Check('keyword moved to a free ID', (kywd.ID <> $01000900) and ((kywd.ID and $FFFFFF) <= $FFFF) and (kywd.ID >= $01000800));
  Check('clashing misc moved, not to the injected 0802', (clash.ID <> $01000801) and (clash.ID <> $01000802) and ((clash.ID and $FFFFFF) <= $FFFF));
  Check('armor keeps its last 4 digits', armo.ID = $0100F00D);
  Check('SCOL in range keeps its ID', scol.ID = $01000A00);
  Check('static below 0800 with an old header moved to 0800 or above', FindRec(p, $01000123) = nil);
  Check('INFO: IOVR is the original ID', info.IOVR = '00030A00');
  Check('INFO renumbered to 0A00''s next free, or kept digits', (info.ID and $FFFFFF) <= $FFFF);
  Check('INFO with its own IOVR keeps it', info2.IOVR = '00ABCDEF');
  Check('override of the INFO in the patch has the same IOVR and ID', (dinfo.IOVR = '00030A00') and (dinfo.ID = info.ID));
  Check('override in the patch follows its record', (ovr.ID = weapHi.ID) and (ovr.Master = weapHi));
  Check('second override follows too', (weapHi.Overrides.Count = 2) and (FindRec(d2, weapHi.ID) <> nil));
  Check('injected record untouched', inj.ID = $01000802);
  Check('reference in the patch updated', (ref.Refs[0] = weapHi.ID) and (ref.Refs[1] = clash.ID));
  Check('reference in the override updated', ovr.Refs[0] = kywd.ID);
  Check('references in a plugin without reference info updated', (r.Refs[0] = clash.ID) and (r.Refs[1] = armo.ID) and (r.Refs[2] = info.ID));
  Check('no broken references anywhere', NoBrokenRefs);
  Check('Next Object ID is one above the highest', p.NextID = $F00E);

  // ---- 2. Again on the converted plugin, with the flag dropped by the CK
  p.Flags := 1;
  before := Snapshot(p); before2 := Snapshot(d) + Snapshot(d2);
  RunScript(p);
  p.Flags := p.Flags and not Cardinal($400);
  Check('second run: only the flag changes', (Snapshot(p) = before) and (Snapshot(d) + Snapshot(d2) = before2));
  Check('second run: success', HasMessage('Success'));

  // ---- 3. Refusals: nothing may change
  Base(1.0, ['Fallout4.esm']);
  weap := NewRec(p, 'WEAP', $01010801, 'a', []); NewRec(p, 'WEAP', $01010802, 'b', []);
  before := Snapshot(p);
  RunScript(p, weap);
  Check('partial selection: refused, nothing changed', HasMessage('nothing changed') and (Snapshot(p) = before));
  p.ESL := True; RunScript(p);
  Check('ESL-flagged: refused, nothing changed', HasMessage('is flagged ESL') and (Snapshot(p) = before));
  p.ESL := False;
  p.FileName := 'Test Mod.ESL'; RunScript(p);
  Check('.esl file without the ESL flag: refused, nothing changed', HasMessage('is an .esl file') and (Snapshot(p) = before));
  p.ESL := True; RunScript(p);
  Check('.esl file with the ESL flag: same refusal', HasMessage('is an .esl file') and (Snapshot(p) = before));
  p.ESL := False; p.FileName := 'Test Mod.esp';
  d := NewFile('Injector.esp', ['Fallout4.esm', 'Test Mod.esp'], 1.0);
  inj := NewRec(d, 'KYWD', $01020000, 'injHigh', []);
  RunScript(p);
  Check('injected above FFFF: refused, nothing changed',
    HasMessage('Injector.esp injects') and HasMessage('nothing changed') and (Snapshot(p) = before) and (inj.ID = $01020000));

  // An injected record at the very ID a record of the plugin wants
  Base(1.0, ['Fallout4.esm']);
  weap := NewRec(p, 'WEAP', $01010801, 'a', []);
  d := NewFile('Injector.esp', ['Fallout4.esm', 'Test Mod.esp'], 1.0);
  inj := NewRec(d, 'KYWD', $0100FFFF, 'injTop', []); NewRec(d, 'KYWD', $01000801, 'inj', []);
  RunScript(p);
  Check('injected at a wanted ID: the plugin''s record goes elsewhere', HasMessage('Success') and (weap.ID <> $01000801) and (weap.Overrides.Count = 0));
  Check('injected at FFFF: Next Object ID is 010000', p.NextID = $10000);

  // A plugin with no records of its own (audit of the Skyrim port, BUG-04); another file between them in the load order
  Base(1.0, ['Fallout4.esm']);
  NewFile('Between.esp', ['Fallout4.esm'], 1.0);
  d := NewFile('Injector.esp', ['Fallout4.esm', 'Between.esp', 'Test Mod.esp'], 1.0);
  inj := NewRec(d, 'KYWD', $01054321, 'injHigh', []);
  before := Snapshot(p);
  RunScript(p);
  Check('no own records, injected above FFFF: refused', HasMessage('Injector.esp injects') and HasMessage('nothing changed') and (Snapshot(p) = before));
  Base(1.0, ['Fallout4.esm']);
  NewFile('Between.esp', ['Fallout4.esm'], 1.0);
  d := NewFile('Injector.esp', ['Fallout4.esm', 'Between.esp', 'Test Mod.esp'], 1.0);
  NewRec(d, 'KYWD', $0100F000, 'injLow', []); NewRec(d, 'KYWD', $02054321, 'injOther', []);
  RunScript(p);
  Check('no own records: injected 00F000 counts for Next Object ID, one in another master does not matter', HasMessage('Success') and (p.NextID = $F001));

  // ---- 4. Limits
  Base(0.95, ['Fallout4.esm']);
  for i := 0 to 63487 do NewRec(p, 'KYWD', $01000000 or Cardinal($800 + i), 'k' + IntToStr(i), []);
  RunScript(p);
  Check('63,488 records with an old header fit', HasMessage('Success') and (p.NextID = $10000));
  NewRec(p, 'KYWD', $01010000, 'oneTooMany', []); p.Flags := 0; p.Version := 0.95;
  before := Snapshot(p);
  RunScript(p);
  after := Snapshot(p);
  Check('63,489 with an old header: refused, nothing changed', HasMessage('no free FormIDs left') and (after = before));
  p.Version := 1.0;
  RunScript(p);
  Check('63,489 with version 1.0: fits below 0800', HasMessage('Success') and (FindRec(p, $01010000) = nil) and (p.Records.Count = 63490));

  // ---- 5. No masters: nothing below 0800
  Base(1.0, []);
  NewRec(p, 'KYWD', $01010123, 'lowDigits', []);
  RunScript(p);
  Check('no masters: 010123 does not become 0123', HasMessage('Success') and (FindRec(p, $01000123) = nil) and (FindRec(p, $01000800) <> nil));

  // ---- 5b. Only the extension counts, and .esm files are fine
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01010801, 'a', []); p.FileName := 'My.esl Patch.esp';
  RunScript(p);
  Check('.esp with ".esl" inside its name: converted', HasMessage('Success') and (p.Flags = $400));
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01010801, 'a', []); p.FileName := 'Test Mod.esm'; p.Flags := 1;
  RunScript(p);
  Check('.esm: converted', HasMessage('Success') and (p.Flags = $401));

  // ---- 6. A locked record in another plugin: the plugin is not flagged
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01010801, 'a', []);
  d := NewFile('Locked.esp', ['Fallout4.esm', 'Test Mod.esp'], 1.0);
  NewRec(d, 'COBJ', $02000800, 'lockedRecipe', [$01010801]).Locked := True;
  RunScript(p);
  Check('reference that can''t be changed: error, not flagged', HasMessage('Close xEdit without saving') and (p.Flags and $400 = 0));

  // ---- 7. The objects that cut a navmesh (MNAM), which xEdit shows as bytes: 010801 keeps 0801, 020801 moves
  Base(1.0, ['Fallout4.esm']);
  weap := NewRec(p, 'REFR', $01010801, '', []);
  clash := NewRec(p, 'REFR', $01020801, '', []);
  ref := NewRec(p, 'NAVM', $00000C00, '', []);                             // override of a vanilla navmesh
  ref.MNAM := '01 08 01 01 02 00 05 00 06 00 45 23 01 00 01 00 07 00 01 08 02 01 00 00 01 08 07 01 01 00 01 08';
  d := NewFile('Patch.esp', ['Test Mod.esp', 'Fallout4.esm'], 1.0);        // here the plugin's records start with 00
  NewRec(d, 'TES4', 0, '', []);
  ovr := NewRec(d, 'NAVM', $02000900, '', []);
  ovr.MNAM := '01 08 01 00 01 00 02 00 01 08 01 01 00 00';
  RunScript(p);
  Check('navmesh cuts: success', HasMessage('Success') and (weap.ID = $01000801) and (clash.ID = $01000800));
  Check('navmesh cuts: changed, with the triangles, vanilla and dead links as they were', ref.MNAM =
    '01 08 00 01 02 00 05 00 06 00 45 23 01 00 01 00 07 00 00 08 00 01 00 00 01 08 07 01 01 00 01 08');
  Check('navmesh cuts: changed in another plugin, by its own master list', ovr.MNAM = '01 08 00 00 01 00 02 00 01 08 01 01 00 00');
  Check('navmesh cuts: dead links reported', HasMessage('point to records above FFFF'));
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'REFR', $01010801, '', []);
  NewRec(p, 'NAVM', $00000C00, '', []).MNAM := '01 08 01 01 02 00 05 00';
  RunScript(p);
  Check('navmesh cuts: a list that can''t be read is an error', HasMessage('could not read the list') and (p.Flags and $400 = 0));

  // ---- 8. Plugins that depend on it and aren't loaded (audit of 31 December 2026)
  PluginFile('Loose.esp', ['Fallout4.esm', 'Test Mod.esp']);
  PluginFile('Unrelated.esp', ['Fallout4.esm', 'Other Test Mod.esp2']);
  PluginFile('Patch.esp', ['TEST MOD.esp']);
  PluginFile('Test Mod.esp', ['Fallout4.esm']);
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01010801, 'a', []);
  NewFile('Patch.esp', ['Test Mod.esp'], 1.0);
  before := Snapshot(p); Asked := 0; Answer := mrYes;
  RunScript(p);
  Check('not loaded: asked, and on Yes (stop) nothing changed', (Asked = 1) and HasMessage('Loose.esp') and HasMessage('nothing changed') and (Snapshot(p) = before));
  Check('not loaded: only those that depend on it and aren''t loaded', not HasMessage('Unrelated.esp') and not HasMessage('Patch.esp'));
  Answer := mrNo; RunScript(p);
  Check('not loaded: converted on No', HasMessage('Success') and (p.Flags = $400));
  DeleteFile(DataPath + 'Loose.esp'); Asked := 0; p.Flags := 0; RunScript(p);
  Check('all loaded: not asked', (Asked = 0) and HasMessage('Success'));

  // ---- 9. Records below 0800 and patches with an old header
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01000123, 'lowGun', []); NewRec(p, 'WEAP', $01010801, 'a', []);
  d := NewFile('Old.esp', ['Fallout4.esm', 'Test Mod.esp'], 0.95); d2 := NewFile('Else.esp', ['Fallout4.esm'], 0.95);
  RunScript(p);
  Check('record below 0800: a patch gets header version 1.0, others don''t', (d.Version = 1.0) and (d2.Version < 1) and HasMessage('Old.esp set to 1.0'));
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01010801, 'a', []);
  d := NewFile('Old.esp', ['Fallout4.esm', 'Test Mod.esp'], 0.95);
  RunScript(p);
  Check('nothing below 0800: the patch gets 1.0 all the same', d.Version = 1.0);
  Base(0.95, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01010801, 'a', []);
  RunScript(p);
  Check('header version 0.95 becomes 1.0', (p.Version = 1.0) and HasMessage('Success'));
  Base(0.94, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $01010801, 'a', []);
  d := NewFile('Old.esp', ['Fallout4.esm', 'Test Mod.esp'], 0.94); d2 := NewFile('New.esp', ['Fallout4.esm', 'Test Mod.esp'], 1.5);
  RunScript(p);
  Check('other header versions stay', (Abs(p.Version - 0.94) < 0.001) and (Abs(d.Version - 0.94) < 0.001) and (d2.Version = 1.5) and HasMessage('Success'));
  Check('... with a warning for a patch below 1.0 only', HasMessage('header version of Old.esp is still 0.94') and not HasMessage('version of New.esp'));

  // ---- 10. Links to records that don't exist
  Base(1.0, ['Fallout4.esm']);
  weap := NewRec(p, 'WEAP', $01010801, 'a', []);                           // gets 0801
  ref := NewRec(p, 'COBJ', $01000900, 'r', [$01000801, $01020801, $01000805, $00099999, $01010801]);
  d := NewFile('Patch.esp', ['Test Mod.esp'], 1.0);
  r := NewRec(d, 'FLST', $02000800, 'list', [$01050900]);
  RunScript(p);
  Check('dead links: success', HasMessage('Success') and (weap.ID = $01000801));
  Check('dead link to an ID that a record gets now: to an unused ID', ref.Refs[0] = $0100FFFF);
  Check('dead link above FFFF: the same', (ref.Refs[1] = $0100FFFF) and (r.Refs[0] = $0100FFFF));
  Check('dead link to an ID that stays free, and one to another plugin: left', (ref.Refs[2] = $01000805) and (ref.Refs[3] = $00099999));
  Check('a good link beside them follows its record', ref.Refs[4] = $01000801);
  Check('the unused ID doesn''t count for Next Object ID', p.NextID = $901);
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'WEAP', $0100FFFF, 'top', []); p.Flags := $400;                // converted before; the patch wasn't loaded then
  d := NewFile('Patch.esp', ['Test Mod.esp'], 1.0);
  r := NewRec(d, 'FLST', $02000800, 'list', [$0101FFFF]);
  RunScript(p);
  Check('converted before: an old link of a patch is reported, not changed', (r.Refs[0] = $0101FFFF) and HasMessage('Patch.esp points to 01FFFF'));

  // ---- 11. The list of changes: one for each plugin, and later runs don't lose it
  Base(1.0, ['Fallout4.esm']); p.FileName := 'Mod A.esp';
  NewRec(p, 'WEAP', $01010801, 'gunA', []); RunScript(p);
  Base(1.0, ['Fallout4.esm']); p.FileName := 'Mod B.esp';
  NewRec(p, 'WEAP', $01020802, 'gunB', []); RunScript(p);
  Check('lists: each plugin has its own', (Pos('010801 -> 000801', LogText('Mod A.esp')) > 0) and (Pos('gunB', LogText('Mod A.esp')) = 0) and
    (Pos('020802 -> 000802', LogText('Mod B.esp')) > 0));
  before := LogText('Mod B.esp'); RunScript(p);
  Check('lists: a run that changes nothing leaves it', LogText('Mod B.esp') = before);
  NewRec(p, 'WEAP', $01030803, 'gunC', []); RunScript(p);
  Check('lists: a run that changes more is added', (Pos(before, LogText('Mod B.esp')) = 1) and (Pos('030803 -> 000803', LogText('Mod B.esp')) > 0));
  Base(1.0, ['Fallout4.esm']);
  NewRec(p, 'NPC_', $01010801, 'npc', []); RunScript(p);
  Check('NPC warning names both kinds of face file', HasMessage('FaceGeom\Test Mod.esp') and HasMessage('FaceCustomization\Test Mod.esp'));

  WriteLn(nPass, ' passed, ', nFail, ' failed');
  if nFail > 0 then Halt(1);
end.
