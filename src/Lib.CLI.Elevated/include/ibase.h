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

#include <atomic>
#include <iostream>
#include <string>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

// Platform specific
// Note: path are always std::string utf8. In Windows, are converted to wstring when need.
#if defined(WIN32) || defined(_WIN32) || defined(__WIN32__) || defined(__NT__)
#define EDDIE_PLATFORM_WINDOWS
#include "Windows.h"
typedef long pid_t;
typedef unsigned int uint;
typedef unsigned long ulong;
typedef int socklen_t;
const std::string FsPathSeparator = "\\";
const std::string FsEndLine = "\r\n";
#else
typedef int HSOCKET;
const std::string FsPathSeparator = "/";
const std::string FsEndLine = "\n";
#endif

#define NETBUFSIZE 256*256*10 // Maximum size of a single IPC command/buffer

// Exit codes of a failed "service=install" run; the client maps them to a log message (Lib.Platform.Windows, SetServiceImpl).
const int ServiceInstallExitFail = 1;
const int ServiceInstallExitLauncherCopyFail = 2;
const int ServiceInstallExitLauncherNotRootOnly = 3;

#include "ping.h"

class IBase;

class Pinger : public PingEngine
{
protected:
	virtual void OnResponse(const uint16_t& id, const int& result);

public:
	IBase* m_pBase = NULL;
	std::string m_commandId;
};

class ExecResult
{
public:

	std::string path;
	std::vector<std::string> args;
	std::string out;
	std::string err;
	int exit = 1;
};

class IBase
{
private:
	std::string m_elevatedVersion = "v1379";

	std::string m_session_key;
	std::mutex m_mutex_inout;
	std::atomic<bool> m_clientConnected{ false }; // written by the main loop and by SendMessage, read by command threads
	bool m_debug = false;
	time_t m_lastModified = 0;
	std::map<pid_t, bool> m_pidManaged;
	std::string m_launchMode;
	int m_spotClientPid = 0; // spot mode: PID of the authorized client, bound at launch (spot_client_pid arg)
	bool m_singleConnMode = false;
	Pinger m_pinger;
	std::string m_stagingDir;
	std::string m_runtimeDir;
	std::string m_stateDir;
	std::mutex m_wireguardMutex; // guards m_wireguardRunning and m_wireguardStopRequests
	std::set<std::string> m_wireguardRunning;
	std::set<std::string> m_wireguardStopRequests;
	std::mutex m_keypairMutex; // guards m_keypair
	std::map<std::string, std::string> m_keypair; // OpenVPN / Hummingbird processes by key, see ProcessRegister

	std::mutex m_clientFilesMutex; // guards m_clientFiles
	std::map<std::string, std::vector<std::string>> m_clientFiles; // files handed over by the client, by connection id, see ClientFileCreate
	unsigned long m_clientFilesCounter = 0; // part of the file name: never the same name twice
	std::atomic<unsigned int> m_session{ 0 }; // client session, incremented at every accept; command threads keep theirs
	std::mutex m_pingEngineMutex; // held by the running ping engine: one engine at a time

protected:
	std::map<std::string, std::string> m_cmdline;
	int m_serviceInstallExitCode = ServiceInstallExitFail; // exit code of "service=install" when ServiceInstall fails

	// Engine
public:
	int AppMain(int argc, char* argv[]);
	virtual int AppMain(const std::vector<std::string>& args);
	void MainDo(const std::string& commandId, const std::string& command, std::map<std::string, std::string>& params);

	// Engine, Protected
protected:
	std::string GetLaunchMode();
	void SetLaunchMode(const std::string& mode);
	int GetSpotClientPid();
	void LogFatal(const std::string& msg);
	void LogRemote(const std::string& msg);
	void LogLocal(const std::string& msg);
	void LogDebug(const std::string& msg);
	void LogDevDebug(const std::string& msg);
	void ReplyPID(int pid);

	// Engine, Public
public:
	void ReplyCommand(const std::string& commandId, const std::string& data);

	// Engine, Private
private:
	void ReplyException(const std::string& id, const std::string& message);
	void EndCommand(const std::string& id);
	void SendMessage(const std::string& message);
	void EnsureRuntimeDirReady();
	void EnsureStateDirReady();
	void StagingCleanup();
	void RuntimeCleanup();
	void StateCleanup();

