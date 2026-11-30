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

#include "ibase.h"

class IPosix : public IBase
{
protected:

	virtual void Idle();
	virtual void Do(const std::string& id, const std::string& command, std::map<std::string, std::string>& params);
	virtual bool IsStopRequested();
	// SIGTERM handler (service stop or restart, shutdown, the self-stop of Idle): the main loop ends after the
	// normal client cleanup. Called once by Impl::Main, before any thread starts.
	void StopSignalInstall();

	// Virtual Pure, OS
protected:
	virtual bool IsRoot();
	virtual void Sleep(int ms);
	virtual uint64_t GetTimestampUnixUsec();
	virtual std::string GetDevLogPath();
	virtual pid_t GetCurrentProcessId();
	virtual pid_t GetParentProcessId();
	virtual pid_t GetParentProcessId(pid_t pid);
	virtual bool IsSuperUserId(const std::string& userId);
	virtual void KillProcess(const std::string& signal, pid_t pid);
	virtual std::string GetCmdlineOfProcessId(pid_t pid);
	virtual std::string GetWorkingDirOfProcessId(pid_t pid);
	virtual void SetEnv(const std::string& name, const std::string& value);
	virtual int ExecRaw(const std::string& path, const std::vector<std::string>& args, const bool stdinWrite, const std::string& stdinBody, std::string& stdOut, std::string& stdErr, const bool log = true);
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

	// IPC transport: AF_UNIX socket.
	virtual void TransportListen();
	virtual bool TransportAccept();
	virtual int TransportGetClientProcessId();
	virtual std::string TransportGetClientUserId();
	virtual int TransportRead(char* buffer, int maxLen);
	virtual int TransportWrite(const char* buffer, int len);
	virtual void TransportClientClose();
	virtual void TransportServerClose();
	// Socket helpers used by the AF_UNIX transport methods above.
	bool SocketIsValid(HSOCKET s);
	void SocketBlockMode(HSOCKET s, bool block);
	void SocketClose(HSOCKET s);
	int SocketGetLastErrorCode();
	// Per-OS bits extracted from the AF_UNIX transport methods.
	virtual std::string GetIpcRuntimeDir();      // runtime directory hosting the socket
	virtual int GetSocketPeerPid(HSOCKET s) = 0; // peer pid from kernel socket credentials
	virtual bool GetSocketPeerUid(HSOCKET s, uid_t& uid) = 0; // peer uid from kernel socket credentials; false if unknown

	virtual std::string StringEnsureInterfaceName(const std::string& str);

	// Virtual Pure, Other
protected:
	virtual bool SystemWideDataSet(const std::string& key, const std::string& value);
	virtual std::string SystemWideDataGet(const std::string& key, const std::string& def);
	virtual bool SystemWideDataDel(const std::string& key);
	virtual bool SystemWideDataClean();
	// Replaces the system-wide data file through a temporary file in the same directory: on any failure the
	// previous file is left as it was.
	bool SystemWideDataWrite(const std::string& path, const std::string& content);
	virtual std::string CheckExecutablePathPermissions(const std::string& path);
	virtual std::string CheckDirectoryRootOnlyIssues(const std::string& path);
	virtual std::string CheckInPlaceIssues(const std::string& path);
	virtual std::string SystemWideDataPath() = 0;

	// IPC transport state
protected:
	HSOCKET m_ipcServer = 0;
	HSOCKET m_ipcClient = 0;
	std::string m_ipcSockPath;

	// Utils filesystem
protected:

};
