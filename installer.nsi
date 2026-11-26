Target amd64-unicode
ManifestDPIAware true

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"

!define VERSION "1.4.0"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\CursorChanger"

Var UpdatePid

Name "CursorChanger"
OutFile "build/CursorChangerSetup.exe"
InstallDir "$LOCALAPPDATA\Programs\CursorChanger"
RequestExecutionLevel user
SetCompressor /SOLID lzma
ShowInstDetails hide
ShowUninstDetails hide

!define MUI_ICON "assets/app.ico"
!define MUI_UNICON "assets/app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Установка CursorChanger"
!define MUI_WELCOMEPAGE_TEXT "Мастер добавит CursorChanger в меню «Пуск» для вашей учётной записи."
!define MUI_FINISHPAGE_TITLE "CursorChanger установлен"
!define MUI_FINISHPAGE_TEXT "Программу можно открыть из меню «Пуск»."
!define MUI_FINISHPAGE_RUN "$INSTDIR\CursorChanger.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Запустить CursorChanger"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Russian"

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=${LANG_RUSSIAN} "ProductName" "CursorChanger"
VIAddVersionKey /LANG=${LANG_RUSSIAN} "FileDescription" "Установщик CursorChanger"
VIAddVersionKey /LANG=${LANG_RUSSIAN} "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=${LANG_RUSSIAN} "FileVersion" "${VERSION}.0"
VIAddVersionKey /LANG=${LANG_RUSSIAN} "OriginalFilename" "CursorChangerSetup.exe"
VIAddVersionKey /LANG=${LANG_RUSSIAN} "LegalCopyright" "CursorChanger"

!macro SetUpCurrentUser
    System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Local\CursorChanger.Setup") p.r0 ?e'
    Pop $1
    ${If} $0 = 0
    ${OrIf} $1 = 183
        MessageBox MB_OK|MB_ICONSTOP "Закройте другие окна установки и удаления CursorChanger." /SD IDOK
        SetErrorLevel 1
        Abort
    ${EndIf}
    SetShellVarContext current
    SetRegView 64
!macroend

Function .onInit
    ${IfNot} ${AtLeastWin10}
        MessageBox MB_OK|MB_ICONSTOP "Требуется 64-разрядная Windows 10 или 11." /SD IDOK
        SetErrorLevel 1
        Abort
    ${EndIf}

    !insertmacro SetUpCurrentUser
    ${GetParameters} $0
    ${GetOptions} $0 "/UPDATE=" $UpdatePid
    ${If} $UpdatePid > 0
        System::Call 'kernel32::OpenProcess(i 0x00100000, i 0, i $UpdatePid) p.r0'
        ${If} $0 != 0
            System::Call 'kernel32::WaitForSingleObject(p r0, i 30000) i.r1'
            System::Call 'kernel32::CloseHandle(p r0)'
            ${If} $1 != 0
                SetSilent normal
                MessageBox MB_OK|MB_ICONSTOP "Закройте CursorChanger и повторите обновление." /SD IDOK
                SetErrorLevel 1
                Abort
            ${EndIf}
        ${EndIf}
    ${EndIf}
FunctionEnd

Function un.onInit
    !insertmacro SetUpCurrentUser
FunctionEnd

Section "Установка"
    SetOutPath "$INSTDIR"
    ClearErrors
    File /oname=CursorChanger.new "build/CursorChanger.exe"
    IfErrors install_failed

    ; Keep an existing executable intact if Windows cannot replace it.
    System::Call 'kernel32::MoveFileExW(w "$INSTDIR\CursorChanger.new", w "$INSTDIR\CursorChanger.exe", i 9) i.r0'
    ${If} $0 = 0
        Goto install_failed
    ${EndIf}

    ClearErrors
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    CreateShortCut "$SMPROGRAMS\CursorChanger.lnk" "$INSTDIR\CursorChanger.exe"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "CursorChanger"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\CursorChanger.exe,0"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegStr HKCU "${UNINSTALL_KEY}" "URLInfoAbout" "https://github.com/qqew666/CursorChanger"
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
    IfErrors install_failed
    Goto install_done

install_failed:
    Delete "$INSTDIR\CursorChanger.new"
    ${If} $UpdatePid > 0
        SetSilent normal
    ${EndIf}
    MessageBox MB_OK|MB_ICONSTOP "Установка не завершилась. Закройте CursorChanger и запустите установщик снова." /SD IDOK
    SetErrorLevel 1
    Abort

install_done:
    ${If} $UpdatePid > 0
        Exec '"$INSTDIR\CursorChanger.exe"'
    ${EndIf}
SectionEnd

Section "Uninstall"
    SetOutPath "$TEMP"
    IfFileExists "$INSTDIR\CursorChanger.exe" 0 remove_registration
    ClearErrors
    Delete "$INSTDIR\CursorChanger.exe"
    IfErrors uninstall_failed

remove_registration:
    Delete "$SMPROGRAMS\CursorChanger.lnk"
    DeleteRegKey HKCU "${UNINSTALL_KEY}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
    Goto uninstall_done

uninstall_failed:
    MessageBox MB_OK|MB_ICONSTOP "Закройте CursorChanger и снова запустите удаление." /SD IDOK
    SetErrorLevel 1
    Abort

uninstall_done:
SectionEnd
