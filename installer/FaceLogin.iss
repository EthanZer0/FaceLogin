#ifndef SourceDir
  #define SourceDir "..\out\build\bin\Release"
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
OutputBaseFilename=FaceLogin3Setup
SignTool=FaceLoginSign
SignedUninstaller=yes
#else
OutputBaseFilename=FaceLogin3Setup-dev-unsigned
#endif
LicenseFile=..\models\MODEL_TERMS.txt
#endif
AppVersion=3.0.0
DisableDirPage=yes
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
[CustomMessages]
english.OpenConsole=Open FaceLogin
chinese.OpenConsole=打开 FaceLogin
korean.OpenConsole=FaceLogin 열기
english.ServiceFailed=Service installation failed. Use Windows password/PIN and check the service status.
chinese.ServiceFailed=服务安装失败。请使用 Windows 密码或 PIN，并检查服务状态。
korean.ServiceFailed=서비스 설치 실패. Windows 암호/PIN을 사용하고 서비스 상태를 확인하세요.
english.ModelSetup=Both models are installed. Enroll a face, then use Deploy and enable in Diagnostics. This development installer does not enable face login automatically.
chinese.ModelSetup=两套模型已安装。录入人脸后，在“诊断与日志”中点击“部署并启用”。此开发安装包不会自动启用人脸登录。
korean.ModelSetup=두 모델이 설치되었습니다. 얼굴 등록 후 진단에서 배포 및 활성화를 실행하세요. 개발 설치 프로그램은 얼굴 로그인을 자동 활성화하지 않습니다.
english.ModelFailed=Bundled model verification failed. Installation could not complete.
chinese.ModelFailed=内置模型完整性校验失败，安装未完成。
korean.ModelFailed=내장 모델 무결성 확인에 실패하여 설치를 완료하지 못했습니다.
english.PrepareFailed=Unable to stop the FaceLogin service for this update. Close camera activity and retry.
chinese.PrepareFailed=无法停止 FaceLogin 服务以进行更新。请结束摄像头操作后重试。
korean.PrepareFailed=업데이트를 위해 FaceLogin 서비스를 중지할 수 없습니다. 카메라 작업을 종료한 후 다시 시도하세요.
english.UninstallFailed=Could not stop/unregister FaceLogin. Uninstall was cancelled to preserve recovery files.
chinese.UninstallFailed=无法停止或注销 FaceLogin。卸载已取消，恢复文件已保留。
korean.UninstallFailed=FaceLogin 중지/등록 해제 실패. 복구 파일을 보존하기 위해 제거를 취소했습니다.
[Files]
; Keep pre-install resources before the large solid-compressed model payload.
Source: "{#SourceDir}\FaceLoginDeploy.exe"; DestName: "FaceLoginDeployPreinstall.exe"; Flags: dontcopy
Source: "{#SourceDir}\msvcp140*.dll"; Flags: dontcopy
Source: "{#SourceDir}\vcruntime140*.dll"; Flags: dontcopy
Source: "{#SourceDir}\concrt140.dll"; Flags: dontcopy
#ifndef ModelsVerification
Source: "{#SourceDir}\FaceLogin*.exe"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "{#SourceDir}\FaceLoginCredentialProvider.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "{#SourceDir}\onnxruntime.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "{#SourceDir}\onnxruntime_providers_shared.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "{#SourceDir}\msvcp140*.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "{#SourceDir}\vcruntime140*.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "{#SourceDir}\concrt140.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "{#SourceDir}\web\*"; DestDir: "{app}\web"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourceDir}\locales\*"; DestDir: "{app}\locales"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\THIRD_PARTY.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\models\MODEL_TERMS.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\notices\*"; DestDir: "{app}\notices"; Flags: ignoreversion recursesubdirs createallsubdirs
#endif
#include "..\.deps\bundled-models\bundled-files.iss"
[InstallDelete]
Type: files; Name: "{app}\bundled-models\buffalo_l\facenox-128-quantized.onnx"
Type: files; Name: "{app}\bundled-models\antelopev2\facenox-128-quantized.onnx"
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
Filename: "{app}\FaceLoginConsole.exe"; Description: "{cm:OpenConsole}"; Flags: postinstall nowait skipifsilent runasoriginaluser
#endif
[Code]
var
  HelperReady, Prepared, ServiceWasRunning, InstallComplete: Boolean;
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
function PrepareToInstall(var NeedsRestart: Boolean): String;
var Code: Integer;
begin
  Result := '';
#ifndef ModelsVerification
  if not Prepared then begin
    if not TemporaryDeploy('prepare-upgrade', Code) then Result := CustomMessage('PrepareFailed')
    else if (Code <> 0) and (Code <> 10) then Result := CustomMessage('PrepareFailed')
    else begin
      ServiceWasRunning := Code = 10;
      Prepared := True;
    end;
  end;
#endif
end;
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
    if not Deploy('verify-bundled-models') then RaiseException(CustomMessage('ModelFailed'));
    if not Deploy('install') then RaiseException(CustomMessage('ServiceFailed'));
    if not WizardSilent then MsgBox(CustomMessage('ModelSetup'), mbInformation, MB_OK);
#endif
    InstallComplete := True;
  end;
end;
procedure DeinitializeSetup;
var Code: Integer;
begin
#ifndef ModelsVerification
  if Prepared and ServiceWasRunning and not InstallComplete then begin
    if not TemporaryDeploy('resume-service', Code) then Log('Unable to resume service after interrupted setup')
    else if Code <> 0 then Log('Service resume returned an error');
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
