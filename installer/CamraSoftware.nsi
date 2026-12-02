; Camra Software - installateur (l'app est autonome : aucun autre composant nécessaire)
Target amd64-unicode
SetCompressor /SOLID lzma
ManifestDPIAware true

!define APPNAME   "Camra Software"
!define APPKEY    "CamraSoftware"
!define EXENAME   "Camra Software.exe"
!define VERSION   "1.3.1"
!define PUBLISHER "Camra"
!define WEBSITE   "https://camra.fr"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APPKEY}"

!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"

Name "${APPNAME}"
OutFile "..\out\Camra Software Setup.exe"
InstallDir "$PROGRAMFILES64\${APPNAME}"
InstallDirRegKey HKLM "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel admin
BrandingText "${APPNAME} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=1036 "ProductName" "${APPNAME}"
VIAddVersionKey /LANG=1036 "FileDescription" "Installation de ${APPNAME}"
VIAddVersionKey /LANG=1036 "CompanyName" "${PUBLISHER}"
VIAddVersionKey /LANG=1036 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1036 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=1036 "LegalCopyright" "${PUBLISHER}"

!define MUI_ICON "..\src\app.ico"
!define MUI_UNICON "..\src\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEFINISHPAGE_BITMAP "software_side.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "software_side.bmp"
!define MUI_COMPONENTSPAGE_SMALLDESC
!define MUI_WELCOMEPAGE_TITLE "Bienvenue dans l'installation de ${APPNAME}"
!define MUI_WELCOMEPAGE_TEXT "${APPNAME} répète n'importe quelle touche du clavier, bouton de souris ou cran de molette, jusqu'à 1000 fois par seconde, avec un raccourci de ton choix.$\r$\n$\r$\nSi un jeu tourne en administrateur, lance aussi ${APPNAME} en administrateur."
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Lancer ${APPNAME}"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchApp

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "French"

Function LaunchApp
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\${EXENAME}"'
FunctionEnd

; Mise à jour lancée depuis l'app (installation silencieuse /S) : on relance l'app à la fin
Function .onInstSuccess
  IfSilent 0 +2
  Call LaunchApp
FunctionEnd

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "${APPNAME} nécessite Windows 10 ou 11 en 64 bits."
    Abort
  ${EndIf}
  SetRegView 64
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

Section "${APPNAME}" SecApp
  SectionIn RO
  nsExec::Exec 'taskkill /F /IM "${EXENAME}"'
  Pop $1
  Sleep 300
  SetOutPath "$INSTDIR"
  File "..\out\${EXENAME}"
  WriteUninstaller "$INSTDIR\Desinstaller ${APPNAME}.exe"
  SetShellVarContext all
  CreateShortCut "$SMPROGRAMS\${APPNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\${EXENAME}" 0
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${APPNAME}"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\${EXENAME}"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "${PUBLISHER}"
  WriteRegStr HKLM "${UNINST_KEY}" "URLInfoAbout" "${WEBSITE}"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Desinstaller ${APPNAME}.exe"'
  WriteRegStr HKLM "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Desinstaller ${APPNAME}.exe" /S'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "EstimatedSize" 1300
SectionEnd

Section "Raccourci sur le Bureau" SecDesktop
  SetShellVarContext all
  CreateShortCut "$DESKTOP\${APPNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\${EXENAME}" 0
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecApp} "Le logiciel ${APPNAME}."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "Ajoute une icône ${APPNAME} sur le Bureau."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  nsExec::Exec 'taskkill /F /IM "${EXENAME}"'
  Pop $1
  Sleep 300
  Delete "$INSTDIR\${EXENAME}"
  Delete "$INSTDIR\Desinstaller ${APPNAME}.exe"
  RMDir "$INSTDIR"
  SetShellVarContext all
  Delete "$SMPROGRAMS\${APPNAME}.lnk"
  Delete "$DESKTOP\${APPNAME}.lnk"
  DeleteRegKey HKLM "${UNINST_KEY}"
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "${APPNAME}"
  SetShellVarContext current
  IfFileExists "$APPDATA\${APPNAME}\*.*" 0 done
    MessageBox MB_YESNO|MB_ICONQUESTION "Supprimer aussi tes réglages et tes macros ?" /SD IDNO IDNO done
    RMDir /r "$APPDATA\${APPNAME}"
  done:
SectionEnd
