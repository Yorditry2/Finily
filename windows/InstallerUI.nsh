; The companion paints the UI. NSIS owns the transaction, errors and exit code.
Var WelcomeProcess

!macro WelcomeMarker Name
    ClearErrors
    FileOpen $R8 "$PLUGINSDIR\welcome\${Name}" w
    ${IfNot} ${Errors}
        FileWrite $R8 "1"
        FileClose $R8
    ${EndIf}
    ClearErrors
!macroend

Function StartWelcomeUI
    InitPluginsDir
    ClearErrors
    SetOutPath "$PLUGINSDIR\welcome"
    IfErrors fallback
    SetOverwrite try
    File /r "${WELCOME_DIR}\*"
    SetOverwrite on
    IfErrors fallback
    System::Call 'kernel32::GetCurrentProcessId() i.r0'
    Exec '"$PLUGINSDIR\welcome\finily-setup-ui.exe" $0'
    IfErrors fallback

    ; A missing DLL, startup failure or slow launch falls back to the native UI.
    StrCpy $1 0
    waitReady:
    IfFileExists "$PLUGINSDIR\welcome\ready" openProcess
    Sleep 50
    IntOp $1 $1 + 1
    IntCmp $1 120 fallback waitReady fallback

    openProcess:
    FileOpen $1 "$PLUGINSDIR\welcome\ready" r
    IfErrors fallback
    FileRead $1 $0
    FileClose $1
    System::Call 'kernel32::OpenProcess(i 0x00100000, i 0, i r0) p.s'
    Pop $WelcomeProcess
    StrCmp $WelcomeProcess 0 checkCancel

    waitClick:
    IfFileExists "$PLUGINSDIR\welcome\start" accepted
    IfFileExists "$PLUGINSDIR\welcome\cancel" cancelled
    System::Call 'kernel32::WaitForSingleObject(p $WelcomeProcess, i 50) i.r0'
    StrCmp $0 258 waitClick
    System::Call 'kernel32::CloseHandle(p $WelcomeProcess)'
    StrCpy $WelcomeProcess 0

    checkCancel:
    IfFileExists "$PLUGINSDIR\welcome\start" accepted
    IfFileExists "$PLUGINSDIR\welcome\cancel" cancelled

    fallback:
    !insertmacro WelcomeMarker "stop"
    MessageBox MB_OKCANCEL|MB_ICONINFORMATION "Instalar Finily para este usuario" IDOK accepted

    cancelled:
    SetErrorLevel 1
    Quit

    accepted:
    ClearErrors
FunctionEnd

Function WelcomeProgress
    StrCmp $WelcomeProcess 0 done
    FindWindow $R9 "#32770" "" $HWNDPARENT
    GetDlgItem $R9 $R9 1004 ; IDC_PROGRESS de la página InstFiles
    ClearErrors
    FileOpen $R8 "$PLUGINSDIR\welcome\progress" w
    IfErrors done
    FileWrite $R8 "$R9"
    FileClose $R8
    ; The native page must stay alive to drive its real progress control.
    System::Call 'user32::GetWindowLongW(p $HWNDPARENT, i -20) i.r0'
    IntOp $0 $0 | 0x00080000 ; WS_EX_LAYERED
    System::Call 'user32::SetWindowLongW(p $HWNDPARENT, i -20, i r0)'
    System::Call 'user32::SetLayeredWindowAttributes(p $HWNDPARENT, i 0, i 0, i 2)'
    done:
    ClearErrors
FunctionEnd

Function RestoreNativeUI
    StrCmp $WelcomeProcess 0 done
    !insertmacro WelcomeMarker "stop"
    System::Call 'user32::SetLayeredWindowAttributes(p $HWNDPARENT, i 0, i 255, i 2)'
    done:
FunctionEnd

Function WelcomeProgressLeave
    IfAbort 0 done
    Call RestoreNativeUI
    done:
FunctionEnd

Function .onInstSuccess
    IfSilent done
    StrCmp $WelcomeProcess 0 launch
    !insertmacro WelcomeMarker "done"
    ; The animation has a bounded opportunity to display "Listo" and exit.
    System::Call 'kernel32::WaitForSingleObject(p $WelcomeProcess, i 600)'
    System::Call 'kernel32::CloseHandle(p $WelcomeProcess)'
    launch:
    SetOutPath "$INSTDIR\app"
    ClearErrors
    Exec '"$INSTDIR\app\finily.exe"'
    IfErrors 0 done
    MessageBox MB_ICONEXCLAMATION|MB_SETFOREGROUND "Finily se instaló. Ábrelo desde el menú Inicio."
    done:
FunctionEnd