	// Virtual
protected:
	virtual int Main();
	virtual void Idle();
	virtual void Do(const std::string& id, const std::string& command, std::map<std::string, std::string>& params);
	virtual bool IsStopRequested();

	virtual std::string GetServiceId();
	virtual std::string GetServiceName();
	virtual std::string GetServiceDesc();
	virtual bool IsServiceInstalled();
	virtual bool ServiceInstall();
	virtual bool ServiceUninstall();
	virtual bool ServiceReinstall();	
	virtual bool FullUninstall();

	virtual bool IntegrityCheckUpdate(const std::string mode);
	virtual void IntegrityCheckClean(const std::string mode);
	virtual std::string IntegrityCheckRead(const std::string mode);
	virtual std::string IntegrityCheckBuild(const std::string& dir); // dir: the folder to list
	// denyReason, when provided, receives a short description of the failed check.
	virtual bool IntegrityCheckFileKnown(const std::string& path, std::string* denyReason = NULL);
	// Folder the clients of this helper run from: the folder of the helper, or, for the copy run by a service
	// installed from a folder that is not root-only (see ServiceDirPrepare), the folder it was installed from.
	std::string GetClientDir();

	// Users allowed to use the service. A user is added when one of its clients passes a spot elevation, which
	// requires administrator authentication; the super user is always allowed.
	bool ServiceUserIsAllowed(const std::string& userId);
	void ServiceUserAllow(const std::string& userId);

	// Executable security
	bool IsRunnableExecutable(const std::string& path);
	bool IsSecureServiceLocation(const std::string& path);
	bool CanUseDirectPath(const std::string& path);
	// The folder this helper runs from can be used as it is (tools run in place, a service registered on it): the
	// helper and its folder pass CanUseDirectPath and CheckInPlaceIssues finds nothing. When false the folder is
	// treated as the folder of a user: staging, and a copy for a service (ServiceDirPrepare). It decides where the
	// helper runs from, never whether a tool may be run.
	bool CanRunInPlace();

	// Root-only machine-wide data directory (stage/, run/, state/, service/ are subdirs; on Linux it also holds
	// the file of SystemWideDataSet / SystemWideDataGet).
	// OS-specific: /var/lib/eddie-vpn (Linux), /var/run/eddie-vpn (macOS), C:\ProgramData\Eddie-VPN (Windows).
	// Privileged tools, with their libraries and drivers, among the files of the folder of the helper: by name prefix.
	bool IsBundledToolFileName(const std::string& file);
	bool StagingPrepare();
	void PrivilegedDataCleanup();

	std::string GetStagingDir();

	// A service installed from a folder that is not root-only runs a copy of the helper and of the bundled tools,
	// made at the install in a root-only folder that survives a restart: after the install the service runs and
	// loads nothing from the folder it was installed from.
	virtual std::string GetServiceDir();
	// moreFiles: other files of the folder of the helper to copy. Returns the path of the copy of the helper,
	// empty when the folder could not be prepared (nothing is left behind).
	std::string ServiceDirPrepare(const std::vector<std::string>& moreFiles = std::vector<std::string>());
	void ServiceDirRemove();
	bool IsServiceCopy(); // this helper is the copy run by such a service

	// Dedicated root-only directory for persistent privileged data (e.g. network lock rule
	// backups). Distinct from run/ (purged on startup) and from the system temp. Created and
	// secured root-only; contents survive elevated restarts until explicitly removed.
	// Linux: /run/eddie-vpn/state, emptied at every boot as the firewall rules its files belong to.
	virtual std::string GetStateDir();
	bool StatePrepare();

	// Dedicated root-only directory for transient privileged files (e.g. the OpenVPN config
	// materialized from the body received over IPC). Distinct from the system temp (world-writable)
	// and from the install directory. Created and secured root-only; purged on startup and removed
	// on shutdown so nothing survives a connection or a crash.
	std::string GetRuntimeDir();
	bool RuntimePrepare();

	// Transient files in the dedicated root-only runtime directory (see GetRuntimeDir).
	// Predictable names are safe: unprivileged users cannot access a root-only directory.
	std::string FsRuntimeTempPath(const std::string& filename);
	std::string FsWriteRootOnlyRuntimeFile(const std::string& filename, const std::string& body);

