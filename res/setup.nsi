; Per-user installer, no administrator rights.
;   makensis /DVERSION=0.2.0 /DEXE=path\light-md-viewer.exe /DOUT=path\setup.exe res\setup.nsi
Unicode true
!include MUI2.nsh
!include FileFunc.nsh

!define NAME "Light MD Viewer"
!define UNINST "Software\Microsoft\Windows\CurrentVersion\Uninstall\LightMDViewer"
!define OLD "ea0298d7-fb13-5373-aefd-39447248b353" ; 0.1, the Electron version

Name "${NAME}"
OutFile "${OUT}"
RequestExecutionLevel user
InstallDir "$LOCALAPPDATA\Programs\${NAME}"
InstallDirRegKey HKCU "${UNINST}" "InstallLocation"
SetCompressor /SOLID lzma
ManifestDPIAware true
BrandingText " "
AutoCloseWindow true
VIProductVersion "${VERSION}.0"
VIAddVersionKey ProductName "${NAME}"
VIAddVersionKey FileDescription "${NAME} setup"
VIAddVersionKey FileVersion "${VERSION}"
VIAddVersionKey ProductVersion "${VERSION}"
VIAddVersionKey LegalCopyright "chryaner, MIT licence"

!define MUI_ICON "..\build\icon.ico"
!define MUI_UNICON "..\build\icon.ico"
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE English

; A running program cannot be replaced. Ask, rather than close someone's document.
!macro WAIT_CLOSED
  ${Do}
    ClearErrors
    ${IfNot} ${FileExists} "$INSTDIR\light-md-viewer.exe"
      ${Break}
    ${EndIf}
    FileOpen $0 "$INSTDIR\light-md-viewer.exe" a
    ${IfNot} ${Errors}
      FileClose $0
      ${Break}
    ${EndIf}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "Close ${NAME}, then choose Retry." /SD IDCANCEL IDRETRY +3
      SetErrorLevel 2
      Quit
  ${Loop}
!macroend

Section
  InitPluginsDir
  !insertmacro WAIT_CLOSED

  ReadRegStr $1 HKCU "Software\${OLD}" "InstallLocation"
  ${If} $1 != ""
  ${AndIf} ${FileExists} "$1\Uninstall ${NAME}.exe"
    DetailPrint "Removing version 0.1"
    ; It deletes the whole settings folder, which this version shares.
    CopyFiles /SILENT "$APPDATA\light-md-viewer\settings.txt" "$PLUGINSDIR\settings.txt"
    ExecWait '"$1\Uninstall ${NAME}.exe" /currentuser /S _?=$1' $2
    ${If} $2 == 0
    ${AndIfNot} ${FileExists} "$1\${NAME}.exe"
      Delete "$1\Uninstall ${NAME}.exe"
      RMDir "$1"
    ${Else}
      MessageBox MB_ICONEXCLAMATION "Version 0.1 could not be removed. Uninstall it from Windows Settings." /SD IDOK
    ${EndIf}
    ${If} ${FileExists} "$PLUGINSDIR\settings.txt"
      CreateDirectory "$APPDATA\light-md-viewer"
      CopyFiles /SILENT "$PLUGINSDIR\settings.txt" "$APPDATA\light-md-viewer\settings.txt"
    ${EndIf}
  ${EndIf}

  SetOutPath "$INSTDIR"
  ClearErrors
  File "/oname=light-md-viewer.exe" "${EXE}"
  File "/oname=LICENSE.txt" "..\LICENSE"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  ${If} ${Errors}
    MessageBox MB_ICONSTOP "Could not write to $INSTDIR." /SD IDOK
    SetErrorLevel 2
    Quit
  ${EndIf}
  CreateShortcut "$SMPROGRAMS\${NAME}.lnk" "$INSTDIR\light-md-viewer.exe"
  ExecWait '"$INSTDIR\light-md-viewer.exe" --register'

  WriteRegStr HKCU "${UNINST}" "DisplayName" "${NAME}"
  WriteRegStr HKCU "${UNINST}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINST}" "DisplayIcon" "$INSTDIR\light-md-viewer.exe"
  WriteRegStr HKCU "${UNINST}" "Publisher" "chryaner"
  WriteRegStr HKCU "${UNINST}" "URLInfoAbout" "https://github.com/chryaner/light-md-viewer"
  WriteRegStr HKCU "${UNINST}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINST}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${UNINST}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINST}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINST}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  WriteRegDWORD HKCU "${UNINST}" "EstimatedSize" $0
SectionEnd

Function .onInstSuccess
  ${IfNot} ${Silent}
    Exec '"$INSTDIR\light-md-viewer.exe"'
  ${EndIf}
FunctionEnd

Section Uninstall
  !insertmacro WAIT_CLOSED
  ExecWait '"$INSTDIR\light-md-viewer.exe" --unregister'
  Delete "$INSTDIR\light-md-viewer.exe"
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\${NAME}.lnk"
  Delete "$APPDATA\light-md-viewer\settings.txt"
  RMDir "$APPDATA\light-md-viewer"
  DeleteRegKey HKCU "${UNINST}"
SectionEnd
