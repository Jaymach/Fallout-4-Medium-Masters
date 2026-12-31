{$mode delphi}
// An in-memory stand-in for the parts of FO4Edit that "MediumMasters - Set Medium Flag.pas" uses, so the script can be
// run without FO4Edit. The rules follow xEdit 4.1.5's source (wbImplementation.pas, xejviScriptAdapter.pas).
unit xeditapi;
interface
uses SysUtils, Classes, Variants;
type
  TElem = class
    Kind: (ekFile, ekRecord, ekHeader, ekValue);
    // file
    FileName: string; LoadIndex: Cardinal; Masters: TStringList; Records: TList; ESL, RefsBuilt, Modified: Boolean;
    Flags, NextID: Cardinal; Version: Double; ById: TStringList;
    // record
    Owner: TElem; Sig, EDID: string; ID: Cardinal;       // ID: load-order FormID
    Master: TElem; Overrides, RefBy: TList;
    Refs: array of Cardinal; IOVR, MNAM: string; HasIOVR, Locked: Boolean;
    // value
    What: string; Target: TElem; Index: Integer;
  end;
  IInterface = TElem;
  TMsgDlgType = (mtWarning, mtConfirmation); TMsgDlgBtn = (mbYes, mbNo); TMsgDlgButtons = set of TMsgDlgBtn;
const mrYes = 6; mrNo = 7;
var
  ProgramPath, DataPath: string;
  Answer, Asked: Integer;                                  // to MessageDlg
  Files: TList;
  Messages: TStringList;
// building test data
procedure ResetAll;
function NewFile(const aName: string; const aMasters: array of string; aVersion: Double): TElem;
function NewRec(f: TElem; const aSig: string; aID: Cardinal; const aEDID: string; const aRefs: array of Cardinal): TElem;
function FindRec(f: TElem; aID: Cardinal): TElem;
function HasMessage(const s: string): Boolean;
// the xEdit script functions
function GetFileName(e: IInterface): string;
function GetFile(e: IInterface): IInterface;
function Signature(e: IInterface): string;
function IsMaster(e: IInterface): boolean;
function IsInjected(e: IInterface): boolean;
function Add(e: IInterface; s: string; b: boolean): IInterface;
function OverrideCount(e: IInterface): integer;
function OverrideByIndex(e: IInterface; i: integer): IInterface;
function IsEditable(e: IInterface): boolean;
function GetLoadOrderFormID(e: IInterface): cardinal;
procedure SetLoadOrderFormID(e: IInterface; v: cardinal);
function ReferencedByCount(e: IInterface): integer;
function ReferencedByIndex(e: IInterface; i: integer): IInterface;
function CompareExchangeFormID(e: IInterface; a, b: cardinal): boolean;
function Name(e: IInterface): string;
function ElementByIndex(e: IInterface; i: integer): IInterface;
function GetElementNativeValues(e: IInterface; s: string): Variant;
procedure SetElementNativeValues(e: IInterface; s: string; v: Variant);
function RecordCount(e: IInterface): integer;
function RecordByIndex(e: IInterface; i: integer): IInterface;
function FixedFormID(e: IInterface): cardinal;
function FormID(e: IInterface): cardinal;
function FileCount: integer;
function FileByIndex(i: integer): IInterface;
function HasMaster(e: IInterface; s: string): boolean;
procedure BuildRef(e: IInterface);
function RecordByFormID(e: IInterface; id: cardinal; b: boolean): IInterface;
function EditorID(e: IInterface): string;
procedure AddMessage(s: string);
function GetIsESL(e: IInterface): boolean;
function MasterCount(e: IInterface): integer;
function MasterByIndex(e: IInterface; i: integer): IInterface;
function Equals(a, b: IInterface): boolean;
function ElementByPath(e: IInterface; s: string): IInterface;
function GetEditValue(e: IInterface): string;
procedure SetEditValue(e: IInterface; s: string);
procedure SetNativeValue(e: IInterface; v: Variant);
function ElementBySignature(e: IInterface; s: string): IInterface;
function ElementCount(e: IInterface): integer;
function CanContainFormIDs(e: IInterface): boolean;
function LinksTo(e: IInterface): IInterface;
function GetNativeValue(e: IInterface): Variant;
function MessageDlg(const s: string; t: TMsgDlgType; b: TMsgDlgButtons; h: integer): integer;
function ObjectToElement(p: Pointer): IInterface;

implementation

procedure Fail(const s: string); begin raise Exception.Create(s); end;
function Key(id: Cardinal): string; begin Result := IntToHex(id, 8); end;

