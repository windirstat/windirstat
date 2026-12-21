@ECHO OFF
TITLE Building WinDirStat
SETLOCAL EnableExtensions EnableDelayedExpansion

:: let Windows PowerShell initialize its own module paths
SET PSMODULEPATH=

:: Default to beta for unattended builds.
SET RELTYPE=BETA
IF /I "%~1" EQU "PRODUCTION" SET RELTYPE=PRODUCTION
IF NOT "%~1" EQU "" IF /I NOT "%~1" EQU "%RELTYPE%" (
   ECHO Usage: build.cmd [BETA^|PRODUCTION]
   EXIT /B 1
)

:: set up environment variables based on location of this script
SET THISDIR=%~dp0
SET THISDIR=%THISDIR:~0,-1%
SET BASEDIR=%THISDIR%\.
SET BLDDIR=%THISDIR%\build
SET PUBDIR=%THISDIR%\publish
IF NOT EXIST "%BASEDIR%\windirstat.sln" EXIT /B 1

:: cert info to use for signing
SET "TSAURL=http://time.certum.pl/"
SET "LIBNAME=WinDirStat"
SET "LIBURL=https://github.com/WinDirStat/WinDirStat"

:: prepend 7-Zip and system paths
IF EXIST "%ProgramFiles%\7-Zip" SET PATH=%ProgramFiles%\7-Zip;%PATH%
IF EXIST "%ProgramFiles(x86)%\7-Zip" SET PATH=%ProgramFiles(x86)%\7-Zip;%PATH%
SET PATH=%WINDIR%\system32;%WINDIR%\system32\WindowsPowerShell\v1.0;%PATH%
SET "POWERSHELL=POWERSHELL.EXE -NoProfile -NonInteractive -NoLogo -ExecutionPolicy Bypass"

:: create define for build about box
SET PRODUCTION=0
IF /I "%RELTYPE%" EQU "PRODUCTION" SET PRODUCTION=1

:: import vs build tools
IF EXIST "%BLDDIR%" RD /S /Q "%BLDDIR%"
IF EXIST "%BLDDIR%" EXIT /B 1
FOR /F "USEBACKQ TOKENS=*" %%X in (`
    "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" ^
        -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
        -property installationPath
`) DO CALL "%%X\Common7\Tools\VsDevCmd.bat"
IF ERRORLEVEL 1 EXIT /B 1
FOR %%A IN (Win32 x64 ARM64) DO (
   msbuild "%BASEDIR%\windirstat.sln" /p:Configuration=Release /t:Clean;Build ^
      /p:Platform=%%A,ExternalCompilerOptions=/DPRODUCTION=%PRODUCTION%
   IF ERRORLEVEL 1 EXIT /B 1
)

:: Sign the main executables before packaging.
CALL :Sign "%BLDDIR%\*.exe"
IF ERRORLEVEL 1 EXIT /B 1

:: build the msi
CALL "%THISDIR%\setup\msi\build.cmd" "%RELTYPE%"
IF ERRORLEVEL 1 EXIT /B 1

:: copy the output files
IF EXIST "%PUBDIR%" RD /S /Q "%PUBDIR%"
IF EXIST "%PUBDIR%" EXIT /B 1
FOR %%A IN (arm64 x86 x64) DO (
   MKDIR "%PUBDIR%\%%A" || EXIT /B 1
   COPY /Y "%BLDDIR%\WinDirStat_%%A.exe" "%PUBDIR%\%%A\WinDirStat.exe" || EXIT /B 1
   COPY /Y "%BLDDIR%\WinDirStat_%%A.pdb" "%PUBDIR%\%%A\WinDirStat.pdb" || EXIT /B 1
   COPY /Y "%BLDDIR%\WinDirStat-%%A.msi" "%PUBDIR%" || EXIT /B 1
)

:: build the msix files
%POWERSHELL% -File "%THISDIR%\setup\store\build-store-msix.ps1" -OutDir "%PUBDIR%"
IF ERRORLEVEL 1 EXIT /B 1

:: sign the msi, msix, and msixbundle
CALL :Sign "%PUBDIR%\*.msi*"
IF ERRORLEVEL 1 EXIT /B 1

:: Windows Installer requests the filename originally downloaded from the website or GitHub
IF "%RELTYPE%" EQU "PRODUCTION" (
   FOR /F "TOKENS=2,3" %%A IN ('FINDSTR "#define.PRD_" "%BASEDIR%\windirstat\version.h"') DO SET %%A=%%B
   FOR %%A IN (arm64 x86 x64) DO (
      COPY /Y "%PUBDIR%\WinDirStat-%%A.msi" "%PUBDIR%\WinDirStat-!PRD_MAJVER!.!PRD_MINVER!.!PRD_PATCH!-%%A.msi"
      IF ERRORLEVEL 1 EXIT /B 1
   )
)

:: archive executables and debug files
WHERE 7z.exe >NUL 2>&1
IF ERRORLEVEL 1 (
   ECHO 7-Zip not found, skipping archives
) ELSE (
   7z.exe a -mx=9 -mf=off "%PUBDIR%\WinDirStat.7z" "%PUBDIR%\*\*.exe" || EXIT /B 1
   7z.exe a -mx=9 -mf=off "%PUBDIR%\WinDirStat-DebugSymbols.7z" "%PUBDIR%\*\*.pdb" || EXIT /B 1
   7z.exe a -tzip -mx=9 "%PUBDIR%\WinDirStat.zip" "%PUBDIR%\*\*.exe" || EXIT /B 1
)
DEL /F /S /Q "%PUBDIR%\*.pdb" >NUL 2>&1

:: output hash information
SET HASHFILE=%PUBDIR%\WinDirStat-Hashes.txt
IF EXIST "%HASHFILE%" DEL /F "%HASHFILE%"
%POWERSHELL% -Command "$ErrorActionPreference = 'Stop'; $f = Get-ChildItem -Recurse -Include @('*.msi','*.zip','*.7z','*.msix','*.msixbundle') -Path '%PUBDIR%' | Where-Object { $_.FullName -notlike '*\unsigned\*' }; 'SHA256','SHA1','MD5' | ForEach-Object { $f | Get-FileHash -Algorithm $_ | Out-File -Append '%HASHFILE%' -Width 256 }"
IF ERRORLEVEL 1 EXIT /B 1
%POWERSHELL% -Command "$ErrorActionPreference = 'Stop'; $Data = Get-Content '%HASHFILE%'; if ($Data) { $Data.Replace((Get-Item -LiteralPath '%PUBDIR%').FullName + '\','').Trim() | Set-Content '%HASHFILE%' }"
EXIT /B %ERRORLEVEL%

:Sign
SET SIGNCERT=
IF DEFINED CodeSigningThumbprint SET SIGNCERT=/sha1 "%CodeSigningThumbprint%"
signtool sign %SIGNCERT% /fd sha256 /tr %TSAURL% /td sha256 /d %LIBNAME% /du %LIBURL% "%~1"
IF ERRORLEVEL 1 (
   ECHO Signing failed for "%~1".
   IF /I "%RequireCodeSigning%" EQU "true" EXIT /B 1
   EXIT /B 0
)
signtool verify /pa /q "%~1"
EXIT /B %ERRORLEVEL%
