; Installer for NieR Gestalt Recompiled (Inno Setup 6.4 or later). tools\make_release.ps1 runs it:
;   ISCC /DVersion=0.7.0 /DStage=<staged folder> /DOut=<output folder> [/DIcon=<.ico>] tools\installer.iss
; The staged folder is what gets installed (the same files as the portable zip). The installer holds
; no game files: it asks the player for their own copy, as an extracted folder or an Xbox 360 disc
; image, and has nier_gamefiles.exe (tools\gamefiles.cpp) check and copy it into <app>\Nier. The game's
; own code is not in the installer either: the same program then builds it into nier_game.dll on the
; player's machine, from their copy, with a compiler it downloads (llvm-mingw, 191 MB, deleted again
; afterwards). Setup can take downloadable content from a folder the same way, and fetch NVIDIA's
; DLSS files (get_dlss.ps1).
; Unattended: Setup.exe /VERYSILENT /SUPPRESSMSGBOXES /DIR="..." /GAME="folder or image" [/DLC="folder"].
; Installed for the current user without administrator rights: the game writes its saves, settings
; and shader cache into its own folder.

#ifndef Version
  #define Version "0.0.0"
#endif
#ifndef Stage
  #define Stage "..\dist\stage"
#endif
#ifndef Out
  #define Out "..\dist"
#endif

