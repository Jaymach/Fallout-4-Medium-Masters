{
  Convert a plugin to a medium master (for the MediumMasters F4SE plugin, Fallout 4 OG), keeping the lower 4 hex digits
  of each FormID where possible. Adapted from Exo-ESLifier v3 (priority version, by PJM and eXo), with the IOVR baking
  of eXoFilenameOverride.

  A medium master shares load-order slot FD with up to 255 others; its records get FormIDs FDxxyyyy, so each record's
  object ID must be 0001-FFFF (65,535 records). The medium flag is TES4 record flag 0x400 (Starfield's).

  Run it on the WHOLE plugin (select the plugin itself), with every plugin that has it as a master loaded too: their
  overrides and references are updated along with it. Those that are in the Data folder but not loaded are listed, and the
  script asks before it goes on: they would keep the old IDs. Then save all changed plugins. It is safe to run again on a
  plugin it has already converted, for example after the Creation Kit dropped the flag.

  Refused, with nothing changed: a selection that leaves out some of the plugin's own records (a partial selection or a
  filter), an .esl file even without the ESL flag (the game always loads those as light), a plugin that is
  ESL-flagged (xEdit loads it as a light plugin, where a record above $FFF has no valid
  load-order FormID: remove the flag, save, restart xEdit, run again), and a plugin that another loaded plugin injects
  records into above $FFFF (they would land on other records in game). IDs of records injected at 0001-FFFF are not
  given to anything else.
  New worldspaces are fine: MediumMasters.dll loads their terrain, precombines and previs for medium plugins.

  Who gets a slot, in this order (see Rank):
    A. records already at 0x0001-0xFFFF that a save can know (rank 0-2) keep their IDs;
    B. everyone else wants its lower 4 digits, handled by rank, then FormID: 0 = things a save stores by ID (weapons,
       armor, books, placed refs, quests, NPCs, perks, globals...), 1 = object mods and static collections, 2 = loose
       mods, effects, lists, outfits, 3 = the rest (keywords, sounds, recipes, statics, naming rules, material swaps,
       messages...). Rank-3 records that are already in range compete here too;
    C. records that lost their slot take the lowest free ID from $800 up (then from 0001 up, if the plugin has a
       master and header version 1.0: xEdit takes lower IDs for the base game's otherwise).
  Nothing changes until the plan is complete. Records moving to a free ID go first, so every slot is empty when its new
  owner arrives. Every renumbering is written to Edit Scripts\MediumMasters - <plugin>.log: a header line with the date,
  plugin and counts, then one line per change. A later run that changes IDs is added to it, one that doesn't leaves it alone.

  Dead links (to records of the plugin that don't exist) stay dead: where another record now gets that ID, or where the ID is
  above FFFF, which the game would cut to four digits, they are set to an ID that no record has.

  Dialogue: voice files are named after the INFO's FormID, so a renumbered INFO would play silent. With
  BakeFilenameOverride on (the default), before any ID changes, every INFO that is new in the plugin gets a Filename
  Override (IOVR) of '00' + its current 6-digit ID, and so do its overrides in the other loaded plugins. Voice files
  then keep their names whatever the new IDs are. An INFO that already has an IOVR keeps it: it names the voice files
  in use, from the plugin's author or from an earlier run of this script.

  Then the plugin is read again: if any record of its own is still outside 0001-FFFF, or one is missing, it is not
  flagged.

  Header version 0.95 becomes 1.0, in the plugin and in the loaded plugins that have it as a master: one below 1.0 can't
  point to IDs below 0800, because xEdit takes those for the base game's. Any other version is left as it is.

  Last: Next Object ID is set to one above the highest object ID in use (MediumMasters
  loads a medium-flagged plugin as a full one when that value is above 010000, so a plugin flagged by accident can't
  lose records), and the medium flag is set.

  Check the log for: NPC_ (FaceGen meshes and FaceCustomization textures are named by FormID), CELL (precombined meshes
  and previs files are named by the cell's FormID, and the .cdx file has it inside: build them again for these cells),
  SCOL (Meshes\SCOL\<plugin>\CM<FormID>.NIF; static collections already in range keep their IDs), and anything a script
  or DLL config names by its ID. Renumbered forms are new forms to an existing save.

  FO4Edit does not show the medium flag: it names only the ESM, Optimized, Localized, ESL and Update header flags and
  hides the rest, so the script prints the raw flags value instead (0x400 set = medium). Editing the Record Flags row
  by hand afterwards (ticking ESM or ESL) drops the medium flag; run the script again after that.
}
unit MediumMastersSetMediumFlag;

const
	BakeFilenameOverride = True;    // every new INFO without an IOVR gets one of its current ID before renumbering
	LogName = 'MediumMasters - ';   // + the plugin's name + '.log'
	HeaderBytes = 32768;            // how much of a plugin that isn't loaded is read to see its masters
	MediumFlag = $400;

var
	Plugin: IInterface;
	PluginName: string;
	All, Reserved, KeepList, MoveList, Map, Changed, DeadLinks: TStringList;
	nKept, nSame, nMoved, nErr, nIOVR, nOwnIOVR, nSCOL, nCELL, nNPC, nPreCut, nPreCutLost, nDead, nDeadLeft: Integer;
	MinID, MaxUsed, DeadID: Cardinal;
	OwnTop: string;                 // the first two digits of the plugin's load-order FormIDs
	IsBroken, SkipPlugins: Boolean;

function Rank(sig: string): Integer;
begin
	if (sig = 'WEAP') or (sig = 'ARMO') or (sig = 'AMMO') or (sig = 'ALCH') or (sig = 'BOOK') or (sig = 'NOTE') or
	   (sig = 'KEYM') or (sig = 'REFR') or (sig = 'ACHR') or (sig = 'QUST') or (sig = 'NPC_') or (sig = 'PERK') or
	   (sig = 'GLOB') or (sig = 'CELL') or (sig = 'LCTN') then Result := 0
	else if (sig = 'OMOD') or (sig = 'SCOL') then Result := 1   // SCOL: its mesh file is named by its FormID
	else if (sig = 'MISC') or (sig = 'ENCH') or (sig = 'MGEF') or (sig = 'SPEL') or (sig = 'LVLI') or (sig = 'LVLN') or
	   (sig = 'FLST') or (sig = 'RACE') or (sig = 'OTFT') or (sig = 'FACT') then Result := 2
	else Result := 3;
end;

function Key4(id: Cardinal): string;
begin
	Result := IntToHex(id, 4);
end;

function IsReserved(id: Cardinal): Boolean;
begin
	Result := Reserved.IndexOf(Key4(id)) >= 0;
end;

procedure Reserve(id: Cardinal);
begin
	if not IsReserved(id) then Reserved.Add(Key4(id));
	if id > MaxUsed then MaxUsed := id;
end;

// The plugin's header version element, and its value as xEdit shows it ('' if it can't be read). Text, not a
// number: xEdit versions and locales differ in how they hand the float back (a decimal comma, or a string).
function HeaderVersionElement(f: IInterface): IInterface;
begin
	Result := ElementByPath(ElementByIndex(f, 0), 'HEDR\Version');
	if not Assigned(Result) then Result := ElementByPath(ElementByIndex(f, 0), 'HEDR - Header\Version');
end;

function HeaderVersionText(f: IInterface): string;
var
	el: IInterface;
begin
	Result := '';
	el := HeaderVersionElement(f);
	if Assigned(el) then Result := Trim(GetEditValue(el));
end;

function NextObjectIDElement(f: IInterface): IInterface;
begin
	Result := ElementByPath(ElementByIndex(f, 0), 'HEDR\Next Object ID');
	if not Assigned(Result) then Result := ElementByPath(ElementByIndex(f, 0), 'HEDR - Header\Next Object ID');
end;

function RecordFlags(f: IInterface): Cardinal;
begin
	Result := GetElementNativeValues(ElementByIndex(f, 0), 'Record Header\Record Flags');
end;

// A record that is new in this plugin: not an override, and not injected into a master's ID range
function IsOwnRecord(e: IInterface): Boolean;
begin
	Result := (Signature(e) <> 'TES4') and IsMaster(e) and not IsInjected(e);
end;

// The INFO's Filename Override, '' if it has none
function GetIOVR(e: IInterface): string;
var
	iovr: IInterface;
begin
	Result := '';
	iovr := ElementBySignature(e, 'IOVR');
	if Assigned(iovr) then Result := Trim(GetEditValue(iovr));
end;

// Sets the INFO's Filename Override, unless it has one already
procedure SetIOVR(e: IInterface; val: string);
var
	iovr: IInterface;
begin
	if GetIOVR(e) <> '' then begin Inc(nOwnIOVR); Exit; end;
	iovr := ElementBySignature(e, 'IOVR');
	if not Assigned(iovr) then
		iovr := Add(e, 'IOVR', True);
	if Assigned(iovr) then begin
		SetEditValue(iovr, val);
		Inc(nIOVR);
	end else
		AddMessage('Warning: could not add a Filename Override to ' + Name(e) + ', its voice files will need renaming');
end;

// Every new INFO in the plugin, and their overrides in the other loaded plugins. '00' + the INFO's current 6-digit ID,
// as eXoFilenameOverride does; an override without an IOVR gets what the INFO itself has.
procedure BakeIOVRs;
var
	i, j: Integer;
	r, ovr: IInterface;
	val: string;
begin
	for i := 0 to RecordCount(Plugin) - 1 do begin
		r := RecordByIndex(Plugin, i);
		if Signature(r) <> 'INFO' then Continue;
		if not IsOwnRecord(r) then Continue;                 // an override's FormID does not change
		SetIOVR(r, '00' + IntToHex(GetLoadOrderFormID(r) and $FFFFFF, 6));
		val := GetIOVR(r);
		if val = '' then Continue;
		for j := 0 to OverrideCount(r) - 1 do begin
			ovr := OverrideByIndex(r, j);
			if IsEditable(ovr) then SetIOVR(ovr, val)
			else if GetIOVR(ovr) = '' then AddMessage('Warning: ' + Name(ovr) + ' cannot be edited; its IOVR was not set');
		end;
	end;
end;

// The number of records that are new in the plugin, whether or not they were selected
function CountOwnRecords: Integer;
var
	i: Integer;
begin
	Result := 0;
	for i := 0 to RecordCount(Plugin) - 1 do
		if IsOwnRecord(RecordByIndex(Plugin, i)) then Result := Result + 1;
end;

// Records that other loaded plugins inject into this plugin's ID range: their IDs are taken too. Returns how many of them
// are above FFFF, where a medium plugin has no room for them. Also makes sure xEdit knows what references what: started
// with Shift held it doesn't, and references would then be left behind (BuildRef does nothing if that is up to date).
function CheckOtherPlugins: Integer;
var
	i, j: Integer;
	f, r: IInterface;
	id: Cardinal;
begin
	Result := 0;
	BuildRef(Plugin);
	for i := 0 to FileCount - 1 do begin
		f := FileByIndex(i);
		if Equals(f, Plugin) then Continue;
		if not HasMaster(f, PluginName) then Continue;
		BuildRef(f);
		for j := 0 to RecordCount(f) - 1 do begin
			r := RecordByIndex(f, j);
			if not IsInjected(r) then Continue;
			// the top byte of an ID as the file has it is the number of the master it belongs to. (Not compared with one of
			// Plugin's own records: it may have none)
			id := FixedFormID(r);
			if not Equals(MasterByIndex(f, id shr 24), Plugin) then Continue;       // injected into another master
			id := id and $FFFFFF;
			if (id >= 1) and (id <= $FFFF) then Reserve(id)
			else begin
				Result := Result + 1;
				if Result <= 20 then
					AddMessage('Error: ' + GetFileName(f) + ' injects ' + Name(r) + ' into ' + PluginName + ' at ' + IntToHex(id, 6));
			end;
		end;
	end;
end;

// Plugins in the Data folder that have this one as a master and aren't loaded: they would keep the old IDs. Their names,
// one on each line. Read from the start of the file: 'MAST', the size, the name, a zero, then 'DATA'
function NotLoaded: string;
var
	i: Integer;
	size: Int64;
	loaded: TStringList;
	found: TSearchRec;
	f: TFileStream;
	head: TStringStream;
begin
	Result := '';
	loaded := TStringList.Create;
	for i := 0 to FileCount - 1 do loaded.Add(LowerCase(GetFileName(FileByIndex(i))));
	if FindFirst(DataPath + '*.es?', 0, found) = 0 then begin
		repeat
			if loaded.IndexOf(LowerCase(found.Name)) < 0 then
			try
				f := TFileStream.Create(DataPath + found.Name, 64);       // open to read, others may write
				head := TStringStream.Create('');
				size := f.Size;
				if size > HeaderBytes then size := HeaderBytes;
				if size > 0 then head.CopyFrom(f, size);
				if Pos(LowerCase(PluginName) + #0 + 'data', LowerCase(head.DataString)) > 0 then
					Result := Result + found.Name + #13#10;
				head.Free; f.Free;
			except
				AddMessage('Warning: could not read ' + found.Name + ' to see if it depends on ' + PluginName);
			end;
		until FindNext(found) <> 0;
		FindClose(found);
	end;
	loaded.Free;
end;

// Links in e (a record or a part of one) to records of Plugin that don't exist. Adds their object IDs to `ids`; with fix
// on, changes those that must not stay (see MustChange) to DeadID instead. xEdit shows them as '[01ABCDEF] <Error: Could not
// be resolved>'
procedure WalkDeadLinks(e: IInterface; ids: TStringList; fix: Boolean);
var
	i: Integer;
	c: IInterface;
	s, id: string;
begin
	for i := 0 to ElementCount(e) - 1 do begin
		c := ElementByIndex(e, i);
		if not CanContainFormIDs(c) then Continue;
		if ElementCount(c) > 0 then begin
			WalkDeadLinks(c, ids, fix);
			Continue;
		end;
		if Assigned(LinksTo(c)) then Continue;
		s := GetEditValue(c);
		if Pos('Could not be resolved', s) = 0 then Continue;
		if Copy(s, 1, 3) <> '[' + OwnTop then Continue;
		id := Copy(s, 4, 6);
		if not fix then ids.Add(id)
		else if ids.IndexOf(id) >= 0 then begin
			SetNativeValue(c, (GetNativeValue(c) and $FF000000) or DeadID);
			if Copy(GetEditValue(c), 4, 6) <> IntToHex(DeadID, 6) then begin
				AddMessage('Error: could not change the dead link to ' + id + ' in ' + Name(e));
				IsBroken := True; Inc(nErr);
			end else Inc(nDead);
		end;
	end;
end;

// Every record with such links, in the plugin and those that depend on it. DeadLinks gets the record and its IDs
procedure FindDeadLinks;
var
	i, j: Integer;
	f, e: IInterface;
	ids: TStringList;
begin
	for i := 0 to FileCount - 1 do begin
		f := FileByIndex(i);
		if not Equals(f, Plugin) then
			if not HasMaster(f, PluginName) then Continue;
		AddMessage('Info: looking for dead links in ' + GetFileName(f) + '...');
		for j := 0 to RecordCount(f) - 1 do begin
			e := RecordByIndex(f, j);
			if Signature(e) = 'TES4' then Continue;
			ids := TStringList.Create;
			WalkDeadLinks(e, ids, False);
			if ids.Count > 0 then DeadLinks.AddObject(ids.CommaText, TObject(e));
			ids.Free;
		end;
	end;
end;

// After the plan, before any ID changes: the dead links that would come to life. That is any ID a record gets now, and any
// above FFFF. But if the plugin has nothing above FFFF itself, it was converted before, and such a link is one of a plugin
// that wasn't loaded then: MediumMasters.dll cuts it to four digits, which often is the right record, so it stays
procedure FixDeadLinks(converted: Boolean);
var
	i, j: Integer;
	id: Cardinal;
	e: IInterface;
	ids, bad: TStringList;
begin
	for i := 0 to DeadLinks.Count - 1 do begin
		e := ObjectToElement(DeadLinks.Objects[i]);
		ids := TStringList.Create; bad := TStringList.Create;
		ids.CommaText := DeadLinks[i];
		for j := 0 to ids.Count - 1 do begin
			id := StrToInt('$' + ids[j]);
			if id > $FFFF then begin
				if converted then begin
					Inc(nDeadLeft);
					if nDeadLeft <= 20 then AddMessage('Warning: ' + Name(e) + ' in ' + GetFileName(GetFile(e)) + ' points to ' + ids[j] +
						', which does not exist');
				end else bad.Add(ids[j]);
			end else if IsReserved(id) then bad.Add(ids[j]);
		end;
		if bad.Count > 0 then begin
			if DeadID = 0 then begin
				DeadID := $FFFF;
				while (DeadID > 1) and IsReserved(DeadID) do DeadID := DeadID - 1;
				if DeadID < MinID then DeadID := 0
				else Reserved.Add(Key4(DeadID));                 // not Reserve: Next Object ID needn't be above it
			end;
			if DeadID = 0 then begin
				AddMessage('Error: no free FormID left for the dead links');
				IsBroken := True; Inc(nErr); Exit;
			end;
			if not IsEditable(e) then begin
				AddMessage('Error: ' + Name(e) + ' in ' + GetFileName(GetFile(e)) + ' has a dead link and can not be edited');
				IsBroken := True; Inc(nErr);
			end else WalkDeadLinks(e, bad, True);
		end;
		ids.Free; bad.Free;
	end;
end;

// Only 0.95 is raised to 1.0, any other header version stays. (Some systems show a comma)
function IsVersion095(f: IInterface): Boolean;
begin
	Result := Copy(StringReplace(HeaderVersionText(f), ',', '.', [rfReplaceAll]), 1, 6) = '0.9500';
end;

// Header version 1.0 instead of 0.95 for the plugins that have this one as a master. Below 1.0 they can't point to IDs below
// 0800: xEdit reads those as the base game's
procedure RaiseHeaderVersions;
var
	i: Integer;
	f: IInterface;
begin
	for i := 0 to FileCount - 1 do begin
		f := FileByIndex(i);
		if Equals(f, Plugin) or not HasMaster(f, PluginName) then Continue;
		if Copy(HeaderVersionText(f), 1, 1) <> '0' then Continue;
		if IsVersion095(f) and IsEditable(f) then SetNativeValue(HeaderVersionElement(f), 1.0);
		if Copy(HeaderVersionText(f), 1, 1) = '0' then
			AddMessage('Warning: the header version of ' + GetFileName(f) + ' is still ' + HeaderVersionText(f) + '. Below 1.0, FO4Edit' +
				' does not see any links it has to records of ' + PluginName + ' below 0800')
		else
			AddMessage('Info: header version of ' + GetFileName(f) + ' set to 1.0. Save it too');
	end;
end;

// Reads the plugin's own FormIDs again: raises MaxUsed to the highest, returns how many are not 0001-FFFF
function CountOutOfRange: Integer;
var
	i: Integer;
	r: IInterface;
	id: Cardinal;
begin
	Result := 0;
	for i := 0 to RecordCount(Plugin) - 1 do begin
		r := RecordByIndex(Plugin, i);
		if not IsOwnRecord(r) then Continue;
		id := FormID(r) and $FFFFFF;
		if (id < 1) or (id > $FFFF) then begin
			Result := Result + 1;
			if Result <= 20 then AddMessage('Error: ' + Name(r) + ' still has object ID ' + IntToHex(id, 6));
		end else if id > MaxUsed then MaxUsed := id;
	end;
end;

function Initialize: Integer;
begin
	All := TStringList.Create;
	Reserved := TStringList.Create; Reserved.Sorted := True;
	KeepList := TStringList.Create;
	MoveList := TStringList.Create;
	Map := TStringList.Create;
	Changed := TStringList.Create;
	DeadLinks := TStringList.Create;
	IsBroken := False; SkipPlugins := False;
	MinID := 1;
	MaxUsed := 0; DeadID := 0; OwnTop := ''; nDead := 0; nDeadLeft := 0;
	nKept := 0; nSame := 0; nMoved := 0; nErr := 0; nIOVR := 0; nOwnIOVR := 0; nSCOL := 0; nCELL := 0; nNPC := 0; nPreCut := 0; nPreCutLost := 0;
	Result := 0;
end;

function Process(e: IInterface): Integer;
var
	pFile: IInterface;
begin
	Result := 0;
	pFile := GetFile(e);
	if not Assigned(Plugin) then begin
		Plugin := pFile;
		PluginName := GetFileName(Plugin);
		if LowerCase(Copy(PluginName, Length(PluginName) - 3, 4)) = '.esl' then begin
			AddMessage('Error: ' + PluginName + ' is an .esl file, nothing changed. The game always loads .esl files as light plugins,' +
				' whatever their flags say, so it can not be medium.');
			Plugin := nil; Result := 1; Exit;
		end;
		if GetIsESL(Plugin) then begin
			AddMessage('Warning: Plugin ' + PluginName + ' is flagged ESL. To make it medium, remove the ESL flag, save,' +
				' restart xEdit and run this again.');
			Plugin := nil; Result := 1; Exit;
		end;
		if HeaderVersionText(Plugin) = '' then begin
			AddMessage('Error: could not read the header version of ' + PluginName + ', nothing changed. Check File Header > HEDR > Version.');
			Plugin := nil; Result := 1; Exit;
		end;
		// A plugin with no masters can't use IDs below $800 in xEdit
		if MasterCount(Plugin) = 0 then MinID := $800;
		// Nor can one whose header version is below 1.0: xEdit reads such an ID as one of the base game's
		if Copy(HeaderVersionText(Plugin), 1, 1) = '0' then MinID := $800;
	end else if not Equals(pFile, Plugin) then begin
		if not SkipPlugins then
			AddMessage('Warning: Only one plugin at a time. Only ' + PluginName + ' is processed');
		SkipPlugins := True;
		Exit;
	end;
	if not IsOwnRecord(e) then Exit;                      // overrides and injected records keep their FormIDs
	All.AddObject(IntToStr(Rank(Signature(e))) + IntToHex(FormID(e) and $FFFFFF, 6), TObject(e));
end;

function ChangeID(e: IInterface; id: Cardinal; how: string): Boolean;
var
	OldID, NewID: Cardinal;
	j: Integer;
	r, ovr, holder: IInterface;
	list: TList;
begin
	Result := False;
	OldID := GetLoadOrderFormID(e);
	NewID := (OldID and $FF000000) or id;
	// True: records injected by other plugins count too
	holder := RecordByFormID(Plugin, (FixedFormID(e) and $FF000000) or id, True);
	if Assigned(holder) then begin
		AddMessage('Error: ' + IntToHex(id, 4) + ' is still taken by ' + Name(holder) + ', so ' + Name(e) + ' was not changed');
		IsBroken := True; Inc(nErr); Exit;
	end;
	Result := True;
	// overrides in other loaded plugins first
	list := TList.Create;
	for j := 0 to OverrideCount(e) - 1 do list.Add(OverrideByIndex(e, j));
	for j := 0 to list.Count - 1 do begin
		ovr := ObjectToElement(list[j]);
		SetLoadOrderFormID(ovr, NewID);
		if (GetLoadOrderFormID(ovr) and $FFFFFF) <> id then begin
			AddMessage('Error: could not change the FormID of the override ' + Name(ovr) + ' in ' + GetFileName(GetFile(ovr)));
			Result := False;
		end;
	end;
	list.Free;
	// references (stop if one can't be changed, instead of looping forever)
	while ReferencedByCount(e) > 0 do begin
		r := ReferencedByIndex(e, 0);
		if not CompareExchangeFormID(r, OldID, NewID) then begin
			AddMessage('Error: could not update the reference to ' + IntToHex(OldID, 8) + ' in ' + Name(r));
			Result := False;
			Break;
		end;
	end;
	SetLoadOrderFormID(e, NewID);
	if (GetLoadOrderFormID(e) and $FFFFFF) <> id then begin
		AddMessage('Error: could not change the FormID of ' + Name(e));
		Result := False;
	end;
	if Signature(e) = 'SCOL' then Inc(nSCOL);
	if Signature(e) = 'CELL' then Inc(nCELL);
	if Signature(e) = 'NPC_' then Inc(nNPC);
	Changed.Add(IntToHex(OldID and $FFFFFF, 6) + '=' + IntToHex(id, 6));
	Map.Add(IntToHex(OldID and $FFFFFF, 6) + ' -> ' + IntToHex(id, 6) + '  ' + how + '  ' + Signature(e) + '  ' + EditorID(e));
	if not Result then begin
		AddMessage('Error: ' + Signature(e) + ' ' + IntToHex(OldID, 8) + ' only partially converted to ' + IntToHex(NewID, 8));
		IsBroken := True; Inc(nErr);
	end;
end;

// The top byte that Plugin's own records have in the file f, -1 if f doesn't have it as a master
function PluginByteIn(f: IInterface): Integer;
var
	i: Integer;
begin
	Result := -1;
	if SameText(GetFileName(f), PluginName) then begin
		Result := MasterCount(f);
		Exit;
	end;
	for i := 0 to MasterCount(f) - 1 do
		if SameText(GetFileName(MasterByIndex(f, i)), PluginName) then begin
			Result := i;
			Exit;
		end;
end;

// A navmesh's MNAM lists the placed objects that cut it: FormID (4 bytes), a count (2), then 2 bytes for each triangle.
// With xEdit's option Simple Records on (the default) it is plain bytes, so xEdit doesn't know these references, and
// CompareExchangeFormID leaves them alone. They are changed in the bytes here. (With the option off MNAM has elements,
// and they have been updated with all other references.)
procedure FixPreCutMap(e: IInterface; own: Integer);
var
	el: IInterface;
	s, bytes, id, new4: string;
	p, n, count: Integer;
	dirty: Boolean;
begin
	el := ElementBySignature(e, 'MNAM');
	if not Assigned(el) then Exit;
	if ElementCount(el) > 0 then Exit;
	s := Trim(GetEditValue(el));                          // 'CC 00 00 06 02 00 ...'
	n := (Length(s) + 1) div 3;
	p := 0; dirty := False; bytes := s;
	while p + 6 <= n do begin
		if StrToInt('$' + Copy(s, p * 3 + 10, 2)) = own then begin
			id := Copy(s, p * 3 + 7, 2) + Copy(s, p * 3 + 4, 2) + Copy(s, p * 3 + 1, 2);
			new4 := Changed.Values[id];
			if new4 <> '' then begin
				bytes := Copy(bytes, 1, p * 3) + Copy(new4, 5, 2) + ' ' + Copy(new4, 3, 2) + ' ' + Copy(new4, 1, 2) +
					Copy(bytes, p * 3 + 9, Length(bytes));
				dirty := True;
				Inc(nPreCut);
			end else if StrToInt('$' + id) > $FFFF then
				Inc(nPreCutLost);
		end;
		count := StrToInt('$' + Copy(s, p * 3 + 16, 2) + Copy(s, p * 3 + 13, 2));
		p := p + 6 + 2 * count;
	end;
	if p <> n then begin
		AddMessage('Error: could not read the list of objects that cut ' + Name(e) + ' (MNAM)');
		IsBroken := True; Inc(nErr); Exit;
	end;
	if not dirty then Exit;
	SetEditValue(el, bytes);
	if Trim(GetEditValue(el)) <> bytes then begin
		AddMessage('Error: could not update the list of objects that cut ' + Name(e) + ' (MNAM)');
		IsBroken := True; Inc(nErr);
	end;
end;

procedure FixPreCutMaps;
var
	i, j, own: Integer;
	f, e: IInterface;
begin
	for i := 0 to FileCount - 1 do begin
		f := FileByIndex(i);
		own := PluginByteIn(f);
		if own < 0 then Continue;
		for j := 0 to RecordCount(f) - 1 do begin
			e := RecordByIndex(f, j);
			if Signature(e) = 'NAVM' then FixPreCutMap(e, own);
		end;
	end;
end;

function Finalize: Integer;
var
	i: Integer;
	e, el: IInterface;
	fid, slot, cursor, cursorLow, flags: Cardinal;
	nOwn, nBad: Integer;
	missing: string;
	old: TStringList;
	converted: Boolean;
begin
	Result := 0;
	if not Assigned(Plugin) then Exit;
	// Records that were not selected would keep IDs above FFFF, or hold an ID this script gives to another record
	nOwn := CountOwnRecords;
	if All.Count <> nOwn then begin
		AddMessage('Error: ' + PluginName + ' has ' + IntToStr(nOwn) + ' records of its own but the selection has ' +
			IntToStr(All.Count) + ', nothing changed. Remove any filter, select the plugin itself and run this again.');
		All.Free; Reserved.Free; KeepList.Free; MoveList.Free; Map.Free; Changed.Free; DeadLinks.Free;
		Exit;
	end;
	nBad := CheckOtherPlugins;
	if nBad > 0 then begin
		AddMessage('Error: ' + IntToStr(nBad) + ' records of other plugins sit in the ID range of ' + PluginName + ' above FFFF, where a medium' +
			' plugin has no room, nothing changed. Give them IDs of 0001-FFFF first (Change FormID), or leave this plugin as it is.');
		All.Free; Reserved.Free; KeepList.Free; MoveList.Free; Map.Free; Changed.Free; DeadLinks.Free;
		Exit;
	end;
	missing := NotLoaded;
	if missing <> '' then begin
		AddMessage('Warning: these plugins in the Data folder have ' + PluginName + ' as a master and are not loaded:' + #13#10 + Trim(missing));
		if MessageDlg('These plugins use ' + PluginName + ' and are not loaded:' + #13#10 + #13#10 + Copy(missing, 1, 1500) + #13#10 +
			'They would keep the old FormIDs, which breaks them and can crash the game.' + #13#10 + #13#10 +
			'Stop now, so that you can load them too? (No: convert without them. Only if you do not use them.)', mtWarning, [mbYes, mbNo], 0) <> mrNo then begin
			AddMessage('Info: nothing changed. Restart xEdit with those plugins loaded too, and run this again.');
			All.Free; Reserved.Free; KeepList.Free; MoveList.Free; Map.Free; Changed.Free; DeadLinks.Free;
			Exit;
		end;
	end;
	RaiseHeaderVersions;    // first: xEdit doesn't see links to IDs below 0800 in a plugin with an old header, so it can't update them
	converted := True;
	for i := 0 to All.Count - 1 do begin
		e := ObjectToElement(All.Objects[i]);
		if OwnTop = '' then OwnTop := Copy(IntToHex(GetLoadOrderFormID(e), 8), 1, 2);
		if (FormID(e) and $FFFFFF) > $FFFF then converted := False;
	end;
	if OwnTop <> '' then FindDeadLinks;
	All.Sort;   // rank, then FormID

	// A. in-range records a save can know keep their IDs
	for i := 0 to All.Count - 1 do begin
		e := ObjectToElement(All.Objects[i]);
		fid := FormID(e) and $FFFFFF;
		if (fid >= 1) and (fid <= $FFFF) and (Rank(Signature(e)) < 3) then begin
			Reserve(fid);
			Inc(nSame);
		end;
	end;
	// B. everyone else wants its lower 4 digits
	for i := 0 to All.Count - 1 do begin
		e := ObjectToElement(All.Objects[i]);
		fid := FormID(e) and $FFFFFF;
		if (fid >= 1) and (fid <= $FFFF) and (Rank(Signature(e)) < 3) then Continue;
		slot := fid and $FFFF;
		if (slot >= MinID) and not IsReserved(slot) then begin
			Reserve(slot);
			KeepList.AddObject(Key4(slot), All.Objects[i]);
		end else
			MoveList.AddObject('', All.Objects[i]);
	end;
	// C. the rest take free IDs, $800 up first, then MinID up
	cursor := $800; cursorLow := MinID;
	for i := 0 to MoveList.Count - 1 do begin
		while (cursor <= $FFFF) and IsReserved(cursor) do Inc(cursor);
		if cursor <= $FFFF then begin slot := cursor; Inc(cursor); end
		else begin
			while (cursorLow < $800) and IsReserved(cursorLow) do Inc(cursorLow);
			if cursorLow >= $800 then begin
				AddMessage('Error: no free FormIDs left, the plugin has too many records for a medium master (65,535,' +
					' or 63,488 if it has no master or its header version is below 1.0: set File Header > HEDR > Version to 1.0,' +
					' save, restart xEdit and run this again)');
				IsBroken := True; Inc(nErr); Break;
			end;
			slot := cursorLow; Inc(cursorLow);
		end;
		Reserve(slot);
		MoveList[i] := Key4(slot);
	end;

	if not IsBroken then FixDeadLinks(converted);
	if not IsBroken then begin
		// dialogue: every INFO keeps its current voice file names, before any ID changes
		if BakeFilenameOverride then BakeIOVRs;
		// apply: moves to free IDs first (this empties the slots the keepers want), then the keepers
		for i := 0 to MoveList.Count - 1 do begin
			e := ObjectToElement(MoveList.Objects[i]);
			slot := StrToInt('$' + MoveList[i]);
			AddMessage('Moved: ' + Signature(e) + ' ' + EditorID(e) + ' ' + IntToHex(FormID(e) and $FFFFFF, 6) + ' -> ' + IntToHex(slot, 4));
			if ChangeID(e, slot, 'moved') then Inc(nMoved);
		end;
		for i := 0 to KeepList.Count - 1 do begin
			e := ObjectToElement(KeepList.Objects[i]);
			slot := StrToInt('$' + KeepList[i]);
			if (FormID(e) and $FFFFFF) = slot then Inc(nSame)
			else if ChangeID(e, slot, 'kept digits') then Inc(nKept);
		end;
		FixPreCutMaps;
		// check the result in the plugin itself, not only the calls that made it
		nBad := CountOutOfRange;
		if nBad > 0 then begin
			AddMessage('Error: ' + IntToStr(nBad) + ' records still have object IDs outside 0001-FFFF');
			IsBroken := True; nErr := nErr + nBad;
		end;
		if CountOwnRecords <> nOwn then begin
			AddMessage('Error: the plugin had ' + IntToStr(nOwn) + ' records of its own and now has ' + IntToStr(CountOwnRecords));
			IsBroken := True; Inc(nErr);
		end;
	end;

	Map.Insert(0, '; ' + DateTimeToStr(Now) + '  ' + PluginName + ': ' + IntToStr(nKept) + ' kept their lower 4 digits, ' +
		IntToStr(nSame) + ' already in range, ' + IntToStr(nMoved) + ' moved, ' + IntToStr(nIOVR) + ' filename overrides set, ' +
		IntToStr(nOwnIOVR) + ' left as they were, ' +
		IntToStr(nErr) + ' errors');
	if (nKept + nMoved + nErr > 0) or not FileExists(ProgramPath + 'Edit Scripts\' + LogName + PluginName + '.log') then
	try
		// earlier runs stay in it: their lists still say what became of the original IDs
		if FileExists(ProgramPath + 'Edit Scripts\' + LogName + PluginName + '.log') then begin
			old := TStringList.Create;
			old.LoadFromFile(ProgramPath + 'Edit Scripts\' + LogName + PluginName + '.log');
			old.Add(''); old.AddStrings(Map);
			old.SaveToFile(ProgramPath + 'Edit Scripts\' + LogName + PluginName + '.log');
			old.Free;
		end else Map.SaveToFile(ProgramPath + 'Edit Scripts\' + LogName + PluginName + '.log');
		AddMessage('Info: every renumbering is listed in Edit Scripts\' + LogName + PluginName + '.log');
	except
		AddMessage('Warning: could not write Edit Scripts\' + LogName + PluginName + '.log, the changes follow here instead:');
		AddMessage(Map.Text);
	end;
	AddMessage('Info: ' + IntToStr(nKept) + ' kept their lower 4 digits, ' + IntToStr(nSame) + ' already in range, ' +
		IntToStr(nMoved) + ' moved to a free ID, ' + IntToStr(nIOVR) + ' filename overrides set, ' + IntToStr(nOwnIOVR) +
		' left as they were, ' + IntToStr(nErr) +
		' errors');
	if nDead > 0 then
		AddMessage('Info: ' + IntToStr(nDead) + ' links to records that do not exist now point to the unused ID ' + IntToHex(DeadID, 4) +
			', so that they do not find another record');
	if nDeadLeft > 0 then
		AddMessage('Warning: ' + IntToStr(nDeadLeft) + ' links point to records of ' + PluginName + ' above FFFF that do not exist. If a plugin' +
			' with such links was not loaded when ' + PluginName + ' was converted, convert the original again with it loaded.');
	if nPreCut > 0 then
		AddMessage('Info: ' + IntToStr(nPreCut) + ' links from navmeshes to the objects that cut them (MNAM) updated');
	if nPreCutLost > 0 then
		AddMessage('Warning: ' + IntToStr(nPreCutLost) + ' links from navmeshes to the objects that cut them (MNAM) point to records' +
			' above FFFF that do not exist. An earlier version of this script left them behind if this plugin was converted with' +
			' it: convert it again from the original file to put them right.');
	if nSCOL > 0 then
		AddMessage('Warning: ' + IntToStr(nSCOL) + ' static collections (SCOL) got a new FormID. Their meshes are named by it' +
			' (Meshes\SCOL\' + PluginName + '\CM<FormID>.NIF): rename them as listed in the log.');
	if nCELL > 0 then
		AddMessage('Warning: ' + IntToStr(nCELL) + ' cells (CELL) got a new FormID. If the plugin comes with precombines or previs,' +
			' the game no longer finds them for these cells: build them again (the files are named by the cell''s FormID, and' +
			' the .cdx file has it inside). The log lists the cells.');
	if nNPC > 0 then
		AddMessage('Warning: ' + IntToStr(nNPC) + ' NPCs (NPC_) got a new FormID. Their face files, if they have any, are named by it' +
			' (Meshes\Actors\Character\FaceGenData\FaceGeom\' + PluginName + '\00<FormID>.nif and' +
			' Textures\Actors\Character\FaceCustomization\' + PluginName + '\00<FormID>_*.dds): rename them as listed in the log, or export them again in the Creation Kit.');

	if IsBroken then
		AddMessage('Error: not everything was converted, so the plugin is not ready to be medium. Close xEdit without saving.')
	else begin
		if IsVersion095(Plugin) then SetNativeValue(HeaderVersionElement(Plugin), 1.0);
		// Next Object ID: one above the highest object ID in use
		if MaxUsed < $7FF then MaxUsed := $7FF;
		el := NextObjectIDElement(Plugin);
		if Assigned(el) then SetNativeValue(el, MaxUsed + 1)
		else AddMessage('Warning: could not find HEDR > Next Object ID; set it to ' + IntToHex(MaxUsed + 1, 6) + ' by hand');
		// medium flag
		flags := RecordFlags(Plugin);
		if (flags and MediumFlag) = 0 then
			SetElementNativeValues(ElementByIndex(Plugin, 0), 'Record Header\Record Flags', flags or MediumFlag);
		flags := RecordFlags(Plugin);
		if (flags and MediumFlag) = 0 then
			AddMessage('Error: the medium flag did not stick (record flags ' + IntToHex(flags, 8) + '). Close xEdit without saving.')
		else
			AddMessage('Success: ' + PluginName + ' is a medium master: record flags ' + IntToHex(flags, 8) +
				' (0x400 is the medium flag; FO4Edit does not display it), header version ' + HeaderVersionText(Plugin) +
				', Next Object ID ' + IntToHex(MaxUsed + 1, 6) + '. Save it and every other plugin that changed.');
	end;
	All.Free; Reserved.Free; KeepList.Free; MoveList.Free; Map.Free; Changed.Free; DeadLinks.Free;
end;

end.