var IndexFor: Cardinal; IndexList: TList;   // the last referenced-by list, see RefList
procedure ResetAll;
begin
  IndexList := nil;
  Files := TList.Create; Messages := TStringList.Create;   // the test program is short-lived: nothing is freed
end;

function NewFile(const aName: string; const aMasters: array of string; aVersion: Double): TElem;
var i: Integer;
begin
  Result := TElem.Create; Result.Kind := ekFile; Result.FileName := aName;
  Result.LoadIndex := Files.Count; Result.Masters := TStringList.Create; Result.Records := TList.Create;
  Result.ById := TStringList.Create; Result.ById.Sorted := True; Result.ById.Duplicates := dupError;
  for i := 0 to High(aMasters) do Result.Masters.Add(aMasters[i]);
  Result.Version := aVersion; Result.NextID := $800; Result.RefsBuilt := True;
  Files.Add(Result);
end;

function FindRec(f: TElem; aID: Cardinal): TElem;
var i: Integer;
begin
  Result := nil;
  if f.ById.Find(Key(aID), i) then Result := TElem(f.ById.Objects[i]);
end;

// The first record in load order with this FormID, other than e itself
function FindMaster(e: TElem; aID: Cardinal): TElem;
var i: Integer;
begin
  Result := nil;
  for i := 0 to Files.Count - 1 do begin
    Result := FindRec(TElem(Files[i]), aID);
    if (Result <> nil) and (Result <> e) then Exit;
  end;
  Result := nil;
end;

// Puts e into its file under its ID, and links it with the records of the same ID in the other files
procedure Link(e: TElem);
var m, o: TElem; i: Integer;
begin
  e.Owner.ById.AddObject(Key(e.ID), e);
  e.Master := nil; e.Overrides := TList.Create;
  m := FindMaster(e, e.ID);
  if m = nil then Exit;
  if m.Master <> nil then m := m.Master;
  if m.Owner.LoadIndex < e.Owner.LoadIndex then begin
    e.Master := m; m.Overrides.Add(e);
  end else begin                                           // e is the new master ("YouGotAMaster")
    e.Overrides.Add(m);
    for i := 0 to m.Overrides.Count - 1 do begin o := TElem(m.Overrides[i]); o.Master := e; e.Overrides.Add(o); end;
    m.Overrides.Clear; m.Master := e;
  end;
end;

procedure Unlink(e: TElem);
var i: Integer; n: TElem;
begin
  if e.Owner.ById.Find(Key(e.ID), i) then e.Owner.ById.Delete(i);
  if e.Master <> nil then e.Master.Overrides.Remove(e)
  else if e.Overrides.Count > 0 then begin                 // the first override becomes the master
    n := TElem(e.Overrides[0]); n.Master := nil;
    for i := 1 to e.Overrides.Count - 1 do begin TElem(e.Overrides[i]).Master := n; n.Overrides.Add(e.Overrides[i]); end;
  end;
end;

function NewRec(f: TElem; const aSig: string; aID: Cardinal; const aEDID: string; const aRefs: array of Cardinal): TElem;
var i: Integer;
begin
  Result := TElem.Create; Result.Kind := ekRecord; Result.Owner := f; Result.Sig := aSig; Result.EDID := aEDID;
  Result.ID := aID; Result.RefBy := TList.Create;
  SetLength(Result.Refs, Length(aRefs));
  for i := 0 to High(aRefs) do Result.Refs[i] := aRefs[i];
  f.Records.Add(Result);
  if aSig <> 'TES4' then Link(Result);
end;

function HasMessage(const s: string): Boolean;
var i: Integer;
begin
  Result := True;
  for i := 0 to Messages.Count - 1 do if Pos(s, Messages[i]) > 0 then Exit;
  Result := False;
end;

function GetFileName(e: IInterface): string; begin Result := e.FileName; end;
function GetFile(e: IInterface): IInterface; begin if e.Kind = ekFile then Result := e else Result := e.Owner; end;
function Signature(e: IInterface): string; begin Result := e.Sig; end;
function IsMaster(e: IInterface): boolean; begin Result := e.Master = nil; end;
function IsInjected(e: IInterface): boolean;
begin Result := (e.Sig <> 'TES4') and (e.Master = nil) and ((e.ID shr 24) <> e.Owner.LoadIndex); end;
function Add(e: IInterface; s: string; b: boolean): IInterface;
begin
  if (s <> 'IOVR') or (e.Sig <> 'INFO') then Fail('Add ' + s + ' to ' + e.Sig);
  if e.Locked then Fail('not editable'); e.HasIOVR := True; Result := ElementBySignature(e, s);
