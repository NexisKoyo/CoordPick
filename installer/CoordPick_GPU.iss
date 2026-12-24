; CoordPick のGPU追加パック（NVIDIAのGPUでOCRを速くする）。本体を入れたあとに実行する。
; 中身: ONNX Runtime のCUDA用DLL と、CUDA 13 / cuDNN 9 の実行時DLL。
#ifndef AppVersion
  #define AppVersion "0.8.1"
#endif
#ifndef NvDir
  #define NvDir "..\proto\.venv\Lib\site-packages\nvidia"
#endif
#define Bin "..\app\bin\x64\Release"
#define MainKey "Software\Microsoft\Windows\CurrentVersion\Uninstall\{628E3D3F-A373-4F8F-834E-4FA666691179}_is1"

[Setup]
AppId={{8E205347-77CF-4EFD-8EA0-FEBEA27D217D}
AppName=CoordPick GPU追加パック
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}
DefaultDirName={code:MainDir}
DisableDirPage=yes
DisableProgramGroupPage=yes
CreateAppDir=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=output
OutputBaseFilename=CoordPick_GPU_{#AppVersion}
Compression=lzma2/normal
SolidCompression=no
LZMAUseSeparateProcess=yes
LZMANumBlockThreads=4
WizardStyle=modern
UninstallFilesDir={app}\gpu
UninstallDisplayName=CoordPick GPU追加パック {#AppVersion}
CloseApplications=yes

[Languages]
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[Files]
; この2つは onnxruntime.dll と同じフォルダに置く必要がある
Source: "{#Bin}\onnxruntime_providers_cuda.dll";   DestDir: "{app}"; Flags: ignoreversion
Source: "{#Bin}\onnxruntime_providers_shared.dll"; DestDir: "{app}"; Flags: ignoreversion
; CUDA / cuDNN。アプリは起動時に gpu フォルダをDLLの検索先に加える
Source: "{#NvDir}\cu13\bin\x86_64\*.dll"; DestDir: "{app}\gpu"; Flags: ignoreversion
Source: "{#NvDir}\cudnn\bin\*.dll";       DestDir: "{app}\gpu"; Flags: ignoreversion

[Code]
var
  FoundDir: String;

function MainDir(Param: String): String;
begin
  Result := FoundDir;
end;

function InitializeSetup(): Boolean;
begin
  Result := RegQueryStringValue(HKCU, '{#MainKey}', 'InstallLocation', FoundDir) or
            RegQueryStringValue(HKLM, '{#MainKey}', 'InstallLocation', FoundDir);
  if Result then
    Result := FileExists(AddBackslash(FoundDir) + 'CoordPick.exe');
  if not Result then
    MsgBox('CoordPick 本体が見つかりません。先に本体をインストールしてください。', mbError, MB_OK);
end;
