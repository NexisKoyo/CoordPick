; CoordPick 本体のインストーラ（Inno Setup 6）。CPUだけで動く構成。
; ビルドは build.ps1 から行う（CrtDir などを渡すため）。
#ifndef AppVersion
  #define AppVersion "0.8.1"
#endif
#ifndef CrtDir
  #error CrtDir（VC++ランタイムのDLLのフォルダ）を /DCrtDir= で渡してください。build.ps1 を使うと自動で渡されます
#endif
#define Root ".."
#define Bin  Root + "\app\bin\x64\Release"
#define TP   Root + "\core\third_party"

[Setup]
; AppId は版が変わっても変えない（上書きインストールとGPU追加パックがこれで本体を見つける）
AppId={{628E3D3F-A373-4F8F-834E-4FA666691179}
AppName=CoordPick
AppVersion={#AppVersion}
AppVerName=CoordPick {#AppVersion}
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\CoordPick
DefaultGroupName=CoordPick
DisableProgramGroupPage=yes
; 既定は「このユーザーだけ」（管理者権限が要らない）。最初の画面で「すべてのユーザー」も選べる
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=output
OutputBaseFilename=CoordPick_Setup_{#AppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\CoordPick.exe
SetupIconFile={#Root}\app\CoordPick.ico
UninstallDisplayName=CoordPick {#AppVersion}
CloseApplications=yes

[Languages]
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

; 名前を変える前（SokuryozuToCSV）の実行ファイルとショートカットを片付ける
[InstallDelete]
Type: files; Name: "{app}\SokuryozuToCSV.exe"
Type: files; Name: "{app}\SokuryozuToCSV.exe.config"
Type: files; Name: "{group}\SokuryozuToCSV.lnk"
Type: files; Name: "{autodesktop}\SokuryozuToCSV.lnk"

[Files]
; 画面（C#）とコア（C++）。GPU用の onnxruntime_providers_*.dll はGPU追加パックに入れる
Source: "{#Bin}\CoordPick.exe";        DestDir: "{app}"; Flags: ignoreversion
Source: "{#Bin}\CoordPick.exe.config"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Bin}\sokuryo_core.dll";          DestDir: "{app}"; Flags: ignoreversion
Source: "{#Bin}\onnxruntime.dll";           DestDir: "{app}"; Flags: ignoreversion
Source: "{#Bin}\opencv_world510.dll";       DestDir: "{app}"; Flags: ignoreversion
Source: "{#Bin}\pdfium.dll";                DestDir: "{app}"; Flags: ignoreversion
; VC++ランタイム（実行ファイルの隣に置く。利用者のPCに再頒布パッケージを入れなくてよい）
Source: "{#CrtDir}\*.dll"; DestDir: "{app}"; Flags: ignoreversion
; OCRのモデル
Source: "{#Root}\models\PP-OCRv6_det_small.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#Root}\models\PP-OCRv6_rec_small.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#Root}\models\lineprinter_num.onnx";    DestDir: "{app}\models"; Flags: ignoreversion
; 手書きの記入枠の数字（MNIST を崩して学習した小さな認識器）
Source: "{#Root}\models\handwritten_digit.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
; 同梱の認識器を学習したときのデータ（数値のセルの画像と値）。学習し直したモデルが元の帳票で悪くなっていないかの確認に使う
Source: "{#Root}\models\lineprinter_num_base\*";  DestDir: "{app}\models\lineprinter_num_base"; Flags: ignoreversion recursesubdirs
; 学習し直すときの出発点にする重み（学習パックを入れたときに使う）
Source: "{#Root}\models\lineprinter_num.ckpt";    DestDir: "{app}\models"; Flags: ignoreversion
; 項目名の対応の初期値（初回起動時に利用者のフォルダへ写される。以後はそちらに記憶する）
Source: "profiles_default.json"; DestDir: "{app}\data"; DestName: "profiles.json"; Flags: ignoreversion
; 説明とライセンス
Source: "{#Root}\app\README.md"; DestDir: "{app}"; DestName: "README.txt"; Flags: ignoreversion
Source: "THIRD_PARTY.txt";                        DestDir: "{app}\licenses"; Flags: ignoreversion
Source: "{#TP}\onnxruntime\LICENSE";               DestDir: "{app}\licenses\onnxruntime"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "{#TP}\onnxruntime\ThirdPartyNotices.txt"; DestDir: "{app}\licenses\onnxruntime"; Flags: ignoreversion
Source: "{#TP}\opencv\LICENSE.txt";                DestDir: "{app}\licenses\opencv"; Flags: ignoreversion
Source: "{#TP}\pdfium\LICENSE";                    DestDir: "{app}\licenses\pdfium"; DestName: "LICENSE.txt"; Flags: ignoreversion

[Icons]
Name: "{group}\CoordPick"; Filename: "{app}\CoordPick.exe"
Name: "{group}\使い方"; Filename: "{app}\README.txt"
Name: "{autodesktop}\CoordPick"; Filename: "{app}\CoordPick.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\CoordPick.exe"; Description: "{cm:LaunchProgram,CoordPick}"; Flags: nowait postinstall skipifsilent

[Code]
// .NET Framework 4.8 が入っているか（Windows 10 1903 以降と Windows 11 には標準で入っている）
function InitializeSetup(): Boolean;
var
  rel: Cardinal;
begin
  Result := True;
  if not RegQueryDWordValue(HKLM, 'SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full', 'Release', rel) or (rel < 528040) then
  begin
    MsgBox('このアプリには .NET Framework 4.8 が必要です。' + #13#10 +
           'Windows Update または Microsoft のサイトから .NET Framework 4.8 を入れてから、もう一度実行してください。',
           mbError, MB_OK);
    Result := False;
  end;
end;

// NVIDIAのGPUがあるのにGPU追加パックが入っていなければ、最後の画面で知らせる。
// GPUの有無は、NVIDIAのドライバが入れる nvcuda.dll で見る。追加パックの有無は、それが入れるDLLで見る
procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpFinished) and FileExists(ExpandConstant('{sys}\nvcuda.dll')) and
     not FileExists(ExpandConstant('{app}\onnxruntime_providers_cuda.dll')) then
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
      'このPCには NVIDIA のGPUがあります。' +
      'GPU追加パック（CoordPick_GPU_{#AppVersion}.exe）も入れると、文字の読み取り（OCR）が速くなります。' +
      '入れなくてもCPUで動きます（結果は同じです）。';
end;