end;
function OverrideCount(e: IInterface): integer; begin Result := e.Overrides.Count; end;
function OverrideByIndex(e: IInterface; i: integer): IInterface; begin Result := TElem(e.Overrides[i]); end;
function IsEditable(e: IInterface): boolean; begin Result := not e.Locked; end;
function GetLoadOrderFormID(e: IInterface): cardinal; begin Result := e.ID; end;

procedure SetLoadOrderFormID(e: IInterface; v: cardinal);
begin
  if e.ID = v then Exit;
  if e.Locked then Fail(e.EDID + ' can not be edited');
  if ((v and $FFFFFF) < $800) and ((v shr 24) <> 0) and (e.Owner.Masters.Count < 1) then Fail('requires at least 1 master');
  if FindRec(e.Owner, v) <> nil then Fail('FormID ' + Key(v) + ' is already present in file ' + e.Owner.FileName);
  Unlink(e); e.ID := v; Link(e); e.Owner.Modified := True;
  // xEdit clears mrReferencedBy here, so whatever still refers to the old ID is left behind
  e.RefBy := TList.Create;
end;

// Referenced-by lists hold only the references of files whose reference info has been built
function RefFrom(r: TElem; id: Cardinal): Boolean;
var i: Integer;
begin Result := False; for i := 0 to High(r.Refs) do if r.Refs[i] = id then Exit(True); end;
procedure BuildRef(e: IInterface);
begin if e.Kind = ekFile then e.RefsBuilt := True; end;

function RefList(e: IInterface): TList;
var i, j: Integer; f, r: TElem;
begin
  if e.Master <> nil then e := e.Master;
  if (IndexList <> nil) and (IndexFor = e.ID) then Exit(IndexList);
  IndexList := TList.Create; IndexFor := e.ID;
  for i := 0 to Files.Count - 1 do begin
    f := TElem(Files[i]);
    if not f.RefsBuilt then Continue;
    for j := 0 to f.Records.Count - 1 do begin r := TElem(f.Records[j]); if RefFrom(r, e.ID) then IndexList.Add(r); end;
  end;
  Result := IndexList;
end;
function ReferencedByCount(e: IInterface): integer; begin Result := RefList(e).Count; end;
function ReferencedByIndex(e: IInterface; i: integer): IInterface; begin Result := TElem(RefList(e)[i]); end;
function CompareExchangeFormID(e: IInterface; a, b: cardinal): boolean;
var i: Integer;
begin
  Result := False;
  if e.Locked then Exit;
  for i := 0 to High(e.Refs) do if e.Refs[i] = a then begin e.Refs[i] := b; Result := True; end;
  e.Owner.Modified := True; IndexList := nil;
end;

function Name(e: IInterface): string; begin Result := e.EDID + ' [' + e.Sig + ':' + Key(e.ID) + ']'; end;
function ElementByIndex(e: IInterface; i: integer): IInterface;
begin
  if e.Kind = ekRecord then begin                          // its references, as links that are elements of it
    Result := TElem.Create; Result.Kind := ekValue; Result.What := 'REF'; Result.Target := e; Result.Index := i; Exit;
  end;
  if (e.Kind <> ekFile) or (i <> 0) then Fail('ElementByIndex');
  Result := TElem.Create; Result.Kind := ekHeader; Result.Target := e;
end;
function GetElementNativeValues(e: IInterface; s: string): Variant;
begin if (e.Kind <> ekHeader) or (s <> 'Record Header\Record Flags') then Fail('GetElementNativeValues ' + s); Result := e.Target.Flags; end;
procedure SetElementNativeValues(e: IInterface; s: string; v: Variant);
begin if (e.Kind <> ekHeader) or (s <> 'Record Header\Record Flags') then Fail('SetElementNativeValues ' + s); e.Target.Flags := v; end;
function RecordCount(e: IInterface): integer; begin Result := e.Records.Count; end;
function RecordByIndex(e: IInterface; i: integer): IInterface; begin Result := TElem(e.Records[i]); end;

function FormID(e: IInterface): cardinal;                  // file-local: the index among the file's masters
var top: Cardinal; f: TElem;
begin
  if e.Sig = 'TES4' then Exit(0);
  top := e.ID shr 24; f := TElem(Files[top]);
  if f = e.Owner then top := e.Owner.Masters.Count else top := e.Owner.Masters.IndexOf(f.FileName);
  Result := (top shl 24) or (e.ID and $FFFFFF);
end;
function FixedFormID(e: IInterface): cardinal; begin Result := FormID(e); end;
function FileCount: integer; begin Result := Files.Count; end;
function FileByIndex(i: integer): IInterface; begin Result := TElem(Files[i]); end;
function HasMaster(e: IInterface; s: string): boolean; begin Result := e.Masters.IndexOf(s) >= 0; end;

