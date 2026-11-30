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

// SOCKADDR_INET / IN6_ADDR appear in method signatures below.
// winsock2.h must precede windows.h, so keep these before any other include.
#include <winsock2.h>
#include <ws2ipdef.h>

#include "..\..\Lib.CLI.Elevated\include\ibase.h"

class IWindows : public IBase
{
protected:

	virtual void Do(const std::string& id, const std::string& command, std::map<std::string, std::string>& params);
	virtual bool IsServiceInstalled();
	virtual bool ServiceInstall();
	virtual bool ServiceUninstall();
	virtual bool FullUninstall();

	// Virtual Pure, OS
protected:
	virtual bool IsRoot();
	virtual void Sleep(int ms);
	virtual uint64_t GetTimestampUnixUsec();
	virtual std::string GetDevLogPath();
	pid_t GetCurrentProcessId();
	virtual pid_t GetParentProcessId();
	virtual pid_t GetParentProcessId(pid_t pid);
	virtual std::string GetProcessPathOfId(pid_t pid);
	virtual std::string GetUserNameOfId(const std::string& userId);
	virtual bool IsSuperUserId(const std::string& userId);
	virtual void KillProcess(const std::string& signal, pid_t pid);
	virtual std::string GetCmdlineOfProcessId(pid_t pid);
	virtual std::string GetWorkingDirOfProcessId(pid_t pid);
	virtual void SetEnv(const std::string& name, const std::string& value);
	virtual int ExecRaw(const std::string& path, const std::vector<std::string>& args, const bool stdinWrite, const std::string& stdinBody, std::string& stdOut, std::string& stdErr, const bool log);
	virtual bool FsDirectoryCreate(const std::string& path);
	virtual bool FsFileExists(const std::string& path);
	virtual bool FsDirectoryExists(const std::string& path);
	virtual bool FsFileDelete(const std::string& path);
	virtual bool FsDirectoryDelete(const std::string& path, bool recursive);
	virtual bool FsFileMove(const std::string& source, const std::string& destination);
	virtual bool FsFileCopy(const std::string& source, const std::string& destination);
	virtual std::string FsFileReadText(const std::string& path);
	virtual std::vector<char> FsFileReadBytes(const std::string& path);
	virtual std::vector<std::string> FsFilesInPath(const std::string& path);
	virtual std::string FsGetTempPath();
	virtual std::string GetPrivilegedDataDir();
	virtual std::vector<std::string> FsGetEnvPath();
	virtual std::string FsGetRealPath(std::string path);
	virtual bool FsFileIsExecutable(std::string path);
	virtual bool FsFileEnsureRootOnly(std::string path);
	virtual bool FsFileMakeRunnable(const std::string& path);
	virtual bool FsFileIsRootOnly(std::string path);
	virtual bool FsDirectoryEnsureRootOnly(std::string path);
	virtual bool FsDirectoryIsRootOnly(std::string path);

	// IPC transport: named pipe.
	virtual void TransportListen();
	virtual bool TransportAccept();
	virtual int TransportGetClientProcessId();
	virtual std::string TransportGetClientUserId();
	virtual int TransportRead(char* buffer, int maxLen);
	virtual int TransportWrite(const char* buffer, int len);
	virtual void TransportClientClose();
	virtual void TransportServerClose();
	// Read from the pipe; with a timeout other than INFINITE, -1 when nothing arrives in time.
	int PipeRead(char* buffer, int maxLen, DWORD timeoutMs);

	virtual std::string StringEnsureInterfaceName(const std::string& str);

	// Virtual Pure, Other
protected:
	virtual bool SystemWideDataSet(const std::string& key, const std::string& value);
	virtual std::string SystemWideDataGet(const std::string& key, const std::string& def);
	virtual bool SystemWideDataDel(const std::string& key);
	virtual bool SystemWideDataClean();
	virtual std::string CheckExecutablePathPermissions(const std::string& path);
	virtual std::string CheckDirectoryRootOnlyIssues(const std::string& path);
	// Owner and access list of one object. ancestor: a folder above the one being judged, where only the rights
	// that replace an entry of the path count.
	std::string CheckObjectAdminOnlyIssues(const std::string& path, bool ancestor);
	virtual std::string CheckInPlaceIssues(const std::string& path);

	// IPC transport state
private:
	HANDLE m_ipcPipe = INVALID_HANDLE_VALUE; // single instance: server handle is also the connection
	std::string m_ipcPending;                // bytes read by TransportGetClientUserId, returned first by TransportRead

	// Protected
protected:

	typedef struct ExecInfo {
		std::string lastError = "";
		DWORD lastErrorCode = 0;
		pid_t pid = 0;
		PROCESS_INFORMATION processInfo{};
		STARTUPINFOW startupInfo{};
		HANDLE stdoutReadHandle = NULL;
		HANDLE stderrReadHandle = NULL;
	} t_shellinfo;
		
	std::string GetLastErrorAsString();
	void ExecArg(const std::wstring& arg, std::wstring& cmdline);
	t_shellinfo ExecStart(const std::string& path, const std::vector<std::string>& args);
	DWORD ExecEnd(t_shellinfo info);
	void ExecCleanup(t_shellinfo info);
	int SetInterfaceMetric(const int index, const std::string layer, const int value);

	bool ServiceGenericDelete(const std::string& id);

	// Enables or disables a privilege held by the token of this process; false if the token does not hold it.
	bool PrivilegeSet(const wchar_t* name, bool enable);

	// Privileged data directory (GetPrivilegedDataDir and below): every level must be a real directory owned by
	// SYSTEM, Administrators, TrustedInstaller or the owner this process gives to new objects. Any other object
	// at a level is moved aside, never entered: its owner can always reopen its DACL.
	enum PrivilegedLevelState { PrivilegedLevelMissing, PrivilegedLevelTrusted, PrivilegedLevelForeign, PrivilegedLevelError };
	bool PrivilegedDataPathIs(const std::wstring& pathW);
	std::vector<std::wstring> PrivilegedDataLevels(const std::wstring& pathW);
	bool FsOwnerIsTrusted(PSID pSidOwner);
	PACL FsRootOnlyDaclCreate();
	PrivilegedLevelState FsPrivilegedLevelCheck(const std::wstring& pathW, PSECURITY_DESCRIPTOR pSecurityDescriptorApply);
	bool FsPrivilegedMoveAside(const std::wstring& pathW);
	bool FsPrivilegedLevelEnsure(const std::wstring& pathW, PSECURITY_DESCRIPTOR pSecurityDescriptor);
	bool FsPrivilegedDirectoryEnsure(const std::string& path);

	std::string GetBundledInfPath(const std::string& driver);
	std::string DriverBundledVersion(const std::string& driver);
	std::string DriverInstall(const std::string& driver);
	std::string DriverUninstall(const std::string& driver);

	std::string NetworkAdapterCreate(const std::string& driver, const std::string& name);
	bool NetworkAdapterDelete(const std::string& id);
	void NetworkAdapterDeleteAll();

	// WireGuard
	bool WireGuardParseInetCidr(const std::string& token, ADDRESS_FAMILY& family, IN_ADDR& v4, IN6_ADDR& v6, BYTE& cidr);
	bool WireGuardParseEndpoint(const std::string& endpoint, SOCKADDR_INET& out);

	// Public
public:	
	static std::wstring StringUTF8ToWString(const std::string& str);
	static std::string StringWStringToUTF8(const std::wstring& str);
};
