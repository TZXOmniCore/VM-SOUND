Unicode true
RequestExecutionLevel admin
SetCompressor /SOLID zlib
SetDatablockOptimize on
SetDateSave on
SetOverwrite on
ShowInstDetails show
ShowUninstDetails show

!include "MUI2.nsh"
!include "LogicLib.nsh"

!ifndef STAGE_DIR
  !error "STAGE_DIR must point to the staged beta files."
!endif
!ifndef OUTPUT_FILE
  !define OUTPUT_FILE "VM-SOUND-Beta-0.1.0-Windows-x64-Setup.exe"
!endif

!define PRODUCT_NAME "VM SOUND Beta"
!define PRODUCT_VERSION "0.1.0"
!define PRODUCT_PUBLISHER "TZX OmniCore"
!define PRODUCT_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\VM-SOUND-Beta-0.1.0"
!define WEBVIEW2_HKLM_32 "SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
!define WEBVIEW2_HKLM_64 "SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
!define WEBVIEW2_HKCU "Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
!define WEBVIEW2_DOWNLOAD "https://developer.microsoft.com/microsoft-edge/webview2/"

Name "${PRODUCT_NAME} ${PRODUCT_VERSION}"
OutFile "${OUTPUT_FILE}"
InstallDir "$PROGRAMFILES64\TZX OmniCore\VM SOUND Beta"
InstallDirRegKey HKLM "${PRODUCT_KEY}" "InstallLocation"
BrandingText "TZX OmniCore • ${PRODUCT_NAME} ${PRODUCT_VERSION}"

VIProductVersion "0.1.0.0"
VIAddVersionKey "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey "ProductVersion" "${PRODUCT_VERSION}"
VIAddVersionKey "CompanyName" "${PRODUCT_PUBLISHER}"
VIAddVersionKey "FileDescription" "${PRODUCT_NAME} Installer"
VIAddVersionKey "FileVersion" "0.1.0.0"
VIAddVersionKey "LegalCopyright" "Copyright 2026 TZX OmniCore"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Instalação do VM SOUND Beta 0.1.0"
!define MUI_WELCOMEPAGE_TEXT "Este instalador instala o aplicativo Windows e a interface conectada ao motor C++.$\r$\n$\r$\nOs projetos e gravações ficam separados da pasta do aplicativo, em LocalAppData, e não são removidos pelo desinstalador.$\r$\n$\r$\nRequisito: Microsoft Edge WebView2 Evergreen Runtime."
!define MUI_FINISHPAGE_RUN "$INSTDIR\vmsound.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Abrir VM SOUND Beta"
!define MUI_FINISHPAGE_LINK "Notas e limitações da versão beta"
!define MUI_FINISHPAGE_LINK_LOCATION "https://github.com/TZXOmniCore/VM-SOUND"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "PortugueseBR"

Var WebView2Version

Function .onInit
  SetShellVarContext all
  SetRegView 64
  StrCpy $WebView2Version ""
  ReadRegStr $WebView2Version HKLM "${WEBVIEW2_HKLM_32}" "pv"
  ${If} $WebView2Version == ""
    ReadRegStr $WebView2Version HKLM "${WEBVIEW2_HKLM_64}" "pv"
  ${EndIf}
  ${If} $WebView2Version == ""
    ReadRegStr $WebView2Version HKCU "${WEBVIEW2_HKCU}" "pv"
  ${EndIf}
  ${If} $WebView2Version == ""
    MessageBox MB_ICONEXCLAMATION|MB_YESNO "O Microsoft Edge WebView2 Runtime não foi encontrado.$\r$\n$\r$\nO VM SOUND Beta precisa desse componente. Deseja abrir a página oficial da Microsoft para instalá-lo?" IDYES open_runtime_page IDNO cancel_install
    open_runtime_page:
      ExecShell "open" "${WEBVIEW2_DOWNLOAD}"
      MessageBox MB_ICONINFORMATION|MB_OK "Instale o WebView2 Evergreen Runtime e execute este instalador novamente."
    cancel_install:
      Abort
  ${EndIf}
FunctionEnd

Section "VM SOUND Beta" SEC_APP
  SectionIn RO
  SetOutPath "$INSTDIR"
  File "${STAGE_DIR}\vmsound.exe"
  File "${STAGE_DIR}\README-BETA.txt"
  SetOutPath "$INSTDIR\ui"
  File /r "${STAGE_DIR}\ui\*.*"
  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  CreateDirectory "$SMPROGRAMS\TZX OmniCore\VM SOUND Beta"
  CreateShortcut "$SMPROGRAMS\TZX OmniCore\VM SOUND Beta\VM SOUND Beta.lnk" "$INSTDIR\vmsound.exe"
  CreateShortcut "$SMPROGRAMS\TZX OmniCore\VM SOUND Beta\Desinstalar.lnk" "$INSTDIR\Uninstall.exe"
  CreateShortcut "$DESKTOP\VM SOUND Beta.lnk" "$INSTDIR\vmsound.exe"

  WriteRegStr HKLM "${PRODUCT_KEY}" "DisplayName" "${PRODUCT_NAME} ${PRODUCT_VERSION}"
  WriteRegStr HKLM "${PRODUCT_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
  WriteRegStr HKLM "${PRODUCT_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
  WriteRegStr HKLM "${PRODUCT_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${PRODUCT_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "${PRODUCT_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${PRODUCT_KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  SetShellVarContext all
  SetRegView 64
  Delete "$DESKTOP\VM SOUND Beta.lnk"
  Delete "$SMPROGRAMS\TZX OmniCore\VM SOUND Beta\VM SOUND Beta.lnk"
  Delete "$SMPROGRAMS\TZX OmniCore\VM SOUND Beta\Desinstalar.lnk"
  RMDir "$SMPROGRAMS\TZX OmniCore\VM SOUND Beta"
  RMDir "$SMPROGRAMS\TZX OmniCore"
  DeleteRegKey HKLM "${PRODUCT_KEY}"
  RMDir /r "$INSTDIR"
  ; User projects, media and recordings in LocalAppData are deliberately preserved.
SectionEnd
