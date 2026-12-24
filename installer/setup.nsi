; Per-user installer. Needs no administrator rights.
Unicode true
!include "MUI2.nsh"
!ifndef VERSION
  !define VERSION "0.0.0"
!endif
!define UNKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\DesktopFolders"
Name "Desktop Folders"
OutFile "..\build\DesktopFolders-Setup.exe"
RequestExecutionLevel user
InstallDir "$LOCALAPPDATA\Programs\Desktop Folders"
SetCompressor /SOLID lzma
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Desktop Folders"
VIAddVersionKey "FileDescription" "Desktop Folders Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "MIT License"
!define MUI_ICON "..\src\app.ico"
!define MUI_UNICON "..\src\app.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\DesktopFolders.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start Desktop Folders now"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "..\LICENSE"
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section
  SetOutPath "$PLUGINSDIR"
  File "..\build\DesktopFolders.exe"
  ExecWait '"$PLUGINSDIR\DesktopFolders.exe" /quit' $0   ; close a running copy before replacing it
  ${If} $0 != 0
    MessageBox MB_OK|MB_ICONEXCLAMATION "Desktop Folders is still running. Right-click a folder, choose Quit, then run this installer again." /SD IDOK
    Abort
  ${EndIf}
  SetOutPath "$INSTDIR"
  File "..\build\DesktopFolders.exe"
  File "..\LICENSE"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\Desktop Folders.lnk" "$INSTDIR\DesktopFolders.exe"
  WriteRegStr HKCU "${UNKEY}" "DisplayName" "Desktop Folders"
  WriteRegStr HKCU "${UNKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNKEY}" "DisplayIcon" "$INSTDIR\DesktopFolders.exe"
  WriteRegStr HKCU "${UNKEY}" "Publisher" "Desktop Folders contributors"
  WriteRegStr HKCU "${UNKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${UNKEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNKEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  MessageBox MB_YESNO|MB_ICONQUESTION "Put the icons in your folders back on the desktop?$\n$\nChoose No to leave them in $PROFILE\DesktopFolders." /SD IDYES IDNO keep
  ExecWait '"$INSTDIR\DesktopFolders.exe" /restore' $0
  ${If} $0 != 0
    MessageBox MB_OK|MB_ICONINFORMATION "Some items could not be moved. They are safe in $PROFILE\DesktopFolders." /SD IDOK
  ${EndIf}
  keep:
  ExecWait '"$INSTDIR\DesktopFolders.exe" /quit'
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "DesktopFolders"
  DeleteRegKey HKCU "${UNKEY}"
  Delete "$SMPROGRAMS\Desktop Folders.lnk"
  Delete "$INSTDIR\DesktopFolders.exe"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
