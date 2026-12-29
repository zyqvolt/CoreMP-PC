Unicode true
Name "Core Multiplayer"
!ifdef RELEASE
  !ifndef FULL
    !define FULL
  !endif
!endif
!ifdef FULL
  OutFile "build/CoreMP-Setup-Full.exe"
!else
  OutFile "build/CoreMP-Setup.exe"
!endif
RequestExecutionLevel user
InstallDir "$LOCALAPPDATA\CoreMP"
Var GtaFolder
SetCompressor /SOLID lzma

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"
!include "../launcher/build/version.nsh"

!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Core Multiplayer"
!define MUI_ICON "../launcher/build/logo.ico"
!define MUI_UNICON "../launcher/build/logo.ico"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP "../launcher/build/installer-header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP "../launcher/build/installer-header.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP "../launcher/build/installer-welcome.bmp"
!define MUI_ABORTWARNING
!define MUI_DIRECTORYPAGE_TEXT_TOP "Select the GTA San Andreas folder containing gta_sa.exe. Core Multiplayer installs to your local app data."
!define MUI_DIRECTORYPAGE_VARIABLE $GtaFolder
!define MUI_WELCOMEPAGE_TITLE "Install Core Multiplayer"

!ifdef FULL
!if /FileExists "payload/support-files.nsh"
  !include "payload/support-files.nsh"
  !ifndef COREMP_LOCAL_SUPPORT
    !error "Restage the client support files with installer/stage-support.sh."
  !endif
!else
  !error "Stage the client support files first with installer/stage-support.sh (see README.md)."
!endif

!if /FileExists "payload/R3/samp.dll"
  !define HAVE_R3
!endif
!if /FileExists "payload/R5/samp.dll"
  !define HAVE_R5
!endif
!ifndef HAVE_R3
  !ifdef RELEASE
    !error "A release installer requires payload/R3/samp.dll."
  !endif
  !define PREVIEW
!endif
!ifndef HAVE_R5
  !ifdef RELEASE
    !error "A release installer requires payload/R5/samp.dll."
  !endif
  !ifndef PREVIEW
    !define PREVIEW
  !endif
!endif

!endif

!ifdef PREVIEW
  !define MUI_WELCOMEPAGE_TEXT "This is a packaging preview. One or both client DLLs are placeholders. Install the completed client builds before playing."
!else ifndef FULL
  !define MUI_WELCOMEPAGE_TEXT "Setup installs the Core Multiplayer launcher to your local app data.$\r$\n$\r$\nOn first start the launcher sets up the SA-MP 0.3.7-R3 and 0.3.7-R5 clients: it imports them from your SA-MP install or downloads them. 0.3.DL mode uses the official R3-1 files."
!endif

!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE VerifyGtaFolder
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

