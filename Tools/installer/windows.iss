; Windows-Installer (Inno Setup 6) - VST3, App, yt-dlp, ffmpeg (eigener LGPL-Minimal-Build), Lizenzen. Gebaut im CI
; (.github/workflows/windows.yml):
;   iscc /DVersion=0.1.0 /DStage=<Ordner mit Crate Cat.vst3, Crate Cat.exe, yt-dlp.exe, ffmpeg.exe, licenses\> /DOut=<Zielordner> windows.iss
; yt-dlp.exe + ffmpeg.exe liegen im gemeinsamen Ordner {commonappdata}\Crate Cat\tools (= dig::install::sharedToolsDirectory(),
; Crate Cat sucht dort über defaultToolDirs()).
#ifndef Version
  #define Version "0.0.0"
#endif

[Setup]
AppId={{6C1D3E2A-5B7F-4D61-9A8E-D1C0A7B5E9F3}
AppName=Crate Cat
AppVersion={#Version}
AppPublisher=Crate Cat
AppPublisherURL=https://github.com/matchagoat/crate-cat
DefaultDirName={autopf}\Crate Cat
DefaultGroupName=Crate Cat
DisableProgramGroupPage=yes
LicenseFile={#Stage}\licenses\CrateCat-LICENSE.txt
OutputDir={#Out}
OutputBaseFilename=CrateCat-{#Version}-windows-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
UninstallDisplayName=Crate Cat {#Version}

[Messages]
WelcomeLabel2=This installs Crate Cat as VST3 plug-in (for your DAW) and as a standalone app, together with yt-dlp (fetches the audio of a record) and ffmpeg (converts that audio so Crate Cat can open it).%n%nAfter installing, open Crate Cat, click the gear button, then Setup, and paste your free Discogs token.%n%nStems (vocals, drums, bass, music) are not available on Windows yet.

[Files]
Source: "{#Stage}\Crate Cat.vst3\*"; DestDir: "{commoncf64}\VST3\Crate Cat.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Stage}\Crate Cat.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Stage}\yt-dlp.exe"; DestDir: "{commonappdata}\Crate Cat\tools"; Flags: ignoreversion
Source: "{#Stage}\ffmpeg.exe"; DestDir: "{commonappdata}\Crate Cat\tools"; Flags: ignoreversion
Source: "{#Stage}\licenses\*"; DestDir: "{commonappdata}\Crate Cat\licenses"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Crate Cat"; Filename: "{app}\Crate Cat.exe"

[Run]
Filename: "{app}\Crate Cat.exe"; Description: "Open Crate Cat now"; Flags: nowait postinstall skipifsilent unchecked

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\Crate Cat.vst3"
Type: filesandordirs; Name: "{commonappdata}\Crate Cat\tools"
Type: filesandordirs; Name: "{commonappdata}\Crate Cat\licenses"
