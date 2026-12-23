Set fso = CreateObject("Scripting.FileSystemObject")
folder = fso.GetParentFolderName(WScript.ScriptFullName)
app = fso.BuildPath(folder, "test2.0.py")
If Not fso.FileExists(app) Then
  MsgBox "Put lights.vbs in the same folder as test2.0.py"
  WScript.Quit
End If
CreateObject("WScript.Shell").Run "pythonw """ & app & """ --background", 0, False
