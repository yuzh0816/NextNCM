' Silent launcher for the NextNCM-patched NetEase Cloud Music client.
'
' wscript.exe is a GUI-subsystem host, so starting the client through it never
' shows a console window: the PowerShell launcher is created with SW_HIDE and
' owns no visible window at any point (unlike a shortcut that targets
' powershell.exe -WindowStyle Hidden, which still flashes its console while the
' interpreter starts).
'
' Desktop shortcut:
'   target  <System32>\wscript.exe
'   args    "<repo>\tools\launch-nextncm.vbs"
'
' The real work lives in tools\launch-nextncm.ps1 next to this file.

Option Explicit

Dim shell, fso, here, scriptPath, command
Set shell = CreateObject("WScript.Shell")
Set fso = CreateObject("Scripting.FileSystemObject")

here = fso.GetParentFolderName(WScript.ScriptFullName)
scriptPath = fso.BuildPath(here, "launch-nextncm.ps1")

command = "powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File """ & scriptPath & """"
shell.Run command, 0, False
