#define MyAppName "Gamut"
#define MyAppVersion "1.0.0"
#define MyAppPublisher "ZaQsu"
#define MyAppExeName "Gamut.exe"

[Setup]
SetupIconFile=..\assets\logo\gamut.ico
; Unikalny identyfikator aplikacji (GUID)
AppId={{9F821A42-23E1-4B95-82C3-A8911C4F9C2B}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}

; Wymuszamy instalację w folderze Program Files 64-bit
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible

; Ustawienia pliku wyjściowego
OutputDir=.
OutputBaseFilename=Gamut-Setup-v{#MyAppVersion}
Compression=lzma2/ultra
SolidCompression=yes
WizardStyle=modern

; Zamyka działającą aplikację przed ponowną instalacją/aktualizacją
CloseApplications=yes
CloseApplicationsFilter={#MyAppExeName}

[Languages]
Name: "polish"; MessagesFile: "compiler:Languages\Polish.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; Główny plik aplikacji (plik wyjściowy projektu (TargetName w Project1.vcxproj))
Source: "{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion

; Pakiet redystrybucyjny MSVC (kopiowany do folderu tymczasowego na czas instalacji)
Source: "vc_redist.x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\Odinstaluj {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
; Uruchomienie cichej instalacji Microsoft Visual C++ Redistributable (x64)
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/quiet /norestart"; StatusMsg: "Instalowanie wymaganych bibliotek Microsoft Visual C++ (x64)..."; Flags: waituntilterminated

; Propozycja uruchomienia aplikacji po zakończeniu instalacji
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
; Zamyka aplikację przed deinstalacją, jeśli jest uruchomiona
Filename: "taskkill.exe"; Parameters: "/f /im {#MyAppExeName}"; Flags: runhidden