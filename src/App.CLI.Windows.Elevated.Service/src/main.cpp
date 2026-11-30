// <eddie_source_header>
// This file is part of Eddie/AirVPN software.
// Copyright (C)2014-2023 AirVPN (support@airvpn.org) / https://airvpn.org
//
// Eddie is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// Eddie is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with Eddie. If not, see <http://www.gnu.org/licenses/>.
// </eddie_source_header>

#include <tchar.h>
#include <windows.h>

#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <algorithm>


SERVICE_STATUS        g_ServiceStatus = { 0 };
SERVICE_STATUS_HANDLE g_StatusHandle = NULL;

PROCESS_INFORMATION g_ProcessInfo;
STARTUPINFO g_StartupInfo = { sizeof(g_StartupInfo) };

VOID WINAPI ServiceMain(DWORD argc, LPTSTR* argv);
VOID WINAPI ServiceCtrlHandler(DWORD);

#define SERVICE_NAME  _T("EddieElevationService")

void LogDebug(const std::wstring& msg)
{
	/*
	std::wstring logPath = _T("C:\\eddie_vpn_windows_service_debug.log");
	FILE* f = nullptr;
	errno_t err = _wfopen_s(&f, logPath.c_str(), L"a");

	if (err == 0 && f != nullptr)
	{
		fwprintf(f, _T("%s\r\n"), msg.c_str());
		fclose(f);
	}
	*/
}

std::wstring ReadRegistryArg(const std::wstring& name)
{
	WCHAR szBuffer[4096];
	DWORD dwBufferSize = sizeof(szBuffer);
	auto rc = RegGetValueW(HKEY_LOCAL_MACHINE, _T("SYSTEM\\CurrentControlSet\\Services\\EddieElevationService"), name.c_str(), RRF_RT_REG_SZ, nullptr, static_cast<void*>(szBuffer), &dwBufferSize);
	if (rc != ERROR_SUCCESS)
		return _T("");
	return szBuffer;
}

void ServiceDelete()
{
	LogDebug(_T("ServiceDelete: Enter"));

	SC_HANDLE serviceControlManager = OpenSCManager(0, 0, SC_MANAGER_ALL_ACCESS); // GENERIC_WRITE is not enough

	if (serviceControlManager)
	{
		SC_HANDLE service = OpenService(serviceControlManager, L"EddieElevationService", SC_MANAGER_ALL_ACCESS);
		if (service)
		{
			LogDebug(_T("ServiceDelete: Do"));
			DeleteService(service);
			CloseServiceHandle(service);
		}

		CloseServiceHandle(serviceControlManager);
	}

	/* WIP, don't work, cannot delete current .exe */
	wchar_t systemDirectory[MAX_PATH];
	UINT size = GetSystemDirectoryW(systemDirectory, MAX_PATH);
	std::wstring servicePathSecure = std::wstring(systemDirectory) + L"\\Eddie-VPN-Elevated-Service.exe";
	DeleteFileW(servicePathSecure.c_str());

	LogDebug(_T("ServiceDelete: Exit"));
}

int _tmain(int argc, TCHAR* argv[])
{
	LogDebug(_T("Main: Enter"));

	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
	SetDllDirectory(L"");

	SERVICE_TABLE_ENTRY ServiceTable[] =
	{
		{ SERVICE_NAME, (LPSERVICE_MAIN_FUNCTION)ServiceMain },
		{ NULL, NULL }
	};

	if (StartServiceCtrlDispatcher(ServiceTable) == FALSE)
	{
		LogDebug(_T("Main: StartServiceCtrlDispatcher returned error"));
		return GetLastError();
	}

	LogDebug(_T("Main: Exit"));
	return 0;
}