VIProductVersion "${COREMP_VERSION}.0"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductName" "Core Multiplayer"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileDescription" "Core Multiplayer Setup"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileVersion" "${COREMP_VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductVersion" "${COREMP_VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "LegalCopyright" "Core Multiplayer contributors"

Function .onInit
  SetShellVarContext current
  StrCpy $GtaFolder "$PROGRAMFILES32\Rockstar Games\GTA San Andreas"
  ${If} $INSTDIR != "$LOCALAPPDATA\CoreMP"
    StrCpy $GtaFolder "$INSTDIR"
  ${Else}
    ReadRegStr $0 HKCU "Software\CoreMP" "gta_sa_exe"
    ${If} $0 == ""
      ReadRegStr $0 HKCU "Software\SA-OL" "gta_sa_exe"
    ${EndIf}
    ${If} $0 == ""
      ReadRegStr $0 HKCU "Software\SAMP" "gta_sa_exe"
    ${EndIf}
    ${If} $0 != ""
      ${GetParent} "$0" $1
      ${If} ${FileExists} "$1\gta_sa.exe"
        StrCpy $GtaFolder "$1"
      ${EndIf}
    ${EndIf}
  ${EndIf}
  StrCpy $INSTDIR "$LOCALAPPDATA\CoreMP"
FunctionEnd

Function VerifyGtaFolder
  ${IfNot} ${FileExists} "$GtaFolder\gta_sa.exe"
    MessageBox MB_OK|MB_ICONSTOP "The selected folder does not contain gta_sa.exe." /SD IDOK
    Abort
  ${EndIf}
FunctionEnd

!macro InstallClient version available
  SetOutPath "$INSTDIR\${version}"
  !ifdef ${available}
    File "payload/${version}/samp.dll"
  !else
    SetOverwrite off
    File /oname=samp.dll "payload/client-placeholder.txt"
    SetOverwrite on
  !endif
!macroend

!macro LockClient dir
  System::Call 'kernel32::CreateFileW(w "${dir}\launch.lock", i 0x40000000, i 0, p 0, i 4, i 0x04000100, p 0) p.r9'
  ${If} $9 == -1
    MessageBox MB_OK|MB_ICONSTOP "Could not lock the CoreMP installation. Close GTA and any other CoreMP Setup window, then check folder write access." /SD IDOK
    SetErrorLevel 2
    Abort
  ${EndIf}
!macroend

!macro UnlockClient
  System::Call 'kernel32::CloseHandle(p r9)'
!macroend

!macro StopClient message
  !insertmacro UnlockClient
  MessageBox MB_OK|MB_ICONSTOP "${message}" /SD IDOK
  SetErrorLevel 2
  Abort
!macroend

Section "Core Multiplayer" Main
  SectionIn RO
  ${IfNot} ${FileExists} "$GtaFolder\gta_sa.exe"
    MessageBox MB_OK|MB_ICONSTOP "The selected folder does not contain gta_sa.exe." /SD IDOK
    SetErrorLevel 2
    Abort
  ${EndIf}

  CreateDirectory "$INSTDIR"
  !insertmacro LockClient "$INSTDIR"
  ClearErrors
  CreateDirectory "$INSTDIR\backup"
  CreateDirectory "$INSTDIR\cache"
  SetOutPath "$INSTDIR"
  File "../launcher/build/coremp.exe"
  File "../launcher/build/coremp-hook.dll"
  File "../launcher/build/WebView2Loader.dll"
  File "../launcher/build/WebView2-LICENSE.txt"
  File "../launcher/build/Twemoji-Attribution.txt"
  File "../launcher/build/Twemoji-LICENSE.txt"
  !ifdef FULL
    !insertmacro InstallSupport R3
    !insertmacro InstallSupport R5
    !insertmacro InstallClient R3 HAVE_R3
    !insertmacro InstallClient R5 HAVE_R5
  !endif
  ${If} ${Errors}
    !insertmacro StopClient "Setup could not write all files. Close GTA and the launcher, then retry."
  ${EndIf}

  Delete "$INSTDIR\Quicksand-OFL.txt"
  SetOutPath "$INSTDIR"
  ${If} ${AtMostWin8.1}
    DetailPrint "Preparing Microsoft WebView2 109"
    ClearErrors
    ExecWait '"$INSTDIR\coremp.exe" --prepare-webview' $0
    ${If} ${Errors}
    ${OrIf} $0 != 0
      !insertmacro StopClient "Setup could not prepare WebView2 109. Check the download and run setup again."
    ${EndIf}
  ${EndIf}
  WriteUninstaller "$OUTDIR\Uninstall.exe"
  CreateDirectory "$SMPROGRAMS\Core Multiplayer"
  CreateShortCut "$SMPROGRAMS\Core Multiplayer\Core Multiplayer.lnk" "$OUTDIR\coremp.exe"
  CreateShortCut "$SMPROGRAMS\Core Multiplayer\Uninstall.lnk" "$OUTDIR\Uninstall.exe"
  CreateShortCut "$DESKTOP\Core Multiplayer.lnk" "$OUTDIR\coremp.exe"
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'

  WriteRegStr HKCU "Software\CoreMP" "gta_sa_exe" "$GtaFolder\gta_sa.exe"
  WriteRegStr HKCU "Software\SAMP" "gta_sa_exe" "$GtaFolder\gta_sa.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "Core Multiplayer"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${COREMP_VERSION}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$OUTDIR\coremp.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$OUTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$OUTDIR\Uninstall.exe"'
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
  ${If} ${Errors}
    !insertmacro StopClient "Setup could not register all shortcuts and uninstall information. Retry setup."
  ${EndIf}
  !insertmacro UnlockClient
SectionEnd

Section "Uninstall"
  SetShellVarContext current
  SetOutPath "$TEMP"
  !insertmacro LockClient "$INSTDIR"
  ClearErrors
  ${IfNot} ${FileExists} "$INSTDIR\coremp.exe"
    !insertmacro StopClient "The launcher is missing. Reinstall Core Multiplayer to restore its uninstaller."
  ${EndIf}
  ExecWait '"$INSTDIR\coremp.exe" --remove-client "$INSTDIR\."' $0
  ${If} $0 == 3
    !insertmacro UnlockClient
    MessageBox MB_YESNO|MB_ICONQUESTION "Windows requires administrator rights to restore a GTA folder. Restart the uninstaller as administrator?" /SD IDNO IDNO declinedElevation
    ClearErrors
    ExecShell "runas" "$INSTDIR\Uninstall.exe"
    ${IfNot} ${Errors}
      Quit
    ${EndIf}
declinedElevation:
    SetErrorLevel 2
    Abort
  ${EndIf}
  ${If} ${Errors}
  ${OrIf} $0 != 0
    !insertmacro StopClient "Setup could not restore or remove the GTA client files. Close GTA and check folder write access, then retry."
  ${EndIf}
  RMDir "$INSTDIR\backup"
  Delete "$INSTDIR\cache\*.img"
  Delete "$INSTDIR\cache\*.tmp"
  RMDir "$INSTDIR\cache"

  ClearErrors
  RMDir /r "$INSTDIR\R3"
  RMDir /r "$INSTDIR\R5"
  RMDir /r "$INSTDIR\client-setup"
  ${If} ${FileExists} "$INSTDIR\R3\*.*"
  ${OrIf} ${FileExists} "$INSTDIR\R5\*.*"
  ${OrIf} ${FileExists} "$INSTDIR\client-setup\*.*"
    !insertmacro StopClient "Close Core Multiplayer and GTA before uninstalling."
  ${EndIf}
  Delete "$INSTDIR\WebView2Loader.dll"
  ${If} ${FileExists} "$INSTDIR\WebView2Loader.dll"
    !insertmacro StopClient "Close Core Multiplayer before uninstalling."
  ${EndIf}
  Delete "$INSTDIR\WebView2-LICENSE.txt"
  Delete "$INSTDIR\Twemoji-Attribution.txt"
  Delete "$INSTDIR\Twemoji-LICENSE.txt"
  Delete "$INSTDIR\Quicksand-OFL.txt"
  Delete "$INSTDIR\coremp.exe"
  Delete "$INSTDIR\coremp-hook.dll"
  ${If} ${FileExists} "$INSTDIR\coremp.exe"
    !insertmacro StopClient "Close Core Multiplayer before uninstalling."
  ${EndIf}
  RMDir /r "$INSTDIR\webview2-109"
  RMDir /r "$INSTDIR\webview2-109.download"
  RMDir /r "$INSTDIR\webview"
  RMDir /r "$INSTDIR\webview-109-profile"
  ReadRegStr $0 HKCU "${UNINSTALL_KEY}" "InstallLocation"
  ${If} $0 == $INSTDIR
    Delete "$DESKTOP\Core Multiplayer.lnk"
    Delete "$SMPROGRAMS\Core Multiplayer\Core Multiplayer.lnk"
    Delete "$SMPROGRAMS\Core Multiplayer\Uninstall.lnk"
    RMDir "$SMPROGRAMS\Core Multiplayer"
    DeleteRegKey HKCU "${UNINSTALL_KEY}"
  ${EndIf}
  Delete "$INSTDIR\Uninstall.exe"
  !insertmacro UnlockClient
  RMDir "$INSTDIR"
SectionEnd