	std::string FsStatePath(const std::string& filename);
	std::string FsWriteRootOnlyStateFile(const std::string& filename, const std::string& body);

	virtual std::string GetProcessPathCurrent();
	virtual std::string GetProcessPathCurrentDir();
	virtual time_t GetProcessModTimeStart();
	virtual time_t GetProcessModTimeCurrent();
	
	virtual std::vector<std::string> GetNetworkInterfacesNames();	

	virtual std::string GetTempPath(const std::string& filename);

	// Virtual Pure, OS
protected:
	virtual bool IsRoot() = 0;
	virtual void Sleep(int ms) = 0;
	virtual uint64_t GetTimestampUnixUsec() = 0;
	virtual std::string GetDevLogPath() = 0; // Debug-only developer log file path

	virtual pid_t GetCurrentProcessId() = 0;
	virtual pid_t GetParentProcessId() = 0;
	virtual pid_t GetParentProcessId(pid_t pid) = 0;
	virtual std::string GetProcessPathOfId(pid_t pid) = 0;
	virtual std::string GetUserNameOfId(const std::string& userId) = 0; // login name of a user id; empty if unknown, or where ids are never reused (Windows)
	virtual bool IsSuperUserId(const std::string& userId) = 0;          // root (POSIX), LocalSystem (Windows)
	virtual void KillProcess(const std::string& signal, pid_t pid) = 0;
	virtual std::string GetCmdlineOfProcessId(pid_t pid) = 0;
	virtual std::string GetWorkingDirOfProcessId(pid_t pid) = 0;
	virtual void SetEnv(const std::string& name, const std::string& value) = 0;
	virtual int ExecRaw(const std::string& path, const std::vector<std::string>& args, const bool stdinWrite, const std::string& stdinBody, std::string& stdOut, std::string& stdErr, const bool log) = 0;
	virtual bool FsDirectoryCreate(const std::string& path) = 0;
	virtual bool FsFileExists(const std::string& path) = 0;
	virtual bool FsDirectoryExists(const std::string& path) = 0;
	virtual bool FsFileDelete(const std::string& path) = 0;
	virtual bool FsDirectoryDelete(const std::string& path, bool recursive) = 0;	
	virtual bool FsFileMove(const std::string& source, const std::string& destination) = 0;
	virtual bool FsFileCopy(const std::string& source, const std::string& destination) = 0;	
	virtual std::string FsFileReadText(const std::string& path) = 0;
	virtual std::vector<char> FsFileReadBytes(const std::string& path) = 0;
	virtual std::vector<std::string> FsFilesInPath(const std::string& path) = 0;
	virtual std::string FsGetTempPath() = 0;
	virtual std::string GetPrivilegedDataDir() = 0;
	virtual std::vector<std::string> FsGetEnvPath() = 0;
	virtual std::string FsGetRealPath(std::string path) = 0;
	virtual bool FsFileIsExecutable(std::string path) = 0;
	virtual bool FsFileEnsureRootOnly(std::string path) = 0;
	virtual bool FsFileMakeRunnable(const std::string& path) = 0; // root-owned + executable (no-op where not applicable)
	virtual bool FsFileIsRootOnly(std::string path) = 0;
	virtual bool FsDirectoryEnsureRootOnly(std::string path) = 0;
	virtual bool FsDirectoryIsRootOnly(std::string path) = 0;

	// IPC transport (AF_UNIX on POSIX, named pipe on Windows). Implemented per-OS so Main() stays transport-agnostic.
	virtual void TransportListen() = 0;                           // create+bind+listen; throws on failure
	virtual bool TransportAccept() = 0;                           // block until a client connects; false if stop requested
	virtual int TransportGetClientProcessId() = 0;               // peer PID of the connected client (0 if unknown)
	virtual std::string TransportGetClientUserId() = 0;          // user of the connected client, attested by the OS: UID (POSIX), SID (Windows); empty if unknown
	virtual int TransportRead(char* buffer, int maxLen) = 0;     // >0 bytes read, 0 peer closed, <0 error
	virtual int TransportWrite(const char* buffer, int len) = 0; // bytes written, <0 error
	virtual void TransportClientClose() = 0;                     // drop the current client connection
	virtual void TransportServerClose() = 0;                     // close the listener and cleanup