[Setup]
AppId={{6B7B5C0E-3B0B-4E55-9B1D-7D0B8E6A2F41}
AppName=NieR Gestalt Recompiled
AppVersion={#Version}
AppVerName=NieR Gestalt Recompiled {#Version}
AppPublisher=NieR Gestalt Recompiled contributors
AppPublisherURL=https://github.com/techman771/nier-recomp
AppSupportURL=https://github.com/techman771/nier-recomp/issues
DefaultDirName={autopf}\NieR Gestalt Recompiled
DefaultGroupName=NieR Gestalt Recompiled
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
LicenseFile={#Stage}\LICENSE.txt
OutputDir={#Out}
OutputBaseFilename=NieR-Gestalt-Recompiled-{#Version}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
#ifdef Icon
SetupIconFile={#Icon}
#endif
UninstallDisplayIcon={app}\recomp\build\nier.exe
UninstallDisplayName=NieR Gestalt Recompiled {#Version}
; The player's game (about 6 GB) is copied in after the port's own files, and building its code
; needs about 1 GB more for a few minutes.
ExtraDiskSpaceRequired=7500000000
UsePreviousAppDir=yes
VersionInfoVersion={#Version}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"
Name: "dlss"; Description: "Download NVIDIA's DLSS files (GeForce RTX cards only; 276 MB from NVIDIA's GitHub, 60 MB kept)"; Flags: unchecked

[Files]
; (Not the Steam Deck's files: its scripts, and the shader compiler DLL that only Proton needs.)
Source: "{#Stage}\*"; DestDir: "{app}"; Excludes: "deck-install.sh,deck-launch.sh,deck_install.py,\recomp\build\proton\*"; Flags: recursesubdirs ignoreversion
; Also unpacked to a temporary folder while the wizard runs, to check the game before installing.
Source: "{#Stage}\nier_gamefiles.exe"; Flags: dontcopy

[Icons]
Name: "{group}\NieR Gestalt Recompiled"; Filename: "{app}\recomp\build\nier.exe"; WorkingDir: "{app}\recomp\build"
Name: "{group}\Read me"; Filename: "{app}\README.txt"
Name: "{group}\Uninstall NieR Gestalt Recompiled"; Filename: "{uninstallexe}"
Name: "{autodesktop}\NieR Gestalt Recompiled"; Filename: "{app}\recomp\build\nier.exe"; WorkingDir: "{app}\recomp\build"; Tasks: desktopicon

[Run]
Filename: "{app}\recomp\build\nier.exe"; WorkingDir: "{app}\recomp\build"; Description: "Start NieR Gestalt Recompiled"; Flags: nowait postinstall skipifsilent unchecked; Check: GameReady

[UninstallDelete]
; What the game makes while it runs, and NVIDIA's files if they were fetched. Saved games ({app}\save)
; and the player's game and DLC are dealt with in [Code].
Type: filesandordirs; Name: "{app}\recomp\shadercache"
Type: filesandordirs; Name: "{app}\recomp\shaders"
Type: filesandordirs; Name: "{app}\recomp\captures"
Type: files; Name: "{app}\recomp\*.log"
Type: files; Name: "{app}\recomp\*.err"
Type: files; Name: "{app}\recomp\pipelines_seen.txt"
Type: files; Name: "{app}\recomp\build\sl.*.dll"
Type: files; Name: "{app}\recomp\build\nvngx_dlss.dll"
Type: files; Name: "{app}\recomp\build\nvngx_dlss.license.txt"
Type: files; Name: "{app}\recomp\build\*.log"
Type: files; Name: "{app}\recomp\build\nier_game.dll"
Type: filesandordirs; Name: "{app}\recomp\gamebuild"
Type: filesandordirs; Name: "{app}\recomp\out"
Type: files; Name: "{app}\recomp\config\nier.toml"
Type: files; Name: "{app}\recomp\config\nier_switch_tables.toml"
Type: files; Name: "{app}\recomp\config\nier_functions.snippet.toml"
Type: dirifempty; Name: "{app}\recomp\config"
Type: dirifempty; Name: "{app}\recomp\build"
Type: dirifempty; Name: "{app}\recomp"
Type: dirifempty; Name: "{app}"

[Code]
var
  GamePage, DlcPage: TWizardPage;
  GameEdit, DlcEdit: TNewEdit;
  GameNote: TNewStaticText;
  Progress: TOutputProgressWizardPage;
  Download: TDownloadWizardPage;
  LastError: String;
  GameDone: Boolean;

function Tool: String;
begin
  Result := ExpandConstant('{tmp}\nier_gamefiles.exe');
end;

function GameInstalled: Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\Nier\default.xex'));
end;

// The game is there and its code has been built.
function GameReady: Boolean;
begin
  Result := GameInstalled and FileExists(ExpandConstant('{app}\recomp\build\nier_game.dll'));
end;

// Output of nier_gamefiles.exe: "PROGRESS <0-1000>" lines, what it is doing on "STATUS " lines, and the
// reason on an "ERROR: " line.
procedure ToolLine(const S: String; const Error, FirstLine: Boolean);
var
  Value: Integer;
begin
  if Copy(S, 1, 9) = 'PROGRESS ' then
  begin
    Value := StrToIntDef(Trim(Copy(S, 10, 10)), -1);
    if (Value >= 0) and (Progress <> nil) then Progress.SetProgress(Value, 1000);
  end
  else if Copy(S, 1, 7) = 'STATUS ' then
  begin
    if Progress <> nil then Progress.SetText(Copy(S, 8, Length(S)) + '...', '');
  end
  else if Copy(S, 1, 7) = 'ERROR: ' then
    LastError := Copy(S, 8, Length(S));
end;

function RunTool(const Params: String): Integer;
begin
  LastError := '';
  if not ExecAndLogOutput(Tool, Params, '', SW_HIDE, ewWaitUntilTerminated, Result, @ToolLine) then
  begin
    Result := 1;
    LastError := 'the helper program could not be started';
  end;
end;

function Quoted(const Path: String): String;
begin
  Result := '"' + RemoveBackslashUnlessRoot(Path) + '"';
end;

procedure BrowseGameFolder(Sender: TObject);
var
  Folder: String;
begin
  Folder := GameEdit.Text;
  if BrowseForFolder('Choose the folder that holds the extracted game (default.xex and the media folder).', Folder, False) then
    GameEdit.Text := Folder;
end;

procedure BrowseGameImage(Sender: TObject);
var
  FileName: String;
begin
  FileName := '';
  if GetOpenFileName('Choose the Xbox 360 disc image of NieR', FileName, '', 'Disc images (*.iso)|*.iso|All files (*.*)|*.*', 'iso') then
    GameEdit.Text := FileName;
end;

procedure BrowseDlcFolder(Sender: TObject);
var
  Folder: String;
begin
  Folder := DlcEdit.Text;
  if BrowseForFolder('Choose the folder that holds your NieR downloadable content.', Folder, False) then
    DlcEdit.Text := Folder;
end;

function AddButton(Page: TWizardPage; const Caption: String; Left, Top, Width: Integer; Click: TNotifyEvent): TNewButton;
begin
  Result := TNewButton.Create(Page);
  Result.Parent := Page.Surface;
  Result.Caption := Caption;
  Result.Left := Left;
  Result.Top := Top;
  Result.Width := Width;
  Result.Height := ScaleY(25);
  Result.OnClick := Click;
end;

function AddText(Page: TWizardPage; const Caption: String; Top, Height: Integer): TNewStaticText;
begin
  Result := TNewStaticText.Create(Page);
  Result.Parent := Page.Surface;
  Result.AutoSize := False;
  Result.WordWrap := True;
  Result.Left := 0;
  Result.Top := Top;
  Result.Width := Page.SurfaceWidth;
  Result.Height := Height;
  Result.Caption := Caption;
end;

procedure InitializeWizard;
begin
  GamePage := CreateCustomPage(wpSelectDir, 'Your copy of NieR', 'The game itself is not part of this download.');
  AddText(GamePage,
    'This is a port of NieR for the Xbox 360 (2010). It needs the files of your own copy of the game, taken from a disc you own. ' +
    'Choose either the folder they were extracted to (it holds default.xex and a media folder) or an Xbox 360 disc image (.iso). ' +
    'Setup checks it, copies the game into the install folder (about 6 GB; your original is not changed) and then builds the game''s code ' +
    'for this PC, which needs an internet connection: it downloads a compiler (llvm-mingw, 191 MB) and removes it again afterwards.',
    0, ScaleY(110));
  GameEdit := TNewEdit.Create(GamePage);
  GameEdit.Parent := GamePage.Surface;
  GameEdit.Left := 0;
  GameEdit.Top := ScaleY(118);
  GameEdit.Width := GamePage.SurfaceWidth;
  AddButton(GamePage, 'Browse for &folder...', 0, ScaleY(148), ScaleX(150), @BrowseGameFolder);
  AddButton(GamePage, 'Browse for disc &image...', ScaleX(158), ScaleY(148), ScaleX(170), @BrowseGameImage);
  GameNote := AddText(GamePage, '', ScaleY(184), ScaleY(40));

  DlcPage := CreateCustomPage(GamePage.ID, 'Downloadable content (optional)', 'Add your own copy of the game''s add-on, if you have it.');
  AddText(DlcPage,
    'If you own NieR''s downloadable content ("The World of Recycled Vessel" / "15 Nightmares"), choose the folder that holds it: either the content ' +
    'package as an Xbox 360 stores it, or a folder already unpacked from it (with media\DLC01.cpk inside). ' +
    'Setup copies it into the install folder. Leave the box empty to skip this; you can run Setup again later to add it.',
    0, ScaleY(78));
  DlcEdit := TNewEdit.Create(DlcPage);
  DlcEdit.Parent := DlcPage.Surface;
  DlcEdit.Left := 0;
  DlcEdit.Top := ScaleY(86);
  DlcEdit.Width := DlcPage.SurfaceWidth;
  AddButton(DlcPage, 'Browse for &folder...', 0, ScaleY(116), ScaleX(150), @BrowseDlcFolder);

  Download := CreateDownloadPage('Downloading NVIDIA''s DLSS files', 'Please wait while Setup downloads NVIDIA''s Streamline SDK (276 MB).', nil);

  // For unattended installs: Setup.exe /GAME="folder or image" /DLC="folder" (with /SILENT or /VERYSILENT).
  GameEdit.Text := ExpandConstant('{param:GAME|}');
  DlcEdit.Text := ExpandConstant('{param:DLC|}');

  Progress := CreateOutputProgressPage('Preparing your game', 'Please wait while Setup copies your copy of NieR and builds its code for this PC.');
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = GamePage.ID then
  begin
    if GameInstalled then
      GameNote.Caption := 'The game is already in this install folder. Leave the box empty to keep it as it is.'
    else
      GameNote.Caption := '';
  end;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Code: Integer;
begin
  Result := True;
  if CurPageID = GamePage.ID then
  begin
    if Trim(GameEdit.Text) = '' then
    begin
      if not GameInstalled then
      begin
        MsgBox('Choose the folder or the disc image of your copy of NieR.', mbError, MB_OK);
        Result := False;
      end;
      Exit;
    end;
    ExtractTemporaryFile('nier_gamefiles.exe');
    WizardForm.NextButton.Enabled := False;
    Code := RunTool('check ' + Quoted(Trim(GameEdit.Text)));
    WizardForm.NextButton.Enabled := True;
    if Code = 2 then
    begin
      MsgBox('This is another release of the game: its default.xex is not the one this port is made for (NieR, Xbox 360, title ID 535107E8), so its code cannot be built.', mbError, MB_OK);
      Result := False;
    end
    else if Code <> 0 then
    begin
      MsgBox('Setup cannot use this: ' + LastError + '.', mbError, MB_OK);
      Result := False;
    end;
  end
  else if CurPageID = DlcPage.ID then
  begin
    if Trim(DlcEdit.Text) = '' then Exit;
    ExtractTemporaryFile('nier_gamefiles.exe');
    if RunTool('checkdlc ' + Quoted(Trim(DlcEdit.Text))) <> 0 then
    begin
      MsgBox('Setup cannot use this: ' + LastError + '.', mbError, MB_OK);
      Result := False;
    end;
  end;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + NewLine + 'Your copy of the game:' + NewLine + Space;
  if Trim(GameEdit.Text) = '' then Result := Result + 'already installed, kept as it is'
  else Result := Result + Trim(GameEdit.Text);
  if Trim(DlcEdit.Text) <> '' then
    Result := Result + NewLine + NewLine + 'Downloadable content:' + NewLine + Space + Trim(DlcEdit.Text);
  if MemoTasksInfo <> '' then Result := Result + NewLine + NewLine + MemoTasksInfo;
end;

// A file that says Setup put the copy there, so that uninstalling removes only what Setup copied.
procedure Mark(const Folder: String);
begin
  SaveStringToFile(Folder + '\copied_by_setup.txt', 'Setup copied these files here from your own copy. Uninstalling removes them.' + #13#10, False);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  App: String;
begin
  if CurStep <> ssPostInstall then Exit;
  App := ExpandConstant('{app}');
  ExtractTemporaryFile('nier_gamefiles.exe');
  if Trim(GameEdit.Text) <> '' then
  begin
    Progress.SetText('Copying the game (about 6 GB). This takes a few minutes.', '');
    Progress.SetProgress(0, 1000);
    Progress.Show;
    try
      Code := RunTool('game ' + Quoted(Trim(GameEdit.Text)) + ' ' + Quoted(App));
    finally
      Progress.Hide;
    end;
    if Code <> 0 then
      MsgBox('The game could not be copied: ' + LastError + '.' + #13#10#13#10 +
        'The port itself is installed. Run Setup again to copy the game, or put its files (default.xex and the media folder) into' + #13#10 + App + '\Nier', mbError, MB_OK)
    else
    begin
      GameDone := True;
      if CompareText(RemoveBackslashUnlessRoot(Trim(GameEdit.Text)), App + '\Nier') <> 0 then Mark(App + '\Nier');
    end;
  end;
  if Trim(DlcEdit.Text) <> '' then
  begin
    Progress.SetText('Copying the downloadable content.', '');
    Progress.SetProgress(0, 1000);
    Progress.Show;
    try
      Code := RunTool('dlc ' + Quoted(Trim(DlcEdit.Text)) + ' ' + Quoted(App));
    finally
      Progress.Hide;
    end;
    if Code <> 0 then
      MsgBox('The downloadable content could not be copied: ' + LastError + '.' + #13#10#13#10 + 'The game works without it. Run Setup again to add it.', mbError, MB_OK)
    else if Pos(Lowercase(App + '\dlc'), Lowercase(Trim(DlcEdit.Text))) <> 1 then
      Mark(App + '\dlc');
  end;
  // The game's own code: built here, from the player's copy, into nier_game.dll. Not again when
  // Setup is run over an install whose DLL was built from the same things (--if-changed).
  if GameInstalled then
  begin
    Progress.SetText('Building the game''s code...', '');
    Progress.SetProgress(0, 1000);
    Progress.Show;
    try
      Code := RunTool('build ' + Quoted(App) + ' --if-changed');
    finally
      Progress.Hide;
    end;
    if Code <> 0 then
      MsgBox('The game''s code could not be built: ' + LastError + '.' + #13#10#13#10 +
        'Everything else is installed. To try again, run build_game.cmd in' + #13#10 + App + #13#10#13#10 + 'The log is in ' + App + '\recomp\gamebuild', mbError, MB_OK);
  end;
  if WizardIsTaskSelected('dlss') then
  begin
    // NVIDIA's files are not part of this installer. Setup downloads NVIDIA's SDK itself (the address
    // and checksum are those in tools\get_dlss.ps1), so that its progress shows here and no console
    // window opens; the script then checks it again and keeps the four files it needs.
    Code := 1;
    Download.Clear;
    Download.Add('https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip', 'streamline-sdk.zip',
      '32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b');
    Download.Show;
    try
      try
        Download.Download;
        Code := 0;
      except
        Log('DLSS download: ' + GetExceptionMessage);
      end;
    finally
      Download.Hide;
    end;
    if Code = 0 then
    begin
      Progress.SetText('Checking and unpacking NVIDIA''s DLSS files...', '');
      Progress.SetProgress(1000, 1000);
      Progress.Show;
      try
        if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
          '-NoProfile -ExecutionPolicy Bypass -File "' + App + '\recomp\build\get_dlss.ps1" -Zip "' + ExpandConstant('{tmp}\streamline-sdk.zip') + '"',
          App + '\recomp\build', SW_HIDE, ewWaitUntilTerminated, Code) then Code := 1;
      finally
        Progress.Hide;
      end;
      DeleteFile(ExpandConstant('{tmp}\streamline-sdk.zip'));
    end;
    if Code <> 0 then
      MsgBox('NVIDIA''s DLSS files could not be downloaded. The game works without them; to try again, run get_dlss.cmd in' + #13#10 + App + '\recomp\build', mbInformation, MB_OK);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App: String;
begin
  if CurUninstallStep <> usPostUninstall then Exit;
  App := ExpandConstant('{app}');
  // Only copies Setup made: a game folder the player put there themself is left alone.
  if FileExists(App + '\Nier\copied_by_setup.txt') then DelTree(App + '\Nier', True, True, True);
  if FileExists(App + '\dlc\copied_by_setup.txt') then DelTree(App + '\dlc', True, True, True);
  if DirExists(App + '\save') or FileExists(App + '\recomp\build\settings.ini') then
  begin
    if (not UninstallSilent) and (MsgBox('Delete your saved games and settings too?' + #13#10#13#10 + 'They are in ' + App + '\save. Choose No to keep them.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES) then
    begin
      DelTree(App + '\save', True, True, True);
      DeleteFile(App + '\recomp\build\settings.ini');
    end;
  end;
  // The folders go only if nothing is left in them.
  RemoveDir(App + '\Nier');
  RemoveDir(App + '\recomp\build');
  RemoveDir(App + '\recomp');
  RemoveDir(App);
end;