VOID WINAPI ServiceMain(DWORD argc, LPTSTR* argv)
{
	DWORD Status = E_FAIL;

	LogDebug(_T("ServiceMain: Enter"));

	g_StatusHandle = RegisterServiceCtrlHandler(SERVICE_NAME, ServiceCtrlHandler);

	if (g_StatusHandle == NULL)
	{
		LogDebug(_T("ServiceMain: RegisterServiceCtrlHandler returned error"));
	}
	else
	{
		ZeroMemory(&g_ServiceStatus, sizeof(g_ServiceStatus));
		g_ServiceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
		g_ServiceStatus.dwControlsAccepted = 0;
		g_ServiceStatus.dwCurrentState = SERVICE_START_PENDING;
		g_ServiceStatus.dwWin32ExitCode = 0;
		g_ServiceStatus.dwServiceSpecificExitCode = 0;
		g_ServiceStatus.dwCheckPoint = 0;

		if (SetServiceStatus(g_StatusHandle, &g_ServiceStatus) == FALSE)
		{
			LogDebug(_T("ServiceMain: SetServiceStatus returned error"));
		}

		LogDebug(_T("ServiceMain: Performing Service Start Operations"));

		g_ServiceStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP;
		g_ServiceStatus.dwCurrentState = SERVICE_RUNNING;
		g_ServiceStatus.dwWin32ExitCode = 0;
		g_ServiceStatus.dwCheckPoint = 0;

		if (SetServiceStatus(g_StatusHandle, &g_ServiceStatus) == FALSE)
		{
			LogDebug(_T("ServiceMain: SetServiceStatus returned error"));
		}

		if (true)
		{
			LogDebug(_T("ServiceMain: Prepare Process"));

			std::wstring args = ReadRegistryArg(_T("EddieArgs"));
			std::wstring elevatedPath = ReadRegistryArg(_T("EddieElevatedPath"));
			
			LogDebug(std::wstring(_T("ServiceMain: ReadArg::EddieArgs = ")) + args);
			LogDebug(std::wstring(_T("ServiceMain: ReadArg::EddieElevatedPath = ")) + elevatedPath);
			
			// The helper named by the service configuration is in a folder only administrators can write: the
			// folder of the installation, or the copy made when the service was installed from another folder
			// (IBase::ServiceDirPrepare).
			if (elevatedPath.empty() == false)
			{
				LogDebug(_T("ServiceMain: Create Process"));

				// Convert the command line to mutable LPWSTR
				std::wstring cmdline = std::wstring(_T("\"")) + elevatedPath + std::wstring(_T("\" ")) + args;
				std::unique_ptr<wchar_t[]> cmdlineM(new wchar_t[cmdline.length() + 1]);
				wcscpy_s(cmdlineM.get(), cmdline.length() + 1, cmdline.c_str());

				ZeroMemory(&g_ProcessInfo, sizeof(g_ProcessInfo));

				if (CreateProcessW(
					NULL,
					cmdlineM.get(),
					nullptr,
					nullptr,
					FALSE,
					CREATE_NO_WINDOW,
					nullptr,
					nullptr,
					&g_StartupInfo,
					&g_ProcessInfo
				))
				{
					LogDebug(_T("ServiceMain: Wait Process"));

					WaitForSingleObject(g_ProcessInfo.hProcess, INFINITE);
					CloseHandle(g_ProcessInfo.hProcess);
					CloseHandle(g_ProcessInfo.hThread);

					LogDebug(_T("ServiceMain: End Process"));
				}
			}
			else
			{
				LogDebug(_T("ServiceMain: Helper path not set."));
				ServiceDelete();
			}
		}

		g_ServiceStatus.dwControlsAccepted = 0;
		g_ServiceStatus.dwCurrentState = SERVICE_STOPPED;
		g_ServiceStatus.dwWin32ExitCode = 0;
		g_ServiceStatus.dwCheckPoint = 3;

		if (SetServiceStatus(g_StatusHandle, &g_ServiceStatus) == FALSE)
		{
			LogDebug(_T("ServiceMain: SetServiceStatus returned error"));
		}
	}

	LogDebug(_T("ServiceMain: Exit"));
}


VOID WINAPI ServiceCtrlHandler(DWORD CtrlCode)
{
	LogDebug(_T("ServiceCtrlHandler: Enter"));

	switch (CtrlCode)
	{
	case SERVICE_CONTROL_STOP:

		LogDebug(_T("ServiceCtrlHandler: SERVICE_CONTROL_STOP Request"));

		if (g_ServiceStatus.dwCurrentState != SERVICE_RUNNING)
			break;

		g_ServiceStatus.dwControlsAccepted = 0;
		g_ServiceStatus.dwCurrentState = SERVICE_STOP_PENDING;
		g_ServiceStatus.dwWin32ExitCode = 0;
		g_ServiceStatus.dwCheckPoint = 4;

		if (SetServiceStatus(g_StatusHandle, &g_ServiceStatus) == FALSE)
		{
			LogDebug(_T("ServiceCtrlHandler: SetServiceStatus returned error"));
		}

		if(g_ProcessInfo.hProcess)
			TerminateProcess(g_ProcessInfo.hProcess, 0);

		break;

	default:
		break;
	}

	LogDebug(_T("ServiceCtrlHandler: Exit"));
}
