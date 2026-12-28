; SPDX-License-Identifier: MPL-2.0
; Inno Setup script for the Saga Windows installer. scripts\package.ps1 compiles
; it from the staged `cmake --install` tree:
;   ISCC.exe /DSagaVersion=<x.y.z> /DSourceDir=<staged tree> /DOutputDir=<dist> Saga.iss
; Per-user install: no administrator rights, nothing outside the user's profile.

#ifndef SagaVersion
  #error SagaVersion must be defined (/DSagaVersion=x.y.z)
#endif
#ifndef SourceDir
  #error SourceDir must be defined (/DSourceDir=<staged install tree>)
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

[Setup]
; AppId identifies Saga across versions so upgrades replace the old install.
AppId={{6C1B7E0A-5D2F-4B8E-9A43-2F7D9C1E5B60}
AppName=Saga
AppVersion={#SagaVersion}
AppVerName=Saga {#SagaVersion}
AppPublisher=Saga Engine
DefaultDirName={localappdata}\Programs\Saga
DefaultGroupName=Saga
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
ChangesAssociations=yes
UninstallDisplayIcon={app}\bin\Saga.exe
OutputDir={#OutputDir}
OutputBaseFilename=SagaSetup-{#SagaVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; The Saga application icon; Saga.exe carries the same icon as a resource.
SetupIconFile={#SourcePath}\..\..\..\Engine\Content\Editor\Brand\saga-app-icon.ico
LicenseFile={#SourceDir}\licenses\LICENSE-SAGA.md

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "associate"; Description: "Open .sagaproj files with Saga"; GroupDescription: "File associations:"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Saga"; Filename: "{app}\bin\Saga.exe"
Name: "{autodesktop}\Saga"; Filename: "{app}\bin\Saga.exe"; Tasks: desktopicon

[Registry]
; Per-user file association (HKCU\Software\Classes via HKA in a per-user install).
Root: HKA; Subkey: "Software\Classes\.sagaproj"; ValueType: string; ValueName: ""; ValueData: "Saga.Project"; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: associate
Root: HKA; Subkey: "Software\Classes\Saga.Project"; ValueType: string; ValueName: ""; ValueData: "Saga Project"; Flags: uninsdeletekey; Tasks: associate
Root: HKA; Subkey: "Software\Classes\Saga.Project\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\bin\Saga.exe"",0"; Tasks: associate
Root: HKA; Subkey: "Software\Classes\Saga.Project\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\bin\Saga.exe"" ""%1"""; Tasks: associate

[UninstallDelete]
; Opening a bundled sample in place generates per-machine editor and package
; state the installer never wrote; remove only that generated state.
Type: filesandordirs; Name: "{app}\samples\StarterArena\Build"
Type: filesandordirs; Name: "{app}\samples\CoinRushArena\Build"
Type: filesandordirs; Name: "{app}\samples\StarterArena\.saga"
Type: filesandordirs; Name: "{app}\samples\CoinRushArena\.saga"
Type: filesandordirs; Name: "{app}\samples\EmptyProject\Build"
Type: filesandordirs; Name: "{app}\samples\EmptyProject\.saga"
Type: filesandordirs; Name: "{app}\samples\Empty2DProject\Build"
Type: filesandordirs; Name: "{app}\samples\Empty2DProject\.saga"
; Saga 0.0.11 shipped the Arena Rush sample. Upgrades keep it in case it was
; edited in place; uninstalling still cleans it up.
Type: filesandordirs; Name: "{app}\samples\ArenaRush\Build"
Type: filesandordirs; Name: "{app}\samples\ArenaRush\.saga"
Type: dirifempty; Name: "{app}\samples\StarterArena"
Type: dirifempty; Name: "{app}\samples\CoinRushArena"
Type: dirifempty; Name: "{app}\samples\ArenaRush"
Type: dirifempty; Name: "{app}\samples\EmptyProject"
Type: dirifempty; Name: "{app}\samples\Empty2DProject"
Type: dirifempty; Name: "{app}\samples"
Type: dirifempty; Name: "{app}"

[Run]
Filename: "{app}\bin\Saga.exe"; Description: "{cm:LaunchProgram,Saga}"; Flags: nowait postinstall skipifsilent
