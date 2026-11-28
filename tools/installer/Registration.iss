#ifndef RegistrationRoot
  #define RegistrationRoot "Software\Graphisoft\ARCHICAD"
#endif
type
  TRegistrationSnapshot = record
    Key: String;
    Names: TArrayOfString;
    Values: TArrayOfString;
  end;
const
  ProfilesRoot = '{#RegistrationRoot}';
var
  Profiles: TArrayOfString;

function IsListValue(Name: String): Boolean;
begin
  Result := ((Copy(Name, 1, 1) = '#') and
    (Copy(Name, Length(Name), 1) = '.')) or
    (Name = 'Include Number') or (Name = 'Disable Number');
end;

function SnapshotList(Key: String): TRegistrationSnapshot;
var
  Names: TArrayOfString;
  I, N: Integer;
  Value: String;
begin
  Result.Key := Key;
  RegGetValueNames(HKCU, Key, Names);
  for I := 0 to GetArrayLength(Names) - 1 do
    if IsListValue(Names[I]) then begin
      if not RegQueryStringValue(HKCU, Key, Names[I], Value) then
        RaiseException('Cannot read add-on registration: ' + Key);
      N := GetArrayLength(Result.Names);
      SetArrayLength(Result.Names, N + 1);
      SetArrayLength(Result.Values, N + 1);
      Result.Names[N] := Names[I];
      Result.Values[N] := Value;
    end;
end;

procedure RestoreList(Snapshot: TRegistrationSnapshot);
var
  Names: TArrayOfString;
  I: Integer;
begin
  RegGetValueNames(HKCU, Snapshot.Key, Names);
  for I := 0 to GetArrayLength(Names) - 1 do
    if IsListValue(Names[I]) then
      if not RegDeleteValue(HKCU, Snapshot.Key, Names[I]) then
        Log('Registration rollback could not delete ' + Snapshot.Key + '\' + Names[I]);
  for I := 0 to GetArrayLength(Snapshot.Names) - 1 do
    if not RegWriteStringValue(HKCU, Snapshot.Key, Snapshot.Names[I], Snapshot.Values[I]) then
      Log('Registration rollback could not restore ' + Snapshot.Key + '\' + Snapshot.Names[I]);
end;

function FindProfiles: Boolean;
var
  Names: TArrayOfString;
  I, N: Integer;
begin
  SetArrayLength(Profiles, 0);
  if RegGetSubkeyNames(HKCU, ProfilesRoot, Names) then
    for I := 0 to GetArrayLength(Names) - 1 do
      if Pos('ARCHICAD 29.', Uppercase(Names[I])) = 1 then begin
        N := GetArrayLength(Profiles);
        SetArrayLength(Profiles, N + 1);
        Profiles[N] := ProfilesRoot + '\' + Names[I] + '\Add-On Manager';
      end;
  Result := GetArrayLength(Profiles) > 0;
end;

function AddonURI: String;
var
  Path: AnsiString;
  I, C: Integer;
  Hex: String;
begin
  Path := UTF8Encode(ExpandConstant('{app}\AddOn\Tapioca.apx'));
  Result := 'lan.flat:///';
  Hex := '0123456789ABCDEF';
  for I := 1 to Length(Path) do begin
    C := Ord(Path[I]);
    if C = 92 then Result := Result + '/'
    else if ((C >= 65) and (C <= 90)) or ((C >= 97) and (C <= 122)) or
      ((C >= 48) and (C <= 57)) or (Pos(Chr(C), '-._~:/') > 0) then
      Result := Result + Chr(C)
    else
      Result := Result + '%' + Hex[(C div 16) + 1] + Hex[(C mod 16) + 1];
  end;
end;

procedure UpdateList(Key, ListName: String; Add: Boolean);
var
  Names, Entries: TArrayOfString;
  I, J, N, Index, Other: Integer;
  Value, Temp, URI: String;
begin
  URI := AddonURI;
  SetArrayLength(Entries, 0);
  RegGetValueNames(HKCU, Key, Names);
  { Sort by numeric index, not lexically (#10 must not precede #2). }
  for I := 0 to GetArrayLength(Names) - 1 do
    for J := I + 1 to GetArrayLength(Names) - 1 do begin
      Index := StrToIntDef(Copy(Names[I], 2, Length(Names[I]) - 2), 0);
      Other := StrToIntDef(Copy(Names[J], 2, Length(Names[J]) - 2), 0);
      if Index > Other then begin
        Temp := Names[I]; Names[I] := Names[J]; Names[J] := Temp;
      end;
    end;
  for I := 0 to GetArrayLength(Names) - 1 do
    if (Copy(Names[I], 1, 1) = '#') and
       (Copy(Names[I], Length(Names[I]), 1) = '.') then begin
      if not RegQueryStringValue(HKCU, Key, Names[I], Value) then
        RaiseException('Cannot read add-on registration: ' + Key);
      { Ownership is the exact installation URI, never an APX basename. }
      if CompareText(Value, URI) <> 0 then begin
        N := GetArrayLength(Entries);
        SetArrayLength(Entries, N + 1);
        Entries[N] := Value;
      end;
    end;
  if Add then begin
    N := GetArrayLength(Entries);
    SetArrayLength(Entries, N + 1);
    Entries[N] := URI;
  end;
  for I := 0 to GetArrayLength(Names) - 1 do
    if (Copy(Names[I], 1, 1) = '#') and
       (Copy(Names[I], Length(Names[I]), 1) = '.') then
      if not RegDeleteValue(HKCU, Key, Names[I]) then
        RaiseException('Cannot remove old registration entry: ' + Key);
  for I := 0 to GetArrayLength(Entries) - 1 do
    if not RegWriteStringValue(HKCU, Key, '#' + IntToStr(I + 1) + '.', Entries[I]) then
      RaiseException('Cannot write add-on registration: ' + Key);
  if not RegWriteStringValue(HKCU, Key, ListName + ' Number',
      IntToStr(GetArrayLength(Entries))) then
    RaiseException('Cannot write add-on registration count: ' + Key);
end;

procedure RegisterAddon(Remove: Boolean);
var
  I: Integer;
  Snapshots: array of TRegistrationSnapshot;
  Error: String;
begin
  { Read every profile before changing any: a malformed profile leaves all intact. }
  SetArrayLength(Snapshots, GetArrayLength(Profiles) * 2);
  for I := 0 to GetArrayLength(Profiles) - 1 do begin
    Snapshots[I * 2] := SnapshotList(Profiles[I] + '\Include');
    Snapshots[I * 2 + 1] := SnapshotList(Profiles[I] + '\Disable');
  end;
  try
    for I := 0 to GetArrayLength(Profiles) - 1 do begin
      UpdateList(Profiles[I] + '\Include', 'Include', not Remove);
      UpdateList(Profiles[I] + '\Disable', 'Disable', False);
    end;
  except
    Error := GetExceptionMessage;
    for I := 0 to GetArrayLength(Snapshots) - 1 do
      RestoreList(Snapshots[I]);
    RaiseException(Error);
  end;
end;
