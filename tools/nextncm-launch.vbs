' NextNCM desktop-shortcut trampoline.
'
' The launcher is rebuilt locally and is not code-signed. Windows SmartScreen
' gives every unsigned build a new, zero-reputation file hash, so launching the
' exe directly from Explorer can show "Windows protected your PC" or the
' "Open File - Security Warning" dialog after each rebuild.
'
' wscript.exe is a signed Windows host, and WshShell.Exec uses CreateProcess
' instead of ShellExecute, so the launcher starts without the per-file shell
' reputation prompt. SmartScreen itself is left enabled.
Option Explicit

Dim shell, fso, here, exe, bootstrap, command
Set shell = CreateObject("WScript.Shell")
Set fso = CreateObject("Scripting.FileSystemObject")

here = fso.GetParentFolderName(WScript.ScriptFullName)
exe = fso.BuildPath(here, "nextncm-launcherw.exe")
bootstrap = fso.BuildPath(fso.GetParentFolderName(here), "test-payload\BnBootstrap.dll")

If Not fso.FileExists(exe) Then
    WScript.Quit 2
End If
If Not fso.FileExists(bootstrap) Then
    WScript.Quit 3
End If

command = """" & exe & """ --bootstrap """ & bootstrap & """"
shell.Exec command