	virtual std::string StringEnsureInterfaceName(const std::string& str) = 0;

	// Virtual Pure, Other
protected:
	virtual bool SystemWideDataSet(const std::string& key, const std::string& value) = 0;
	virtual std::string SystemWideDataGet(const std::string& key, const std::string& def) = 0;
	virtual bool SystemWideDataDel(const std::string& key) = 0;
	virtual bool SystemWideDataClean() = 0;
	virtual std::string CheckExecutablePathPermissions(const std::string& path) = 0;
	virtual std::string CheckDirectoryRootOnlyIssues(const std::string& path) = 0; // empty when FsDirectoryIsRootOnly would be true
	// What lets an account other than the system and its administrators replace the file at 'path' although
	// CanUseDirectPath accepts it: the folders above its folder; on Windows also the owners and the rights that
	// delete or re-permission. Empty when nothing is found.
	virtual std::string CheckInPlaceIssues(const std::string& path) = 0;

	// Utils filesystem
protected:
	bool FsFileWriteText(const std::string& path, const std::string& body);
	bool FsFileAppendText(const std::string& path, const std::string& body);
	std::string FsFileGetExtension(const std::string& path);
	std::string FsFileGetDirectory(const std::string& path);
	std::string FsFileSHA256Sum(const std::string& path);
	std::string FsLocateExecutable(const std::string& name, const bool throwException = true, const bool includeElevatedPath = false);

	// Utils string - Maybe in some class, but we prefer to leave code much simply as possible
protected:
	std::string StringReplaceAll(const std::string& str, const std::string& from, const std::string& to);
	std::string StringExtractBetween(const std::string& str, const std::string& from, const std::string& to);
	std::vector<std::string> StringToVector(const std::string& s, const char c, bool autoTrim = true);
	std::string StringFromVector(const std::vector<std::string>& v, const std::string& delimiter);
	std::string StringFrom(const int& i);
	int StringToInt(const std::string& s);
	unsigned long StringToULong(const std::string& s);
	bool StringStartsWith(const std::string& s, const std::string& f);
	bool StringEndsWith(const std::string& s, const std::string& f);
	bool StringContain(const std::string& s, const std::string& f);
	bool StringVectorsEqual(const std::vector<std::string>& v1, const std::vector<std::string>& v2);
	bool StringVectorsEqualOrdered(const std::vector<std::string>& v1, const std::vector<std::string>& v2);
	std::string StringTrim(const std::string& s, const std::string& chars);
	std::string StringTrim(const std::string& s);
	std::string StringToLower(const std::string& s);	
	std::string StringPruneCharsNotIn(const std::string& str, const std::string& allowed);
	std::string StringDeleteLinesContain(const std::string& str, const std::string& search);
	std::string StringEnsureAlphaNumeric(const std::string& str);
	std::string StringEnsureAsciiName(const std::string& str);
	std::string StringEnsureHex(const std::string& str);
	std::string StringEnsureCidr(const std::string& str);
	std::string StringEnsureFileName(const std::string& str);
	std::string StringEnsureDirectoryName(const std::string& str);
	std::string StringEnsureIpAddress(const std::string& str);
	std::string StringEnsureNumericInt(const std::string& str);
	std::string StringEnsureQuote(const std::string& str);
	std::string StringBase64Encode(const std::string& str);
	std::string StringBase64Decode(const std::string& str);
	std::string StringXmlEncode(const std::string& str);
	std::string StringHexEncode(const unsigned char* buf, const size_t s);
	std::string StringHexEncode(const std::vector<char>& bytes);
	std::string StringSHA256(const std::string& str);
	bool StringIsIPv4(const std::string& ip);
	bool StringIsIPv6(const std::string& ip);
	std::string StringIpRemoveInterface(const std::string& ip);

	// Utils JSON (avoid library until our usage keep simple)
	std::string JsonEncode(const std::string& v);
	std::string JsonFromKeyPairs(std::map<std::string, std::string>& kp);

