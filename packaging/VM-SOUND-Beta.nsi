# -*- coding: utf-8 -*-
Unicode true
RequestExecutionLevel admin
SetCompressor /SOLID zlib
SetDatablockOptimize on
SetDateSave on
SetOverwrite on
ShowInstDetails show
ShowUninstDetails show

!include "MUI2.nsh"

!define MUI_ICON "${STAGE_DIR}\\vmsound.ico"
!define MUI_UNICON "${STAGE_DIR}\\vmsound.ico"

!ifndef STAGE_DIR
  !error "STAGE_DIR must point to the staged native application files."
!endif
!ifndef OUTPUT_FILE
  !define OUTPUT_FILE "VM-SOUND-Beta-0.1.5-Windows-x64-Setup.exe"
!endif

!define PRODUCT_NAME "VM SOUND"
!define PRODUCT_VERSION "0.1.5"
!define PRODUCT_PUBLISHER "TZX OmniCore"
!define PRODUCT_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\VM-SOUND-Beta-0.1.5"

Name "${PRODUCT_NAME} ${PRODUCT_VERSION}"
OutFile "${OUTPUT_FILE}"
InstallDir "$PROGRAMFILES64\TZX OmniCore\VM SOUND"
InstallDirRegKey HKLM "${PRODUCT_KEY}" "InstallLocation"
BrandingText "TZX OmniCore • ${PRODUCT_NAME} ${PRODUCT_VERSION}"

VIProductVersion "0.1.5.0"
VIAddVersionKey "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey "ProductVersion" "${PRODUCT_VERSION}"
VIAddVersionKey "CompanyName" "${PRODUCT_PUBLISHER}"
VIAddVersionKey "FileDescription" "${PRODUCT_NAME} Native Windows Installer"
VIAddVersionKey "FileVersion" "0.1.5.0"
VIAddVersionKey "LegalCopyright" "Copyright 2026 TZX OmniCore"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Instalação do VM SOUND 0.1.5"
!define MUI_WELCOMEPAGE_TEXT "Este instalador instala o VM SOUND como aplicativo Windows nativo, com interface em C++ e bibliotecas gráficas incluídas no pacote.$\r$\n$\r$\nNão é necessário navegador, HTML, WebView2 ou Node.js.$\r$\n$\r$\nProjetos, mídias e gravações ficam separados da pasta de instalação e são preservados ao desinstalar."
!define MUI_FINISHPAGE_RUN "$INSTDIR\vmsound.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Abrir VM SOUND"
!define MUI_FINISHPAGE_LINK "Notas e licenças da versão beta"
!define MUI_FINISHPAGE_LINK_LOCATION "https://github.com/TZXOmniCore/VM-SOUND"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "PortugueseBR"

Function .onInit
  SetShellVarContext all
  SetRegView 64
FunctionEnd

Section "VM SOUND" SEC_APP
  SectionIn RO
  SetOutPath "$INSTDIR"
  ; Copies the complete windeployqt tree, including Qt DLLs, the Windows
  ; platform plugin and the license folder staged by Foundation CI.
  File /r "${STAGE_DIR}\*"

  WriteUninstaller "$INSTDIR\Uninstall.exe"

  CreateDirectory "$SMPROGRAMS\TZX OmniCore\VM SOUND"
  CreateShortcut "$SMPROGRAMS\TZX OmniCore\VM SOUND\VM SOUND.lnk" "$INSTDIR\vmsound.exe"
  CreateShortcut "$SMPROGRAMS\TZX OmniCore\VM SOUND\Desinstalar.lnk" "$INSTDIR\Uninstall.exe"
  CreateShortcut "$DESKTOP\VM SOUND.lnk" "$INSTDIR\vmsound.exe"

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
  Delete "$DESKTOP\VM SOUND.lnk"
  Delete "$SMPROGRAMS\TZX OmniCore\VM SOUND\VM SOUND.lnk"
  Delete "$SMPROGRAMS\TZX OmniCore\VM SOUND\Desinstalar.lnk"
  RMDir "$SMPROGRAMS\TZX OmniCore\VM SOUND"
  RMDir "$SMPROGRAMS\TZX OmniCore"
  DeleteRegKey HKLM "${PRODUCT_KEY}"
  RMDir /r "$INSTDIR"
  ; User projects, imported media, settings and recordings in LocalAppData are preserved.
SectionEnd
