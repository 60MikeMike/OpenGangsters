; OpenGangsters setup (Inno Setup 6). Build it with installer\build_installer.ps1,
; which stages the release files and passes AppVersion / StageDir.
;
; The setup asks for the folder of the player's own copy of Gangsters:
; Organised Crime (pre-filled from the registry where it can be found),
; checks that the folder holds the game's art, and writes installed.ini next
; to OpenGangsters.exe. OpenGangsters reads its asset folder from that file and keeps
; saves and settings in %APPDATA%\OpenGangsters.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef StageDir
  #define StageDir "..\dist\stage"
#endif

[Setup]
AppId={{295F826F-E225-4925-B703-69800874825C}
AppName=OpenGangsters
AppVersion={#AppVersion}
AppVerName=OpenGangsters {#AppVersion}
AppPublisher=KeenAsGreen
AppCopyright=OpenGangsters by KeenAsGreen
VersionInfoCompany=KeenAsGreen
VersionInfoDescription=OpenGangsters setup
DefaultDirName={autopf}\OpenGangsters
DefaultGroupName=OpenGangsters
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=OpenGangsters-Setup-{#AppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; Made from sidepanel.jpg / cornerimage.jpg by make_wizard_images.py; the
; wizard picks the size closest to the screen's DPI.
WizardImageFile=images\wizard_100.bmp,images\wizard_125.bmp,images\wizard_150.bmp,images\wizard_175.bmp,images\wizard_200.bmp,images\wizard_225.bmp,images\wizard_250.bmp
WizardSmallImageFile=images\wizard_small_100.bmp,images\wizard_small_125.bmp,images\wizard_small_150.bmp,images\wizard_small_175.bmp,images\wizard_small_200.bmp,images\wizard_small_225.bmp,images\wizard_small_250.bmp
; icon.ico: made from icon.jpg by make_icon.py. The setup's own icon, and
; the shortcuts' and Apps & features' icon (OpenGangsters.exe carries none).
SetupIconFile=icon.ico
UninstallDisplayIcon={app}\OpenGangsters.ico
UninstallDisplayName=OpenGangsters
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
; Bottom-left of every wizard page.
BeveledLabel=By KeenAsGreen
WelcomeLabel1=Welcome to the OpenGangsters Setup Wizard
WelcomeLabel2=This will install OpenGangsters [ver] by KeenAsGreen on your computer.%n%nOpenGangsters plays with the files of your own copy of Gangsters: Organised Crime, which must already be installed.%n%nIt is recommended that you close all other applications before continuing.

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "icon.ico"; DestDir: "{app}"; DestName: "OpenGangsters.ico"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\OpenGangsters"; Filename: "{app}\OpenGangsters.exe"; WorkingDir: "{app}"; IconFilename: "{app}\OpenGangsters.ico"
Name: "{autodesktop}\OpenGangsters"; Filename: "{app}\OpenGangsters.exe"; WorkingDir: "{app}"; IconFilename: "{app}\OpenGangsters.ico"; Tasks: desktopicon

[Registry]
; Remembered so a reinstall or upgrade offers the same game folder.
Root: HKLM; Subkey: "Software\OpenGangsters"; ValueType: string; ValueName: "GameRoot"; ValueData: "{code:GetGameDir}"; Flags: uninsdeletekey

[Run]
; runasoriginaluser: the game must start as the player, not the elevated
; setup, so its saves land in the player's own %APPDATA%.
Filename: "{app}\OpenGangsters.exe"; Description: "{cm:LaunchProgram,OpenGangsters}"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent runasoriginaluser

; Before 2026-11-28 the product was called OpenGOC. The same AppId upgrades an
; OpenGOC install in place; these are its leftovers under the old name.
[InstallDelete]
Type: files; Name: "{app}\OpenGOC.exe"
Type: files; Name: "{app}\OpenGOC.ico"
Type: files; Name: "{autoprograms}\OpenGOC.lnk"
Type: files; Name: "{autodesktop}\OpenGOC.lnk"

[UninstallDelete]
Type: files; Name: "{app}\installed.ini"

[Code]
var
  GamePage: TInputDirWizardPage;
  DetectedFrom: String;

// The three files OpenGangsters cannot start without (Windows paths ignore case).
function LooksLikeGangsters(Dir: String): Boolean;
var
  D: String;
begin
  Result := False;
  if Trim(Dir) = '' then Exit;
  D := AddBackslash(Trim(Dir));
  Result := FileExists(D + 'Graphics\game.pal') and
            FileExists(D + 'Graphics\Map Graphics\locations.tyl') and
            FileExists(D + 'Graphics\Map Graphics\locations.dat');
end;

function TryDir(Dir, Source: String; var Found: String): Boolean;
begin
  Result := False;
  if (Found = '') and LooksLikeGangsters(Dir) then begin
    Found := RemoveBackslashUnlessRoot(Trim(Dir));
    DetectedFrom := Source;
    Result := True;
  end;
end;

function TryReg(RootKey: Integer; SubKey, ValueName, Source: String; var Found: String): Boolean;
var
  S: String;
begin
  Result := False;
  if (Found = '') and RegQueryStringValue(RootKey, SubKey, ValueName, S) then
    Result := TryDir(S, Source, Found);
end;

function DetectGameDir(): String;
var
  Found: String;
begin
  Found := '';
  DetectedFrom := '';
  // A previous OpenGangsters install.
  TryReg(HKLM, 'Software\OpenGangsters', 'GameRoot', 'your previous OpenGangsters install', Found);
  TryReg(HKLM, 'Software\OpenGOC', 'GameRoot', 'your previous OpenGOC install', Found);
  // GOG's own key, the GOG setup's uninstall entry, the 1998 game's key.
  TryReg(HKLM32, 'SOFTWARE\GOG.com\GOGGANGSTERS', 'PATH', 'the GOG.com registry entry', Found);
  TryReg(HKLM32, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Gangsters_is1',
         'InstallLocation', 'the GOG.com uninstall entry', Found);
  TryReg(HKLM32, 'SOFTWARE\Hothouse\Gangsters', 'PATH', 'the original game''s registry entry', Found);
  TryReg(HKCU, 'SOFTWARE\GOG.com\GOGGANGSTERS', 'PATH', 'the GOG.com registry entry', Found);
  TryReg(HKCU, 'SOFTWARE\Hothouse\Gangsters', 'PATH', 'the original game''s registry entry', Found);
  // Common folders.
  TryDir(ExpandConstant('{commonpf32}\GOG.com\Gangsters'), 'a standard GOG.com folder', Found);
  TryDir(ExpandConstant('{commonpf32}\GOG Galaxy\Games\Gangsters'), 'the GOG Galaxy folder', Found);
  TryDir('C:\GOG Games\Gangsters', 'a standard GOG.com folder', Found);
  TryDir(ExpandConstant('{commonpf32}\Hothouse\Gangsters'), 'a standard CD install folder', Found);
  TryDir(ExpandConstant('{commonpf32}\Eidos Interactive\Gangsters'), 'a standard CD install folder', Found);
  Result := Found;
end;

procedure InitializeWizard();
var
  Dir: String;
begin
  GamePage := CreateInputDirPage(wpSelectDir,
    'Gangsters: Organised Crime folder',
    'Where is Gangsters: Organised Crime installed?',
    'OpenGangsters plays with the art, sound and scenarios of your own copy of ' +
    'Gangsters: Organised Crime (GOG.com or CD). Choose the folder that holds ' +
    'gangsters.exe and the Graphics folder, then click Next.',
    False, '');
  GamePage.Add('');
  Dir := DetectGameDir();
  GamePage.Values[0] := Dir;
  if Dir <> '' then
    GamePage.SubCaptionLabel.Caption := GamePage.SubCaptionLabel.Caption + #13#10#13#10 +
      'Found automatically from ' + DetectedFrom + '.';
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (GamePage <> nil) and (CurPageID = GamePage.ID) then begin
    if not LooksLikeGangsters(GamePage.Values[0]) then begin
      MsgBox('That folder does not look like a Gangsters: Organised Crime install.' + #13#10#13#10 +
             'OpenGangsters needs Graphics\game.pal and the Graphics\Map Graphics\locations.tyl / ' +
             'locations.dat files from the original game. Choose the folder that holds ' +
             'gangsters.exe.', mbError, MB_OK);
      Result := False;
    end else
      GamePage.Values[0] := RemoveBackslashUnlessRoot(Trim(GamePage.Values[0]));
  end;
end;

function GetGameDir(Param: String): String;
begin
  Result := GamePage.Values[0];
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo,
  MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + NewLine +
            'Gangsters: Organised Crime folder:' + NewLine + Space + GamePage.Values[0];
  if MemoTasksInfo <> '' then
    Result := Result + NewLine + NewLine + MemoTasksInfo;
end;

// After the files are gone, offer to remove the player's saves and settings
// too (default No). They live in %APPDATA%\OpenGangsters (the game moves an
// older %APPDATA%\OpenGOC there on its first run), which uninstalling keeps
// otherwise so a reinstall picks up where the player left off. Silent
// uninstalls never delete them.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  DataDir: String;
begin
  if CurUninstallStep <> usPostUninstall then Exit;
  DataDir := ExpandConstant('{userappdata}\OpenGangsters');
  if UninstallSilent() or not DirExists(DataDir) then Exit;
  if MsgBox('Also delete your OpenGangsters saved games, settings and Hall of Fame?' + #13#10#13#10 +
            DataDir + #13#10#13#10 +
            'Choose No to keep them for a later reinstall.',
            mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
  begin
    if not DelTree(DataDir, True, True, True) then
      MsgBox('Some files in ' + DataDir + ' could not be deleted. You can remove the folder yourself.',
             mbError, MB_OK);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Lines: TArrayOfString;
begin
  if CurStep = ssPostInstall then begin
    // The registry key of an OpenGOC install upgraded in place.
    RegDeleteKeyIncludingSubkeys(HKLM, 'Software\OpenGOC');
    SetArrayLength(Lines, 3);
    Lines[0] := '; Written by the OpenGangsters setup. GameRoot is the Gangsters: Organised Crime folder.';
    Lines[1] := '[OpenGangsters]';
    Lines[2] := 'GameRoot=' + GamePage.Values[0];
    if not SaveStringsToUTF8File(ExpandConstant('{app}\installed.ini'), Lines, False) then
      MsgBox('Setup could not write installed.ini in ' + ExpandConstant('{app}') + '.',
             mbError, MB_OK);
  end;
end;
