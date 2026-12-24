; CoordPick の学習パック（数値の認識器を、たまったデータで学習し直すための道具）。本体を入れたあとに実行する。
; 中身: 学習ツール sokuryo_trainer.exe と LibTorch のDLL。
;   CPU版（既定）:        iscc CoordPick_Train.iss                 → {app}\trainer      （約400MB）
;   GPU版（NVIDIAのGPU）: iscc /DGpu CoordPick_Train.iss           → {app}\trainer_gpu  （約4GB。CUDA 12 / cuDNN 9 のDLLを含む）
; 両方入っているときは、画面はGPU版を使う。GPU版はGPUが使えないPCでもCPUで動く。
#ifndef AppVersion
  #define AppVersion "0.8.1"
#endif
#ifndef CrtDir
  #error CrtDir（VC++ランタイムの再頒布用フォルダ）を /DCrtDir= で指定してください（build.ps1 が指定する）
#endif
#define MainKey "Software\Microsoft\Windows\CurrentVersion\Uninstall\{628E3D3F-A373-4F8F-834E-4FA666691179}_is1"
#ifdef Gpu
  #define Src "..\core\build_trainer_gpu\Release"
  #define DestSub "trainer_gpu"
  #define Title "学習パック（GPU版）"
  #define OutName "CoordPick_TrainGPU_"
#else
  #define Src "..\core\build_trainer_cpu\Release"
  #define DestSub "trainer"
  #define Title "学習パック"
  #define OutName "CoordPick_Train_"
#endif

[Setup]
#ifdef Gpu
AppId={{5B0B2A57-6E0D-4A0E-9C63-0E0B5C8B4B21}
; 1つの実行ファイルに収まらない大きさなので、setup本体と .bin に分ける（同じフォルダに置いて実行する）
DiskSpanning=yes
DiskSliceSize=2100000000
#else
AppId={{2C7B0C5E-93B1-4B63-A0A4-7F1C2D6E8A10}
#endif
AppName=CoordPick {#Title}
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
OutputBaseFilename={#OutName}{#AppVersion}
Compression=lzma2/normal
SolidCompression=no
LZMAUseSeparateProcess=yes
LZMANumBlockThreads=4
WizardStyle=modern
UninstallFilesDir={app}\{#DestSub}
UninstallDisplayName=CoordPick {#Title} {#AppVersion}
CloseApplications=yes

[Languages]
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[Files]
Source: "{#Src}\sokuryo_trainer.exe"; DestDir: "{app}\{#DestSub}"; Flags: ignoreversion
Source: "{#Src}\*.dll";               DestDir: "{app}\{#DestSub}"; Flags: ignoreversion
; 学習ツールは別のフォルダにあるので、VC++ランタイムもここに置く
Source: "{#CrtDir}\*.dll";            DestDir: "{app}\{#DestSub}"; Flags: ignoreversion

[UninstallDelete]
Type: dirifempty; Name: "{app}\{#DestSub}"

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