	// Utils other
	std::string SHA256(const unsigned char* pBuf, const unsigned long s);
	unsigned long GetTimestampUnix();
	std::map<std::string, std::string> IniConfigToMap(const std::string& ini, std::string sectionKeySeparator = ".", bool convertKeyToLower = true);
	std::map<std::string, std::string> ParseCommandLine(const std::vector<std::string>& args);
	bool StringHasControlChars(const std::string& str);
	std::vector<std::string> ParseOpenVpnConfigLine(const std::string& line);
	std::string NormalizeOpenVpnDirectiveName(const std::string& token);
	bool IsOpenVpnDirectiveRefused(const std::string& name);
	bool IsOpenVpnSetenvNameAllowed(const std::string& name);
	std::string CheckValidOpenVpnConfigFile(const std::string& path);
	// clientFiles: the only files that a directive reading a file may name (see ClientFileCreate).
	std::string CheckValidOpenVpnConfigContent(const std::string& body, const std::vector<std::string>& clientFiles = std::vector<std::string>());
	std::string CheckValidHummingbirdConfigFile(const std::string& path);
	std::string CheckValidWireGuardConfig(const std::string& config);

	// Materialize a config received over IPC into the dedicated root-only runtime directory and
	// return its path. Fail-closed: throws if the runtime directory cannot be secured. The caller
	// is responsible for deleting the returned file when done.
	std::string FsWriteRootOnlyTempConfig(const std::string& prefix, const std::string& id, const std::string& ext, const std::string& body);
	void PidAdd(pid_t pid);
	void PidRemove(pid_t pid);
	bool PidManaged(pid_t pid);

	// OpenVPN / Hummingbird processes started by command threads, by key ("openvpn_pid_<id>"); the main loop
	// stops them when the client disconnects.
	bool ProcessRegister(const std::string& key, pid_t pid); // false when the client already disconnected: the caller stops the process
	pid_t ProcessFind(const std::string& key); // 0 when not registered
	void ProcessUnregister(const std::string& key);
	std::vector<pid_t> ProcessUnregisterAll();

	// Files that the configuration of an OpenVPN / Hummingbird connection names (certificates, keys, CRL, user
	// and password of the VPN or of a proxy, key passphrase): written here, in the root-only runtime directory,
	// from content sent by the client, which reads its own files with its own privileges. A configuration may
	// name only these files in the directives that read a file (see CheckValidOpenVpnConfigContent). Deleted
	// when the command that starts the process of the connection ends, when one of them cannot be created and
	// when the client disconnects.
	std::string ClientFileCreate(const std::string& id, const std::string& content); // path of the new file
	std::vector<std::string> ClientFilesList(const std::string& id);
	void ClientFilesDelete(const std::string& id);
	void ClientFilesDeleteAll();

	// WireGuard tunnel threads, by session id: a thread registers at start and unregisters after
	// removing its interface; it exits when a stop is requested for its id.
	bool WireGuardSessionStart(const std::string& id); // false when a session with this id is already running
	void WireGuardSessionEnd(const std::string& id);
	void WireGuardStopRequest(const std::string& id);
	bool WireGuardIsStopRequested(const std::string& id);
	bool WireGuardStopAll(int timeoutMs); // stop every running session and wait; false on timeout

	// Registers a WireGuard session for the lifetime of the object, also when the thread leaves by an exception.
	// Throws when a session with the same id is already running (nothing registered, so nothing to unregister).
	class WireGuardSession
	{
	public:
		WireGuardSession(IBase* base, const std::string& id) : m_base(base), m_id(id)
		{
			if (m_base->WireGuardSessionStart(m_id) == false)
				m_base->ThrowException("WireGuard session already running");
		}
		~WireGuardSession() { m_base->WireGuardSessionEnd(m_id); }
	private:
		IBase* m_base;
		std::string m_id;
	};

	// Helper
	void ThrowException(const std::string& message);		
	ExecResult ExecEx(const std::string& path, const std::vector<std::string>& args);
	ExecResult ExecEx(const std::string& path, const std::vector<std::string>& args, bool log);
	ExecResult ExecEx(const std::string& path, const std::vector<std::string>& args, const std::string& stdinput);
	std::string GetExecResultReport(const ExecResult& result);
};





void ThreadCommand(IBase* impl, const std::string id, const std::string command, std::map<std::string, std::string> params, unsigned int session);
