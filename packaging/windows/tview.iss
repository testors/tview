; Per-user installer for TView. build-windows.ps1 passes AppVersion, SourceDir (the cmake --install
; folder) and OutputDir; the defaults below suit a manual build from this folder.
#ifndef AppVersion
  #define AppVersion "2.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\..\build-windows\stage"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\build-windows"
#endif

[Setup]
AppId={{D8504304-F1F2-4C17-9C80-8E7CD86D3F98}
AppName=TView
AppVersion={#AppVersion}
AppVerName=TView {#AppVersion}
AppPublisher=TView
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\TView
DefaultGroupName=TView
DisableProgramGroupPage=yes
DisableDirPage=auto
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename=TView-{#AppVersion}-Setup
SetupIconFile=tview.ico
UninstallDisplayIcon={app}\TView.exe
UninstallDisplayName=TView
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes

[Languages]
#if FileExists(CompilerPath + "Languages\Korean.isl")
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"
#endif
Name: "english"; MessagesFile: "compiler:Default.isl"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\TView"; Filename: "{app}\TView.exe"

[Run]
Filename: "{app}\TView.exe"; Description: "{cm:LaunchProgram,TView}"; Flags: nowait postinstall skipifsilent

[Code]
// TView registers its file types and the batch context menu itself (preferences and the file association
// dialog), so Setup does not know those keys. Remove whatever the app wrote under HKCU.
procedure RemoveOpenWithEntries();
var
  Names: TArrayOfString;
  I: Integer;
begin
  if not RegGetSubkeyNames(HKCU, 'Software\Classes', Names) then
    Exit;
  for I := 0 to GetArrayLength(Names) - 1 do
    if Copy(Names[I], 1, 1) = '.' then
    begin
      RegDeleteValue(HKCU, 'Software\Classes\' + Names[I] + '\OpenWithProgids', 'TView.Image');
      RegDeleteValue(HKCU, 'Software\Classes\' + Names[I] + '\OpenWithProgids', 'TView.Archive');
    end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
  begin
    RemoveOpenWithEntries();
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\TView.Image');
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\TView.Archive');
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\Applications\TView.exe');
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\SystemFileAssociations\image\shell\TViewBatch');
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\Directory\shell\TViewBatch');
    RegDeleteValue(HKCU, 'Software\RegisteredApplications', 'TView');
  end;
end;