function RecordByFormID(e: IInterface; id: cardinal; b: boolean): IInterface;
var top, lo: Cardinal; i: Integer;
begin
  top := id shr 24;
  if top < Cardinal(e.Masters.Count) then Fail('RecordByFormID: only own IDs are expected here');
  lo := (e.LoadIndex shl 24) or (id and $FFFFFF);
  Result := FindRec(e, lo);
  if (Result <> nil) or not b then Exit;
  for i := 0 to Files.Count - 1 do begin                   // records injected into e by other files
    Result := FindRec(TElem(Files[i]), lo);
    if Result <> nil then Exit;
  end;
end;

function EditorID(e: IInterface): string; begin Result := e.EDID; end;
procedure AddMessage(s: string); begin Messages.Add(s); end;
function GetIsESL(e: IInterface): boolean; begin Result := e.ESL; end;
function MasterCount(e: IInterface): integer; begin Result := e.Masters.Count; end;
function MasterByIndex(e: IInterface; i: integer): IInterface;
var j: Integer;
begin
  Result := nil;
  if i >= e.Masters.Count then Exit;
  for j := 0 to Files.Count - 1 do if TElem(Files[j]).FileName = e.Masters[i] then Exit(TElem(Files[j]));
end;
function Equals(a, b: IInterface): boolean; begin Result := a = b; end;
function ElementByPath(e: IInterface; s: string): IInterface;
begin
  Result := nil;
  if (e.Kind <> ekHeader) or ((s <> 'HEDR\Version') and (s <> 'HEDR\Next Object ID')) then Exit;
  Result := TElem.Create; Result.Kind := ekValue; Result.What := s; Result.Target := e.Target;
end;
function GetEditValue(e: IInterface): string;
begin
  if e.What = 'REF' then begin
    Result := '[' + Key(e.Target.Refs[e.Index]) + ']';
    if LinksTo(e) = nil then Result := Result + ' <Error: Could not be resolved>';
  end else if e.What = 'IOVR' then Result := e.Target.IOVR
  else if e.What = 'MNAM' then Result := e.Target.MNAM
  else if e.What = 'HEDR\Version' then Result := FormatFloat('0.000000', e.Target.Version) else Fail('GetEditValue');
end;
procedure SetEditValue(e: IInterface; s: string); begin
  if e.What = 'MNAM' then e.Target.MNAM := s
  else if e.What = 'IOVR' then e.Target.IOVR := s else Fail('SetEditValue');
end;
function CanContainFormIDs(e: IInterface): boolean; begin Result := True; end;
function LinksTo(e: IInterface): IInterface;
var i: Integer;
begin
  Result := nil;
  if e.What <> 'REF' then Exit;
  for i := 0 to Files.Count - 1 do begin Result := FindRec(TElem(Files[i]), e.Target.Refs[e.Index]); if Result <> nil then Exit; end;
end;
function GetNativeTop(e: TElem): Cardinal; begin Result := e.Target.Refs[e.Index] shr 24; end;
function GetNativeValue(e: IInterface): Variant; begin Result := e.Target.Refs[e.Index]; end;
function MessageDlg(const s: string; t: TMsgDlgType; b: TMsgDlgButtons; h: integer): integer;
begin Inc(Asked); Result := Answer; end;
procedure SetNativeValue(e: IInterface; v: Variant);
begin
  if e.What = 'REF' then begin                             // in the numbering of the record's own file
    if e.Target.Locked then Fail('not editable');
    e.Target.Refs[e.Index] := (GetNativeTop(e) shl 24) or (Cardinal(v) and $FFFFFF); IndexList := nil; e.Target.Owner.Modified := True;
  end else if e.What = 'HEDR\Version' then e.Target.Version := v
  else if e.What = 'HEDR\Next Object ID' then e.Target.NextID := v else Fail('SetNativeValue');
end;
function ElementBySignature(e: IInterface; s: string): IInterface;
begin
  Result := nil;
  if not (((s = 'IOVR') and e.HasIOVR) or ((s = 'MNAM') and (e.MNAM <> ''))) then Exit;
  Result := TElem.Create; Result.Kind := ekValue; Result.What := s; Result.Target := e;
end;
// MNAM is plain bytes, as with xEdit's Simple Records
function ElementCount(e: IInterface): integer; begin if e.Kind = ekRecord then Result := Length(e.Refs) else Result := 0; end;
function ObjectToElement(p: Pointer): IInterface; begin Result := TElem(p); end;
end.
