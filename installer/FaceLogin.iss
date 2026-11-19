#ifndef SourceDir
  #define SourceDir "..\out\build\bin\Release"
#endif
#ifndef ProductVersion
  #define ProductVersion "3.0.0"
#endif
#ifndef ModelBaseUrl
  #define ModelBaseUrl ""
#endif
#ifndef BuffaloPackHash
  #define BuffaloPackHash ""
  #define BuffaloPackSize "0"
#endif
#ifndef AntelopePackHash
  #define AntelopePackHash ""
  #define AntelopePackSize "0"
#endif
[Setup]
#ifdef ModelsVerification
AppId=FaceLogin3-Model-Payload-Verification
AppName=FaceLogin model payload verification
DefaultDirName={tmp}\FaceLogin-model-verification
PrivilegesRequired=lowest
Uninstallable=no
OutputDir=..\out
OutputBaseFilename=FaceLoginModels-verify
#else
AppId={{CA82F593-3B1A-4F3E-B5E0-626A30300002}
AppName=FaceLogin 3
DefaultDirName={autopf}\FaceLogin3
PrivilegesRequired=admin
OutputDir=..\dist
#ifdef SigningEnabled
#ifdef WithBundledModels
OutputBaseFilename=FaceLogin3Setup-full
#else
OutputBaseFilename=FaceLogin3Setup
#endif
SignTool=FaceLoginSign
SignedUninstaller=yes
#else
#ifdef WithBundledModels
OutputBaseFilename=FaceLogin3Setup-full-dev-unsigned
#else
OutputBaseFilename=FaceLogin3Setup-lite-dev-unsigned
#endif
#endif
DisableWelcomePage=no
SetupIconFile=..\resources\facelogin.ico
WizardImageFile=branding\wizard-panel.png
WizardImageBackColor=$3A432A
WizardSmallImageFile=branding\wizard-mark.png
WizardSmallImageBackColor=$F4F7F2
LicenseFile=..\models\MODEL_TERMS.txt
#endif
AppVersion={#ProductVersion}
#ifdef ModelsVerification
DisableDirPage=yes
#else
DisableDirPage=no
UsePreviousAppDir=yes
SetupMutex=Global\FaceLogin3.Setup
ArchiveExtraction=full
#endif
DefaultGroupName=FaceLogin 3
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19044
Compression=lzma2/normal
LZMADictionarySize=8192
SolidCompression=yes
MergeDuplicateFiles=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
UninstallDisplayIcon={app}\FaceLoginConsole.exe
[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "chinese"; MessagesFile: "ChineseSimplified.isl"
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"
#ifndef ModelsVerification
[Messages]
english.WelcomeLabel1=FaceLogin 3 Setup
chinese.WelcomeLabel1=FaceLogin 3 安装向导
korean.WelcomeLabel1=FaceLogin 3 설치 마법사
#ifdef WithBundledModels
english.WelcomeLabel2=Version {#ProductVersion} · Offline installer%n%nIncludes the standard and high-accuracy recognition models. You can complete setup offline.
chinese.WelcomeLabel2=版本 {#ProductVersion} · 离线完整安装包%n%n内置标准模型和高精度模型，支持离线安装。
korean.WelcomeLabel2=버전 {#ProductVersion} · 오프라인 설치%n%n표준 모델과 고정밀 모델이 포함되어 있습니다. 인터넷 연결 없이 설치할 수 있습니다.
#else
english.WelcomeLabel2=Version {#ProductVersion} · Lightweight installer%n%nSetup uses an installed model when available. If a model is needed, you can select a package during setup.
chinese.WelcomeLabel2=版本 {#ProductVersion} · 轻量安装包%n%n安装向导会优先使用本机可用的模型，需要时会引导你选择模型包。
korean.WelcomeLabel2=버전 {#ProductVersion} · 경량 설치%n%n사용할 수 있는 모델이 있으면 재사용합니다. 필요한 경우 설치 중에 모델 패키지를 선택할 수 있습니다.
#endif
#endif
[CustomMessages]
english.OpenConsole=Open FaceLogin Console
chinese.OpenConsole=打开 FaceLogin 控制台
korean.OpenConsole=FaceLogin 콘솔 열기
english.ServiceFailed=Service installation failed. Use Windows password/PIN and check the service status.
chinese.ServiceFailed=服务安装失败。请使用 Windows 密码或 PIN，并检查服务状态。
korean.ServiceFailed=서비스 설치 실패. Windows 암호/PIN을 사용하고 서비스 상태를 확인하세요.
english.ModelFailed=Bundled model verification failed. Installation could not complete.
chinese.ModelFailed=内置模型完整性校验失败，安装未完成。
korean.ModelFailed=내장 모델 무결성 확인에 실패하여 설치를 완료하지 못했습니다.
english.PrepareFailed=Unable to stop the FaceLogin service for this update. Close camera activity and retry.
chinese.PrepareFailed=无法停止 FaceLogin 服务以进行更新。请结束摄像头操作后重试。
korean.PrepareFailed=업데이트를 위해 FaceLogin 서비스를 중지할 수 없습니다. 카메라 작업을 종료한 후 다시 시도하세요.
english.UninstallFailed=Could not stop/unregister FaceLogin. Uninstall was cancelled to preserve recovery files.
chinese.UninstallFailed=无法停止或注销 FaceLogin。卸载已取消，恢复文件已保留。
korean.UninstallFailed=FaceLogin 중지/등록 해제 실패. 복구 파일을 보존하기 위해 제거를 취소했습니다.

english.TargetInvalid=Choose a dedicated protected folder on a local NTFS drive. If this is an upgrade, check that it points to the installed FaceLogin 3.
chinese.TargetInvalid=请选择本机 NTFS 磁盘上受保护的专用目录。升级时请确认已定位现有 FaceLogin 3。
korean.TargetInvalid=로컬 NTFS 드라이브의 보호된 전용 폴더를 선택하세요. 업그레이드 시 기존 FaceLogin 3 경로를 확인하세요.
english.MoveInstall=Move the existing installation to a new folder
chinese.MoveInstall=将现有安装迁移到新目录
korean.MoveInstall=기존 설치를 새 폴더로 이동
english.ModelTitle=Prepare a recognition model
chinese.ModelTitle=准备识别模型
korean.ModelTitle=인식 모델 준비
english.ModelDescription=Choose a verified package for %1 to continue to installation.
chinese.ModelDescription=需要准备 %1 模型。验证通过后即可继续安装。
korean.ModelDescription=설치를 계속하려면 검증된 %1 패키지를 선택하세요.
english.ModelLocal=Choose a local FaceLogin model package
chinese.ModelLocal=选择本地 FaceLogin 模型包
korean.ModelLocal=로컬 FaceLogin 모델 패키지 선택
english.ModelDownload=Download model (%1 MiB)
chinese.ModelDownload=下载模型（%1 MiB）
korean.ModelDownload=모델 다운로드 (%1 MiB)
english.ModelPrepareFailed=The package is missing, damaged, or does not match the required release. Choose a verified FaceLogin package or retry the download.
chinese.ModelPrepareFailed=模型包缺失、已损坏或与所需发布版本不匹配。请选择经过验证的 FaceLogin 模型包，或重新下载。
korean.ModelPrepareFailed=패키지가 없거나 손상되었거나 필요한 버전과 일치하지 않습니다. 검증된 패키지를 선택하거나 다운로드를 다시 시도하세요.
english.ModelRepairNotice=If the replacement weights use a different compatibility ID, existing faces may require reenrollment. Continue?
chinese.ModelRepairNotice=如果替换权重的兼容标识不同，已有档案可能需要重新录入。是否继续？
korean.ModelRepairNotice=교체 가중치의 호환 ID가 다르면 얼굴을 다시 등록해야 할 수 있습니다. 계속하시겠습니까?
english.RestartRequired=Windows is still using the FaceLogin login component. Restart Windows, sign in, then run this installer again.
chinese.RestartRequired=Windows 仍在使用 FaceLogin 登录组件。请重启 Windows、登录后重新运行安装器。
korean.RestartRequired=Windows가 FaceLogin 로그인 구성 요소를 사용 중입니다. Windows를 다시 시작하고 로그인한 뒤 설치 프로그램을 다시 실행하세요.
english.RollbackFailed=Setup could not restore the previous installation. Use Windows password or PIN to sign in. The recovery files have been preserved.
chinese.RollbackFailed=安装器未能恢复上一次安装。请使用 Windows 密码或 PIN 登录，恢复文件已保留。
korean.RollbackFailed=설치 프로그램이 이전 설치를 복원하지 못했습니다. Windows 암호 또는 PIN을 사용해 로그인하세요. 복구 파일은 보존되었습니다.
english.PathWritable=%1 permits non-administrators to change, move or delete an installation path component.
english.PathOwner=%1 is owned by an account outside the protected installation boundary.
english.PathParent=The parent folder %1 does not exist. Choose an existing protected parent folder.
english.PathRedirect=%1 is a symbolic link or another kind of folder redirect.
english.PathVolume=%1 is not a local fixed NTFS volume.
english.PathAccess=Setup could not validate the permissions of %1.
english.PathChoice=Use the verified folder %1 instead?
english.LocateMoved=Locate the existing installation after a move or rename
english.ConfirmRepair=Repair the registered FaceLogin location to %1 before continuing?
english.RepairFailed=Setup could not verify or repair the relocated installation. Restore the original folder name or use a verified matching installation.
chinese.PathWritable=%1 的权限允许普通用户修改、移动或删除安装路径中的目录。
chinese.PathOwner=%1 的所有者不在受保护的安装权限范围内。
chinese.PathParent=上级目录 %1 不存在。请选择已有的受保护上级目录。
chinese.PathRedirect=%1 是符号链接或其他目录重定向。
chinese.PathVolume=%1 不是本机 NTFS 固定磁盘。
chinese.PathAccess=安装器无法验证 %1 的权限。
chinese.PathChoice=是否改用已通过预检的目录 %1？
chinese.LocateMoved=定位已改名或移动的原安装
chinese.ConfirmRepair=是否将 FaceLogin 的注册路径修复为 %1，再继续安装？
chinese.RepairFailed=安装器未能验证或修复已移动的安装。请恢复原目录名，或使用匹配的安装版本。
korean.PathWritable=%1의 권한으로 일반 사용자가 설치 경로의 폴더를 수정하거나 이동 또는 삭제할 수 있습니다.
korean.PathOwner=%1의 소유자가 보호된 설치 권한 범위에 속하지 않습니다.
korean.PathParent=상위 폴더 %1이 없습니다. 보호된 기존 상위 폴더를 선택하세요.
korean.PathRedirect=%1은 심볼릭 링크 또는 다른 유형의 폴더 리디렉션입니다.
korean.PathVolume=%1은 로컬 고정 NTFS 볼륨이 아닙니다.
korean.PathAccess=설치 프로그램이 %1의 권한을 확인하지 못했습니다.
korean.PathChoice=검사된 폴더 %1을 사용하시겠습니까?
korean.LocateMoved=이동하거나 이름이 변경된 기존 설치 찾기
korean.ConfirmRepair=FaceLogin의 등록 경로를 %1로 복구하고 계속하시겠습니까?
korean.RepairFailed=이동된 설치를 확인하거나 복구하지 못했습니다. 원래 폴더 이름을 복원하거나 일치하는 설치 버전을 사용하세요.
[Files]
; Keep pre-install resources before the large solid-compressed model payload.
Source: "{#SourceDir}\FaceLoginDeploy.exe"; DestName: "FaceLoginDeployPreinstall.exe"; Flags: dontcopy
Source: "{#SourceDir}\msvcp140*.dll"; Flags: dontcopy
Source: "{#SourceDir}\vcruntime140*.dll"; Flags: dontcopy
Source: "{#SourceDir}\concrt140.dll"; Flags: dontcopy
#ifndef ModelsVerification
Source: "{#SourceDir}\FaceLogin*.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\FaceLoginCredentialProvider.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\onnxruntime.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\onnxruntime_providers_shared.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\msvcp140*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\vcruntime140*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\concrt140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\web\*"; DestDir: "{app}\web"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourceDir}\locales\*"; DestDir: "{app}\locales"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\THIRD_PARTY.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\models\MODEL_TERMS.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\notices\*"; DestDir: "{app}\notices"; Flags: ignoreversion recursesubdirs createallsubdirs
#endif
#if Defined(WithBundledModels) || Defined(ModelsVerification)
#include "..\.deps\bundled-models\bundled-files.iss"
#endif
[InstallDelete]
#ifndef ModelsVerification
; Hashed Vite assets are not overwritten by name; remove the old bundle on upgrade
; so removed UI strings cannot remain in stale files.
Type: filesandordirs; Name: "{app}\web"
#endif
#ifndef ModelsVerification
[Icons]
Name: "{group}\FaceLogin 3"; Filename: "{app}\FaceLoginConsole.exe"
Name: "{group}\Recover Windows sign-in"; Filename: "{app}\FaceLoginDeploy.exe"; Parameters: "recover"; Flags: runminimized
[Run]
Filename: "{app}\FaceLoginConsole.exe"; Parameters: "--setup"; Description: "{cm:OpenConsole}"; Flags: postinstall nowait skipifsilent runasoriginaluser
#endif
[Code]
var
  HelperReady, Prepared, InstallComplete: Boolean;
function TemporaryDeploy(Arguments: String; var Code: Integer): Boolean;
begin
  if not HelperReady then begin
    ExtractTemporaryFile('FaceLoginDeployPreinstall.exe');
    ExtractTemporaryFiles('{tmp}\msvcp140*.dll');
    ExtractTemporaryFiles('{tmp}\vcruntime140*.dll');
    ExtractTemporaryFile('concrt140.dll');
    HelperReady := True;
  end;
  Result := Exec(ExpandConstant('{tmp}\FaceLoginDeployPreinstall.exe'), Arguments, '', SW_HIDE, ewWaitUntilTerminated, Code);
end;
function Deploy(Arguments: String): Boolean;
var Code: Integer;
begin
  Result := Exec(ExpandConstant('{app}\FaceLoginDeploy.exe'), Arguments, '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0);
end;

#ifndef ModelsVerification
const
  InstallRecord = 'SOFTWARE\FaceLogin3\Installation';
  PreviousInnoRecord = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{CA82F593-3B1A-4F3E-B5E0-626A30300002}_is1';
#ifdef WithBundledModels
  PayloadKind = 'full';
#else
  PayloadKind = 'light';
#endif
var
  PreviousRoot, SelectedModel, PreparedModel, InspectedPath: String;
  ModelPage: TInputFileWizardPage;
  DownloadPage: TDownloadWizardPage;
  DownloadButton: TNewButton;
  MoveBox: TNewCheckBox;
  NeedModel, PreviousMissing: Boolean;
  DirectoryFailure: String;
  ArchiveAttempt: Integer;

procedure DirectoryModeChanged(Sender: TObject);
begin
  if PreviousRoot = '' then exit;
  WizardForm.DirEdit.Enabled := MoveBox.Checked;
  WizardForm.DirBrowseButton.Enabled := MoveBox.Checked;
  if not MoveBox.Checked then WizardForm.DirEdit.Text := PreviousRoot;
end;

function ModelHash: String;
begin
  if SelectedModel = 'antelopev2' then Result := '{#AntelopePackHash}'
  else Result := '{#BuffaloPackHash}';
end;

function ModelLength: String;
begin
  if SelectedModel = 'antelopev2' then Result := '{#AntelopePackSize}'
  else Result := '{#BuffaloPackSize}';
end;

function PrepareModelArchive(const Source: String): Boolean;
var Code: Integer; LocalArchive, Destination: String;
begin
  Result := False;
  PreparedModel := '';
  if (Source = '') or (ModelHash = '') or not FileExists(Source) then exit;
  ArchiveAttempt := ArchiveAttempt + 1;
  Destination := ExpandConstant('{tmp}\model-') + IntToStr(ArchiveAttempt);
  LocalArchive := Destination + '.zip';
  try
    try
      if not CopyFile(Source, LocalArchive, True) then exit;
      if CompareText(GetSHA256OfFile(LocalArchive), ModelHash) <> 0 then exit;
      if not ForceDirectories(Destination) then exit;
      ExtractArchive(LocalArchive, Destination, '', True, nil);
      if not TemporaryDeploy('check-model-pack ' + AddQuotes(Destination) + ' ' + SelectedModel, Code) then exit;
      if Code <> 0 then exit;
      PreparedModel := Destination;
      Result := True;
    except
      Log('Model archive verification failed: ' + GetExceptionMessage);
    end;
  finally
    DeleteFile(LocalArchive);
  end;
end;

procedure DownloadModel(Sender: TObject);
var Name: String;
begin
  if ('{#ModelBaseUrl}' = '') or (ModelHash = '') or not NeedModel then exit;
  Name := SelectedModel + '-facelogin-model.zip';
  DownloadPage.Clear;
  DownloadPage.Add('{#ModelBaseUrl}/' + Name, Name, ModelHash);
  DownloadPage.Show;
  try
    try
      DownloadPage.Download;
      ModelPage.Values[0] := ExpandConstant('{tmp}\') + Name;
    except
      if not DownloadPage.AbortedByUser then
        SuppressibleMsgBox(CustomMessage('ModelPrepareFailed'), mbError, MB_OK, IDOK);
    end;
  finally
    DownloadPage.Hide;
  end;
end;

procedure InitializeWizard;
var Requested, OfflinePack: String;
begin
  if not HighContrastActive then begin
    WizardForm.MainPanel.Color := $F4F7F2;
    WizardForm.PageNameLabel.Font.Color := $273D25;
    WizardForm.WelcomeLabel1.Font.Color := $273D25;
    WizardForm.FinishedHeadingLabel.Font.Color := $273D25;
  end;
  if not RegQueryStringValue(HKLM64, InstallRecord, 'InstallDir', PreviousRoot) then
    RegQueryStringValue(HKLM64, PreviousInnoRecord, 'InstallLocation', PreviousRoot);
  PreviousRoot := RemoveBackslashUnlessRoot(PreviousRoot);
  Requested := ExpandConstant('{param:DIR|}');
  if PreviousRoot <> '' then begin
    MoveBox := TNewCheckBox.Create(WizardForm);
    MoveBox.Parent := WizardForm.SelectDirPage;
    MoveBox.Left := WizardForm.DirEdit.Left;
    MoveBox.Top := WizardForm.DirEdit.Top + WizardForm.DirEdit.Height + ScaleY(12);
    MoveBox.Width := WizardForm.DirEdit.Width;
    PreviousMissing := not DirExists(PreviousRoot);
    if PreviousMissing then MoveBox.Caption := CustomMessage('LocateMoved')
    else MoveBox.Caption := CustomMessage('MoveInstall');
    MoveBox.Checked := ExpandConstant('{param:MIGRATE|0}') = '1';
    MoveBox.OnClick := @DirectoryModeChanged;
    if MoveBox.Checked and (Requested <> '') then WizardForm.DirEdit.Text := Requested
    else WizardForm.DirEdit.Text := PreviousRoot;
    DirectoryModeChanged(nil);
  end;
  ModelPage := CreateInputFilePage(wpSelectDir, CustomMessage('ModelTitle'), '', '');
  ModelPage.Add(CustomMessage('ModelLocal'), 'FaceLogin model package (*.zip)|*.zip', '.zip');
  OfflinePack := ExpandConstant('{param:MODELPACK|}');
  if OfflinePack <> '' then ModelPage.Values[0] := OfflinePack;
  DownloadPage := CreateDownloadPage(CustomMessage('ModelTitle'), SetupMessage(msgPreparingDesc), nil);
  DownloadButton := TNewButton.Create(WizardForm);
  DownloadButton.Parent := ModelPage.Surface;
  DownloadButton.Left := 0;
  DownloadButton.Top := ModelPage.Edits[0].Top + ModelPage.Edits[0].Height + ScaleY(12);
  DownloadButton.Width := ScaleX(228);
  DownloadButton.Height := WizardForm.NextButton.Height;
  DownloadButton.OnClick := @DownloadModel;
  DownloadButton.Visible := False;
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = ModelPage.ID) and not NeedModel;
end;

function InspectModels: Boolean;
var Code: Integer; Id: AnsiString; Report, Diagnostic, MessageKey: String; Issues: TArrayOfString;
begin
  Result := False;
  NeedModel := False;
  SelectedModel := '';
  PreparedModel := '';
  InspectedPath := '';
  DirectoryFailure := CustomMessage('TargetInvalid');
  Report := ExpandConstant('{tmp}selected-model.txt');
  Diagnostic := ExpandConstant('{tmp}directory-issue.txt');
  DeleteFile(Diagnostic);
  DeleteFile(Report);
  if not TemporaryDeploy('inspect-install ' + AddQuotes(WizardDirValue) + ' "' + PreviousRoot + '" ' +
                          AddQuotes(Report) + ' ' + AddQuotes(Diagnostic), Code) then exit;
  if (Code <> 0) and (Code <> 20) then begin
    if LoadStringsFromFile(Diagnostic, Issues) and (GetArrayLength(Issues) >= 2) then begin
      MessageKey := '';
      if Issues[0] = 'writable' then MessageKey := 'PathWritable'
      else if Issues[0] = 'owner' then MessageKey := 'PathOwner'
      else if Issues[0] = 'parent' then MessageKey := 'PathParent'
      else if Issues[0] = 'redirect' then MessageKey := 'PathRedirect'
      else if Issues[0] = 'volume' then MessageKey := 'PathVolume'
      else if Issues[0] = 'access' then MessageKey := 'PathAccess';
      if MessageKey <> '' then DirectoryFailure := FmtMessage(CustomMessage(MessageKey), [Issues[1]]);
    end;
    Log('FaceLogin path preflight stopped: ' + DirectoryFailure);
    exit;
  end;
  if not LoadStringFromFile(Report, Id) then exit;
  SelectedModel := String(Id);
  if (SelectedModel <> 'buffalo_l') and (SelectedModel <> 'antelopev2') then exit;
  InspectedPath := WizardDirValue;
#ifndef WithBundledModels
  NeedModel := Code = 20;
#endif
  if NeedModel then begin
    ModelPage.Description := FmtMessage(CustomMessage('ModelDescription'), [SelectedModel]);
    DownloadButton.Caption := FmtMessage(CustomMessage('ModelDownload'), [ModelLength]);
    DownloadButton.Visible := ('{#ModelBaseUrl}' <> '') and (ModelHash <> '');
    if (ModelPage.Values[0] = '') and
       FileExists(ExpandConstant('{src}\') + SelectedModel + '-facelogin-model.zip') then
      ModelPage.Values[0] := ExpandConstant('{src}\') + SelectedModel + '-facelogin-model.zip';
  end;
  Result := True;
end;


function VerifiedSuggestion: String;
var Candidate, Volume, Report: String; Code: Integer;
begin
  Result := '';
  if PreviousRoot <> '' then exit;
  Volume := Copy(WizardDirValue, 1, 2);
  Candidate := ExpandConstant('{autopf}\FaceLogin3');
  if (Length(Volume) = 2) and (Copy(Volume, 2, 1) = ':') then
    Candidate := Volume + '\FaceLogin3';
  Report := ExpandConstant('{tmp}\suggested-model.txt');
  if (CompareText(Candidate, WizardDirValue) <> 0) and
     TemporaryDeploy('inspect-install ' + AddQuotes(Candidate) + ' "" ' + AddQuotes(Report), Code) and
     ((Code = 0) or (Code = 20)) then begin
    Result := Candidate;
    exit;
  end;
  Candidate := ExpandConstant('{autopf}\FaceLogin3');
  if (CompareText(Candidate, WizardDirValue) <> 0) and
     TemporaryDeploy('inspect-install ' + AddQuotes(Candidate) + ' "" ' + AddQuotes(Report), Code) and
     ((Code = 0) or (Code = 20)) then
    Result := Candidate;
end;

function RepairMovedSelection: Boolean;
var Code: Integer;
begin
  Result := True;
  if not PreviousMissing then exit;
  Result := False;
  if (MoveBox = nil) or not MoveBox.Checked or (CompareText(WizardDirValue, PreviousRoot) = 0) then begin
    SuppressibleMsgBox(CustomMessage('RepairFailed'), mbError, MB_OK, IDOK);
    exit;
  end;
  if SuppressibleMsgBox(FmtMessage(CustomMessage('ConfirmRepair'), [WizardDirValue]),
                        mbConfirmation, MB_YESNO, IDNO) <> IDYES then exit;
  if not TemporaryDeploy('repair-path ' + AddQuotes(WizardDirValue), Code) then Code := 1;
  if (Code <> 0) and (Code <> 27) then begin
    SuppressibleMsgBox(CustomMessage('RepairFailed'), mbError, MB_OK, IDOK);
    exit;
  end;
  PreviousRoot := WizardDirValue;
  PreviousMissing := False;
  MoveBox.Caption := CustomMessage('MoveInstall');
  MoveBox.Checked := False;
  DirectoryModeChanged(nil);
  Result := True;
end;

function NextButtonClick(PageID: Integer): Boolean;
var Suggestion: String;
begin
  Result := True;
  if PageID = wpSelectDir then begin
    Result := RepairMovedSelection;
    if not Result then exit;
    Result := InspectModels;
    if not Result then begin
      Suggestion := VerifiedSuggestion;
      if Suggestion = '' then
        SuppressibleMsgBox(DirectoryFailure, mbError, MB_OK, IDOK)
      else if SuppressibleMsgBox(DirectoryFailure + #13#10#13#10 +
                    FmtMessage(CustomMessage('PathChoice'), [Suggestion]), mbConfirmation, MB_YESNO, IDNO) = IDYES then begin
        WizardForm.DirEdit.Text := Suggestion;
        Result := InspectModels;
        if not Result then SuppressibleMsgBox(DirectoryFailure, mbError, MB_OK, IDOK);
      end;
    end;
  end else if PageID = ModelPage.ID then begin
    Result := PrepareModelArchive(ModelPage.Values[0]);
    if not Result then
      SuppressibleMsgBox(CustomMessage('ModelPrepareFailed'), mbError, MB_OK, IDOK)
    else if PreviousRoot <> '' then
      Result := SuppressibleMsgBox(CustomMessage('ModelRepairNotice'), mbConfirmation, MB_YESNO, IDNO) = IDYES;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var Code: Integer;
begin
  Result := '';
  if (InspectedPath <> WizardDirValue) and not InspectModels then begin
    Result := DirectoryFailure;
    exit;
  end;
  if NeedModel and (PreparedModel = '') then begin
    Result := CustomMessage('ModelPrepareFailed');
    exit;
  end;
  Prepared := True;
  if not TemporaryDeploy('prepare-install ' + AddQuotes(WizardDirValue) + ' "' + PreviousRoot +
                          '" "' + PreparedModel + '" ' + PayloadKind, Code) then
    Result := CustomMessage('PrepareFailed')
  else if Code = 26 then begin
    Result := CustomMessage('RestartRequired');
    NeedsRestart := True;
  end else if Code <> 0 then Result := CustomMessage('PrepareFailed');
end;
#endif

procedure CurStepChanged(CurStep: TSetupStep);
#ifdef ModelsVerification
var Code: Integer;
#endif
begin
  if CurStep = ssPostInstall then begin
#ifdef ModelsVerification
    if not TemporaryDeploy('verify-bundled-models "' + ExpandConstant('{app}\bundled-models') + '"', Code) then RaiseException(CustomMessage('ModelFailed'));
    if Code <> 0 then RaiseException(CustomMessage('ModelFailed'));
#else
    if not Deploy('complete-install {#ProductVersion} ' + PayloadKind) then RaiseException(CustomMessage('ServiceFailed'));
#endif
    InstallComplete := True;
  end;
end;

procedure DeinitializeSetup;
var Code: Integer;
begin
#ifndef ModelsVerification
  if Prepared and not InstallComplete then begin
    if not TemporaryDeploy('rollback-install ' + AddQuotes(WizardDirValue), Code) then Code := 1;
    if Code <> 0 then begin
      Log('Unable to restore interrupted installation: ' + IntToStr(Code));
      SuppressibleMsgBox(CustomMessage('RollbackFailed'), mbError, MB_OK, IDOK);
    end;
  end;
#endif
end;
#ifndef ModelsVerification
function InitializeUninstall(): Boolean;
begin
  Result := Deploy('uninstall');
  if not Result then MsgBox(CustomMessage('UninstallFailed'), mbError, MB_OK);
end;
#endif
