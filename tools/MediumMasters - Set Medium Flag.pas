{
  Convert a plugin to a medium master (for the MediumMasters F4SE plugin, Fallout 4 OG), keeping the lower 4 hex digits
  of each FormID where possible. Adapted from Exo-ESLifier v3 (priority version, by PJM and eXo), with the IOVR baking
  of eXoFilenameOverride.

  A medium master shares load-order slot FD with up to 255 others; its records get FormIDs FDxxyyyy, so each record's
  object ID must be 0001-FFFF (65,535 records). The medium flag is TES4 record flag 0x400 (Starfield's).

  Run it on the WHOLE plugin (select the plugin itself), with every plugin that has it as a master loaded too: their
  overrides and references are updated along with it. Then save all changed plugins. It is safe to run again on a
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
    C. records that lost their slot take the lowest free ID from $800 up (then from 0001 up).
  B and C use IDs below $800 only if the plugin has a master, and it and every loaded plugin that needs it have header
  version 1.0: xEdit takes such IDs for the base game's otherwise.
  An ID that a link still names although its record is missing is not given to another record (see KeepDeadLinks).
  Nothing changes until the plan is complete. Records moving to a free ID go first, so every slot is empty when its new
  owner arrives. Every renumbering is added to Edit Scripts\MediumMasters - <plugin>.log: a header line with the date,
  plugin and counts, then one line per change. The newest run is at the end.

  Dialogue: voice files are named after the INFO's FormID, so a renumbered INFO would play silent. With
  BakeFilenameOverride on (the default), before any ID changes, every INFO that is new in the plugin gets a Filename
  Override (IOVR) of '00' + its current 6-digit ID, and so do its overrides in the other loaded plugins. Voice files
  then keep their names whatever the new IDs are. An INFO that already has an IOVR keeps it: it names the voice files
  in use, from the plugin's author or from an earlier run of this script.

  Then the plugin is read again: if any record of its own is still outside 0001-FFFF, or one is missing, it is not
  flagged.

  Last: the header version is set to 1.0, Next Object ID to one above the highest object ID in use (MediumMasters
  loads a medium-flagged plugin as a full one when that value is above 010000, so a plugin flagged by accident can't
  lose records), and the medium flag is set.

  Check the log for: NPC_ (FaceGen files are named by FormID), CELL (precombined meshes and previs files are named by the
  cell's FormID, and the .cdx file has it inside: build them again for these cells), SCOL (Meshes\SCOL\<plugin>\CM<FormID>.NIF; static collections already in range keep their IDs), and
  anything a script or DLL config names by its ID. Renumbered forms are new forms to an existing save.

  FO4Edit does not show the medium flag: it names only the ESM, Optimized, Localized, ESL and Update header flags and
  hides the rest, so the script prints the raw flags value instead (0x400 set = medium). Editing the Record Flags row
  by hand afterwards (ticking ESM or ESL) drops the medium flag; run the script again after that.
}
unit MediumMastersSetMediumFlag;

const
	BakeFilenameOverride = True;    // every new INFO without an IOVR gets one of its current ID before renumbering
	KeepDeadLinks = True;           // look for links to missing records first; takes about a minute per 50,000 records
	MediumFlag = $400;

var
	Plugin: IInterface;
	PluginName, Dependents: string;
	All, Reserved, KeepList, MoveList, Map, Changed: TStringList;
	nKept, nSame, nMoved, nErr, nIOVR, nOwnIOVR, nSCOL, nCELL, nNPC, nPreCut, nPreCutLost: Integer;
	MinID, MinOwnID, MaxUsed: Cardinal;    // MinOwnID: for records that have the ID already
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

// Reserves the IDs of this plugin that links in e, a part of the record r, name although no such record exists. Another
// record that got one of them would become the link's target. Top: the plugin's load order byte, 2 hex digits
procedure ReserveDeadLinks(r, e: IInterface; Top: string);
var
	i: Integer;
	el: IInterface;
	s: string;
	id: Cardinal;
begin
	for i := 0 to ElementCount(e) - 1 do begin
		el := ElementByIndex(e, i);
		if ElementCount(el) > 0 then begin ReserveDeadLinks(r, el, Top); Continue; end;
		s := GetEditValue(el);                             // '[01000900] <Error: Could not be resolved>'
		if Pos('] <Error: Could not be resolved', s) <> 10 then Continue;
		if Copy(s, 2, 2) <> Top then Continue;
		id := StrToInt('$' + Copy(s, 4, 6));
		id := id and $FFFF;                                // the game uses only these digits of a medium plugin's ID
		if id = 0 then Continue;
		if IsReserved(id) then Continue;
		Reserve(id);
		AddMessage('Info: ' + Name(r) + ' has a link to ' + Copy(s, 4, 6) + ', which does not exist. No record gets the ID ' + IntToHex(id, 4));
	end;
end;

procedure ReserveDeadLinksIn(f: IInterface; Top: string);
var
	i: Integer;
	r: IInterface;
begin
	AddMessage('Info: looking for links to missing records in ' + GetFileName(f));
	for i := 0 to RecordCount(f) - 1 do begin
		r := RecordByIndex(f, i);
		if Signature(r) <> 'TES4' then ReserveDeadLinks(r, r, Top);   // the header's lists are the Creation Kit's own
	end;
end;

// Records that other loaded plugins inject into this plugin's ID range: their IDs are taken too. Returns how many of them
// are above FFFF, where a medium plugin has no room for them. Also notes the plugins that need this one,
// and makes sure xEdit knows what references what: started with Shift held it doesn't, and references would then be left
// behind (BuildRef does nothing if that is up to date).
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
		if Dependents <> '' then Dependents := Dependents + ', ';
		Dependents := Dependents + GetFileName(f);
		// xEdit reads a link to an ID below $800 in such a plugin as one to the base game
		if Copy(HeaderVersionText(f), 1, 1) = '0' then MinID := $800;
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
	IsBroken := False; SkipPlugins := False;
	Dependents := '';
	MinID := 1;
	MaxUsed := 0;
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
	f: IInterface;
	Top, LogName: string;
	Log: TStringList;
	fid, slot, cursor, cursorLow, flags: Cardinal;
	nOwn, nBad: Integer;
begin
	Result := 0;
	if not Assigned(Plugin) then Exit;
	// Records that were not selected would keep IDs above FFFF, or hold an ID this script gives to another record
	nOwn := CountOwnRecords;
	if All.Count <> nOwn then begin
		AddMessage('Error: ' + PluginName + ' has ' + IntToStr(nOwn) + ' records of its own but the selection has ' +
			IntToStr(All.Count) + ', nothing changed. Remove any filter, select the plugin itself and run this again.');
		All.Free; Reserved.Free; KeepList.Free; MoveList.Free; Map.Free; Changed.Free;
		Exit;
	end;
	MinOwnID := MinID;
	nBad := CheckOtherPlugins;
	if nBad > 0 then begin
		AddMessage('Error: ' + IntToStr(nBad) + ' records of other plugins sit in the ID range of ' + PluginName + ' above FFFF, where a medium' +
			' plugin has no room, nothing changed. Give them IDs of 0001-FFFF first (Change FormID), or leave this plugin as it is.');
		All.Free; Reserved.Free; KeepList.Free; MoveList.Free; Map.Free; Changed.Free;
		Exit;
	end;
	All.Sort;   // rank, then FormID
	if KeepDeadLinks and (All.Count > 0) then begin
		Top := IntToHex(GetLoadOrderFormID(ObjectToElement(All.Objects[0])) shr 24, 2);
		ReserveDeadLinksIn(Plugin, Top);
		for i := 0 to FileCount - 1 do begin
			f := FileByIndex(i);
			if Equals(f, Plugin) then Continue;
			if HasMaster(f, PluginName) then ReserveDeadLinksIn(f, Top);
		end;
	end;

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
		// (a record stays below $800 if only another plugin's header is old: xEdit doesn't see that plugin's links to it, so they
		// would be left behind)
		if ((slot >= MinID) or ((fid = slot) and (slot >= MinOwnID))) and not IsReserved(slot) then begin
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
					' or 63,488 if it has no master or if the header version of it or of a loaded plugin that needs it is below 1.0:' +
					' set File Header > HEDR > Version to 1.0, save, restart xEdit and run this again)');
				IsBroken := True; Inc(nErr); Break;
			end;
			slot := cursorLow; Inc(cursorLow);
		end;
		Reserve(slot);
		MoveList[i] := Key4(slot);
	end;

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
	if not IsBroken and (Map.Count > 1) then Map.Insert(1, '; (does not count if xEdit was closed without saving after this)');
	if IsBroken then Map.Insert(1, '; NOT CONVERTED: close xEdit without saving. These changes do not count');
	// added to the lists of earlier runs, which are the only record of the IDs before them
	LogName := 'MediumMasters - ' + PluginName + '.log';
	Log := TStringList.Create;
	try
		if FileExists(ProgramPath + 'Edit Scripts\' + LogName) then Log.LoadFromFile(ProgramPath + 'Edit Scripts\' + LogName);
		Log.AddStrings(Map);
		Log.SaveToFile(ProgramPath + 'Edit Scripts\' + LogName);
		AddMessage('Info: every renumbering is listed in Edit Scripts\' + LogName + ', the newest at the end');
	except
		AddMessage('Warning: could not write Edit Scripts\' + LogName + ', the changes follow here instead:');
		AddMessage(Map.Text);
	end;
	Log.Free;
	AddMessage('Info: ' + IntToStr(nKept) + ' kept their lower 4 digits, ' + IntToStr(nSame) + ' already in range, ' +
		IntToStr(nMoved) + ' moved to a free ID, ' + IntToStr(nIOVR) + ' filename overrides set, ' + IntToStr(nOwnIOVR) +
		' left as they were, ' + IntToStr(nErr) +
		' errors');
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
		AddMessage('Warning: ' + IntToStr(nNPC) + ' NPCs (NPC_) got a new FormID. Their FaceGen files, if they have any, are named by it' +
			' (meshes in FaceGenData\FaceGeom\' + PluginName + '\ and textures in FaceCustomization\' + PluginName + '\): rename both' +
			' as listed in the log, or export them again in the Creation Kit.');

	if IsBroken then
		AddMessage('Error: not everything was converted, so the plugin is not ready to be medium. Close xEdit without saving.')
	else begin
		// header version 1.0
		el := HeaderVersionElement(Plugin);
		SetNativeValue(el, 1.0);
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
				', Next Object ID ' + IntToHex(MaxUsed + 1, 6) + '. Save it and the plugins whose references changed.');
		if nKept + nMoved > 0 then begin
			if Dependents = '' then Dependents := 'none';
			AddMessage('Warning: of the plugins that need ' + PluginName + ', only those loaded now were updated: ' + Dependents + '.' +
				' Any other still uses the old FormIDs, which can crash the game. If one is missing here, close xEdit without saving,' +
				' load it too and run this again. Saves made before, and scripts and settings that name a record by its ID, keep the' +
				' old FormIDs as well.');
		end;
	end;
	All.Free; Reserved.Free; KeepList.Free; MoveList.Free; Map.Free; Changed.Free;
end;

end.
