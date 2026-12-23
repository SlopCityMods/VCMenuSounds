@echo off
rem Builds MenuSounds.asi beside this folder. Copy it to ..\..\plugins\ to use it.
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /std:c++17 /O2 /MT /W3 /EHsc /LD menusounds.cpp /Fo"%TEMP%\ms.obj" /Fe"..\MenuSounds.asi" /link /NOIMPLIB /NOEXP
