; GameLink installer (NSIS 3). Build: makensis -DVERSION=1.2.3 -DSTAGE=<folder from package-windows.sh> -DOUT=<setup.exe> installer\gamelink.nsi
; Silent install: Setup.exe /S   (add /ALLUSERS to let every Windows user control the service; default: the installing account only)
Unicode true
!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!ifndef VERSION
  !define VERSION "0.0.0"
!endif
Name "GameLink ${VERSION}"
OutFile "${OUT}"
InstallDir "$PROGRAMFILES64\GameLink"
InstallDirRegKey HKLM "Software\GameLink" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section "GameLink"
  SetShellVarContext all
  SetOutPath "$INSTDIR"
  ; An older version may be running: stop it (it restores any game it changed) and unregister before replacing files.
  IfFileExists "$INSTDIR\gamelink-svc.exe" 0 +3
    nsExec::Exec '"$INSTDIR\gamelink-svc.exe" --uninstall'
    Sleep 800
  File "${STAGE}\gamelink-svc.exe"
  File "${STAGE}\gl_ctl.exe"
  File "${STAGE}\gamelink.exe"
  File "${STAGE}\gamelink-overlay.exe"
  File "${STAGE}\gamelink-server.exe"   ; the built-in host server (host without a server of your own)
!if /FileExists "${STAGE}\chat\gamelink-chat.exe"
!else
!warning "chat\gamelink-chat.exe is not in the stage folder: this installer will have NO chat tab payload"
!endif
  SetOutPath "$INSTDIR\chat"
  File /nonfatal /r "${STAGE}\chat\*.*"   ; the chat app (Qt) with its DLLs; the service finds it here
  SetOutPath "$INSTDIR"
  File /nonfatal "${STAGE}\wintun.dll"   ; the virtual adapter driver; scripts/fetch-wintun.sh adds it to the package
  SetOutPath "$INSTDIR\gbe\x64"
  File /nonfatal "${STAGE}\gbe\x64\steam_api64.dll"   ; Goldberg (scripts/fetch-gbe.sh); without it Steamworks games are refused with a clear message
  SetOutPath "$INSTDIR\gbe\x86"
  File /nonfatal "${STAGE}\gbe\x86\steam_api.dll"
  SetOutPath "$INSTDIR\profiles"
  File "${STAGE}\profiles\games.json"
  SetOutPath "$INSTDIR\licenses"
  File /nonfatal /r "${STAGE}\licenses\*.*"
  SetOutPath "$INSTDIR"

  ; Register the service. By default only the account that runs this installer may control it.
  ${GetParameters} $R0
  ${GetOptions} $R0 "/ALLUSERS" $R1
  ${If} ${Errors}
    nsExec::ExecToLog '"$INSTDIR\gamelink-svc.exe" --install'
  ${Else}
    nsExec::ExecToLog '"$INSTDIR\gamelink-svc.exe" --install --allow-all-users'
  ${EndIf}
  Pop $R2
  ${If} $R2 != 0
    MessageBox MB_ICONSTOP "Could not register the GameLink service (code $R2)."
    Abort
  ${EndIf}
  nsExec::ExecToLog 'sc start GameLinkSvc'
  ; Serverless LAN discovery needs one inbound UDP port, on private/domain networks and the local subnet only.
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="GameLink LAN discovery"'
  nsExec::ExecToLog 'netsh advfirewall firewall add rule name="GameLink LAN discovery" dir=in action=allow protocol=UDP localport=47731 program="$INSTDIR\gamelink-svc.exe" remoteip=LocalSubnet profile=private,domain'

  CreateDirectory "$SMPROGRAMS\GameLink"
  CreateShortcut "$SMPROGRAMS\GameLink\GameLink.lnk" "$INSTDIR\gamelink.exe"
  CreateShortcut "$SMPROGRAMS\GameLink\GameLink Overlay.lnk" "$INSTDIR\gamelink-overlay.exe"
  IfFileExists "$INSTDIR\chat\gamelink-chat.exe" 0 +2
    CreateShortcut "$SMPROGRAMS\GameLink\GameLink Chat.lnk" "$INSTDIR\chat\gamelink-chat.exe"
  WriteRegStr HKLM "Software\GameLink" "InstallDir" "$INSTDIR"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\GameLink" "DisplayName" "GameLink"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\GameLink" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\GameLink" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\GameLink" "Publisher" "GameLink"
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\GameLink" "NoModify" 1
SectionEnd

Section "Uninstall"
  SetShellVarContext all
  ; Stopping the service puts any swapped game files back; the firewall rules it added are removed too.
  nsExec::ExecToLog '"$INSTDIR\gamelink-svc.exe" --uninstall'
  Sleep 800
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="GameLink LAN discovery"'
  Delete "$SMPROGRAMS\GameLink\GameLink.lnk"
  Delete "$SMPROGRAMS\GameLink\GameLink Overlay.lnk"
  Delete "$SMPROGRAMS\GameLink\GameLink Chat.lnk"
  RMDir /r "$INSTDIR\chat"
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="GameLink Chat"'
  RMDir "$SMPROGRAMS\GameLink"
  RMDir /r "$INSTDIR\gbe"
  RMDir /r "$INSTDIR\profiles"
  RMDir /r "$INSTDIR\licenses"
  Delete "$INSTDIR\gamelink-svc.exe"
  Delete "$INSTDIR\gl_ctl.exe"
  Delete "$INSTDIR\gamelink.exe"
  Delete "$INSTDIR\gamelink-overlay.exe"
  Delete "$INSTDIR\gamelink-server.exe"
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="GameLink Server"'   ; normally gone already: the service removes it when a session ends
  Delete "$INSTDIR\wintun.dll"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\GameLink"
  DeleteRegKey HKLM "Software\GameLink"
  ; The player identity and settings in %ProgramData%\GameLink are kept on purpose (deleting them changes your player key).
  MessageBox MB_YESNO "Also delete your GameLink identity and settings?$\r$\n(Your player key changes if you reinstall afterwards.)" /SD IDNO IDNO +2
    RMDir /r "$APPDATA\GameLink"   ; all-users context: C:\ProgramData\GameLink
SectionEnd
