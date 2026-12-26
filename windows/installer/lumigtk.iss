; SPDX-License-Identifier: GPL-3.0-only
; LUMIGTK Windows 10/11 标准安装程序脚本 (Inno Setup 6)

#ifndef MyAppVersion
  #define MyAppVersion "1.4.4"
#endif
#ifndef MyAppExe
  #define MyAppExe "..\lumigtk.exe"
#endif
#ifndef MyAppReadme
  #define MyAppReadme "..\dist\lumigtk\README.md"
#endif

#define MyAppName "LumiGTK"
#define MyAppPublisher "linus trevian"
#define MyAppURL "https://github.com/Kuimuztion/lumigtk"
#define MyAppExeName "lumigtk.exe"

[Setup]
AppId={{B7A3E512-9F4C-4D81-A82E-51C0E7D94A11}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
AppMutex=Local\dev.lumigtk.app
CloseApplications=yes
RestartApplications=no
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
LicenseFile=..\..\LICENSE
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile=..\data\lumigtk.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName} {#MyAppVersion}
WizardStyle=modern dynamic
Compression=lzma2/max
SolidCompression=yes
OutputDir=..\dist\installer
OutputBaseFilename=LumiGTK-v{#MyAppVersion}-windows-x64-setup
DisableProgramGroupPage=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式 (Create a desktop shortcut)"; GroupDescription: "附加任务 (Additional tasks):"

[Files]
Source: "{#MyAppExe}"; DestDir: "{app}"; DestName: "{#MyAppExeName}"; Flags: ignoreversion
Source: "..\..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyAppReadme}"; DestDir: "{app}"; DestName: "README.md"; Flags: ignoreversion
Source: "install_deps.ps1"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\install_deps.ps1"""; Description: "通过 winget 自动安装在线导入与音频压缩依赖 (yt-dlp & ffmpeg)"; Flags: postinstall skipifsilent runasoriginaluser; Check: NeedsOnlineDeps
Filename: "{app}\{#MyAppExeName}"; Description: "启动 {#MyAppName} (Launch {#MyAppName})"; Flags: nowait postinstall skipifsilent runasoriginaluser
Filename: "{app}\{#MyAppExeName}"; Flags: nowait runasoriginaluser; Check: WantsAutoLaunch

[Code]
function WantsAutoLaunch: Boolean;
begin
  Result := ExpandConstant('{param:launch|0}') = '1';
end;

function InitializeSetup(): Boolean;
begin
  if WantsAutoLaunch then
    Sleep(700);
  Result := True;
end;

function HasToolInPathOrWinget(const ExeName: string): Boolean;
var
  WingetPath: string;
begin
  if FileSearch(ExeName, GetEnv('PATH')) <> '' then
  begin
    Result := True;
    Exit;
  end;
  WingetPath := ExpandConstant('{localappdata}\Microsoft\WinGet\Links\' + ExeName);
  Result := FileExists(WingetPath);
end;

function NeedsOnlineDeps: Boolean;
begin
  Result := (not HasToolInPathOrWinget('yt-dlp.exe')) or
            (not HasToolInPathOrWinget('ffmpeg.exe'));
end;
