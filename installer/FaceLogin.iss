#ifndef SourceDir
  #define SourceDir "..\out\build\bin\Release"
#endif
[Setup]
AppId={{CA82F593-3B1A-4F3E-B5E0-626A30300002}
AppName=FaceLogin 3
AppVersion=3.0.0
DefaultDirName={autopf}\FaceLogin3
DisableDirPage=yes
DefaultGroupName=FaceLogin 3
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19044
OutputDir=..\dist
#ifdef SigningEnabled
OutputBaseFilename=FaceLogin3Setup
SignTool=FaceLoginSign
SignedUninstaller=yes
#else
OutputBaseFilename=FaceLogin3Setup-dev-unsigned
#endif
Compression=lzma2
SolidCompression=yes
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
english.ServiceFailed=Service installation failed. Check Windows Code Integrity events and use Windows password/PIN.
chinese.ServiceFailed=服务安装失败。请检查 Windows 代码完整性事件，并使用系统密码或 PIN 登录。
korean.ServiceFailed=서비스 설치 실패. Windows 코드 무결성 이벤트를 확인하고 Windows 암호/PIN으로 로그인하세요.
english.ModelSetup=Import a model pack and run FaceLoginDeploy enable after testing. The Windows login component is not enabled automatically in this development build.
chinese.ModelSetup=请导入模型包，测试后运行 FaceLoginDeploy enable。此开发版不会自动启用 Windows 登录组件。
korean.ModelSetup=모델 팩을 가져오고 테스트 후 FaceLoginDeploy enable을 실행하세요. 이 개발 빌드는 Windows 로그인 구성 요소를 자동 활성화하지 않습니다.
english.UninstallFailed=Could not stop/unregister FaceLogin. Uninstall was cancelled to preserve recovery files.
chinese.UninstallFailed=无法停止或注销 FaceLogin。卸载已取消，恢复文件已保留。
korean.UninstallFailed=FaceLogin 중지/등록 해제 실패. 복구 파일을 보존하기 위해 제거를 취소했습니다.
[Files]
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
Source: "..\dist\notices\*"; DestDir: "{app}\notices"; Flags: ignoreversion recursesubdirs createallsubdirs
[Icons]
Name: "{group}\FaceLogin 3"; Filename: "{app}\FaceLoginConsole.exe"
Name: "{group}\Recover Windows sign-in"; Filename: "{app}\FaceLoginDeploy.exe"; Parameters: "recover"; Flags: runminimized
[Run]
Filename: "{app}\FaceLoginConsole.exe"; Description: "{cm:OpenConsole}"; Flags: postinstall nowait skipifsilent runasoriginaluser
[Code]
function Deploy(Arguments: String): Boolean;
var Code: Integer;
begin
  Result := Exec(ExpandConstant('{app}\FaceLoginDeploy.exe'), Arguments, '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0);
end;
procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then begin
    if not Deploy('install') then begin
      Deploy('recover');
      RaiseException(CustomMessage('ServiceFailed'));
    end;
    MsgBox(CustomMessage('ModelSetup'), mbInformation, MB_OK);
  end;
end;
function InitializeUninstall(): Boolean;
begin
  Result := Deploy('uninstall');
  if not Result then MsgBox(CustomMessage('UninstallFailed'), mbError, MB_OK);
end;
