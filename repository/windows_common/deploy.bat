@echo off
SETLOCAL

if "%~1"=="" (
	echo "File missing"
	goto :error
)

set VARSCRIPTDIR=%~dp0

IF exist "%EDDIESIGNINGDIR%\eddie.website_deploy.ppk" (
	%VARSCRIPTDIR%\pscp.exe -P 46333 -i "%EDDIESIGNINGDIR%\eddie.website_deploy.ppk" "%~1"  deploy@eddie.website:/opt/repository/eddie/internal || goto :error
)

:done
exit /b 0

:error
echo Failed deploy of "%~1".
exit /b 1