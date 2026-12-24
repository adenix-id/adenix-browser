; =============================================================================
; Adenix Browser - Inno Setup Script
; Menghasilkan Installer GUI Standar Windows (.exe)
; "Tinggal Next-Next Selesai"
; Otomatis cek WebView2 (Hanya pasang jika belum ada di komputer)
; Runtime C++ sudah ter-embed statis (/MT), tidak butuh VC++ Redistributable terpisah
; =============================================================================

#define MyAppName "Adenix Browser"
#ifndef MyAppVersion
  #define MyAppVersion "1.3.55"
#endif
#define MyAppPublisher "Adenix"
#define MyAppURL "https://adenix.biz.id"
#define MyAppExeName "AdenixBrowser.exe"

[Setup]
AppId={{D8C94697-76D4-4E83-A11F-4FE96541D450}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
OutputDir=..\..\dist
OutputBaseFilename=AdenixBrowser-Setup-v{#MyAppVersion}
SetupIconFile=..\..\resources\icons\adenix.ico
Compression=zip/5
SolidCompression=no
WizardStyle=modern
VersionInfoVersion={#MyAppVersion}.0
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription=Adenix Browser Setup
VersionInfoTextVersion=v{#MyAppVersion}
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}.0
VersionInfoCopyright=Copyright (c) 2026 Adenix
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\{#MyAppExeName}
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: checkedonce

[Files]
; File executable utama dan komponen
Source: "..\..\build\bin\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\build\bin\WebView2Loader.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\build\bin\resources\*"; DestDir: "{app}\resources"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; IconFilename: "{app}\resources\icons\adenix.ico"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; IconFilename: "{app}\resources\icons\adenix.ico"; Tasks: desktopicon

[Registry]
; Register AdenixHTML and AdenixPDF progId for Windows File Association
Root: HKA; Subkey: "Software\Classes\AdenixHTML"; ValueType: string; ValueName: ""; ValueData: "Adenix HTML Document"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\AdenixHTML\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\resources\icons\adenix.ico,0"
Root: HKA; Subkey: "Software\Classes\AdenixHTML\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

Root: HKA; Subkey: "Software\Classes\AdenixPDF"; ValueType: string; ValueName: ""; ValueData: "Adenix PDF Document"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\AdenixPDF\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\resources\icons\adenix.ico,0"
Root: HKA; Subkey: "Software\Classes\AdenixPDF\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

; Register Open With
Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}\SupportedTypes"; ValueType: string; ValueName: ".html"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}\SupportedTypes"; ValueType: string; ValueName: ".htm"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}\SupportedTypes"; ValueType: string; ValueName: ".pdf"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

[Run]
Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#MyAppExeName}"; Parameters: "{code:GetRelaunchParams}"; WorkingDir: "{app}"; Flags: nowait; Check: ShouldAutoRelaunch

[Code]
function ShouldAutoRelaunch: Boolean;
begin
  Result := (ExpandConstant('{param:RELAUNCH|0}') = '1');
end;

function GetRelaunchParams(Param: String): String;
var
  ProfId: String;
begin
  ProfId := ExpandConstant('{param:RELAUNCHPROFILE|}');
  if (ProfId <> '') and (ProfId <> 'default') then
    Result := '--profile="' + ProfId + '"'
  else
    Result := '';
end;
// ── Cek apakah Microsoft Edge WebView2 Runtime sudah terpasang ───────────────
function IsWebView2Installed: Boolean;
var
  Version: String;
begin
  Result := False;

  // 1. Cek Registry 32-bit (lokasi umum Edge Update)
  if RegQueryStringValue(HKLM, 'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version) then
    Result := (Version <> '') and (Version <> '0.0.0.0');

  // 2. Cek Registry 64-bit langsung
  if (not Result) and IsWin64 then
  begin
    if RegQueryStringValue(HKLM64, 'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version) then
      Result := (Version <> '') and (Version <> '0.0.0.0');
    if (not Result) and RegQueryStringValue(HKLM64, 'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version) then
      Result := (Version <> '') and (Version <> '0.0.0.0');
  end;

  // 3. Cek standard HKLM
  if (not Result) and RegQueryStringValue(HKLM, 'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version) then
    Result := (Version <> '') and (Version <> '0.0.0.0');

  // 4. Cek per-user installation (HKCU)
  if (not Result) and RegQueryStringValue(HKCU, 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version) then
    Result := (Version <> '') and (Version <> '0.0.0.0');
end;

// ── Tawarkan link resmi Microsoft jika WebView2 belum ada di sistem ──────────
procedure CurStepChanged(CurStep: TSetupStep);
var
  ErrorCode: Integer;
begin
  if (CurStep = ssPostInstall) and (not IsWebView2Installed) and (not WizardSilent) then
  begin
    if MsgBox(
      'Microsoft Edge WebView2 Runtime is not installed on this PC.' + #13#10 +
      'Open the official Microsoft download page now?',
      mbConfirmation, MB_YESNO) = IDYES then
    begin
      ShellExec('open', 'https://developer.microsoft.com/en-us/microsoft-edge/webview2/', '', '', SW_SHOWNORMAL, ewNoWait, ErrorCode);
    end;
  end;
end;
