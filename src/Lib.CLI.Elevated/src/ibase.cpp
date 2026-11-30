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

#include <sys/stat.h>
#include <sys/types.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <signal.h>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(WIN32) || defined(_WIN32) || defined(__WIN32__) || defined(__NT__)	
#pragma warning(disable:4996)
#else
#include <unistd.h> // read, write, close
#endif

#include "../include/ibase.h"

#include "../../../dependencies/base64/base64.h"
#include "../../../dependencies/sha256/sha256.h"

#define IPC_MAX_REPLY_SIZE (4 * 1024 * 1024)

// Client session of the calling command thread, set by ThreadCommand; 0 on the main thread.
static thread_local unsigned int t_session = 0;

// False for a command thread of a client session that is no longer the current one.
static bool SessionIsCurrent(unsigned int current)
{
	return ((t_session == 0) || (t_session == current));
}

// --------------------------
// Engine
// --------------------------

int IBase::AppMain(int argc, char* argv[])
{
	std::vector<std::string> args;
	for (int c = 0; c < argc; c++)
		args.push_back(argv[c]);
	return AppMain(args);
}


int IBase::AppMain(const std::vector<std::string>& args)
{
	m_cmdline = ParseCommandLine(args);

	try
	{
		return Main();
	}
	catch (std::exception& ex)
	{
		LogLocal("Main exception: " + std::string(ex.what()));
		return 1;
	}
	catch (...)
	{
		LogLocal("Main exception: Unknown");
		return 1;
	}
}

void IBase::MainDo(const std::string& commandId, const std::string& command, std::map<std::string, std::string>& params)
{
	try
	{
		if (m_session_key == "")
		{
			if (command == "session-key")
			{
				std::string clientVersion = "";
				if (params.find("version") != params.end())
					clientVersion = params["version"];

				if (clientVersion != m_elevatedVersion)
				{
					LogLocal("Handshake rejected: version mismatch (elevated " + m_elevatedVersion + ", client " + clientVersion + ")");
					ThrowException("Version mismatch");
				}

				if (params.find("path") != params.end()) // 2.24.5
				{
					if (GetClientDir() != params["path"])
					{
						// This occur for example if Eddie in installed and service active, but another portable is running.
						// Basically this is not a problem, if ElevatedVersion above match.
						// But Security Hashes Checks will fail.
						LogLocal("Handshake rejected: path mismatch (elevated " + GetClientDir() + ", client " + params["path"] + ")");
						ThrowException("Path mismatch");
					}
				}

				m_session_key = params["key"];
			}
			else
			{
				ReplyException(commandId, "Not init.");
			}
		}
		else if ((params.find("_token") == params.end()) || (m_session_key != params["_token"]))
		{
			ReplyException(commandId, "Not auth.");
		}
		else
		{
			m_debug = ((params.find("_debug") != params.end()) && (params["_debug"] == "1"));

			// Files handed over by the client for a connection (ClientFileCreate): deleted when the command that starts its
			// process ends, whatever the outcome, and when one of them cannot be created.
			const bool vpnStart = (((command == "openvpn") || (command == "hummingbird")) && (params["action"] == "start"));
			try
			{
				Do(commandId, command, params);
			}
			catch (...)
			{
				if ((vpnStart) || (command == "openvpn-file"))
					ClientFilesDelete(params["id"]);
				throw;
			}
			if (vpnStart)
				ClientFilesDelete(params["id"]);
		}
	}
	catch (std::exception& ex)
	{
		ReplyException(commandId, "Exception: " + std::string(ex.what()));
	}
	catch (...)
	{
		ReplyException(commandId, "Internal exception.");
	}

	EndCommand(commandId);
}



// --------------------------
// Engine, Protected
// --------------------------

std::string IBase::GetLaunchMode()
{
	return m_launchMode;
}

void IBase::SetLaunchMode(const std::string& mode)
{
	m_launchMode = mode;
}

int IBase::GetSpotClientPid()
{
	return m_spotClientPid;
}

void IBase::LogFatal(const std::string& msg)
{
	LogDebug("Fatal: " + msg);
	SendMessage("ee:fatal:" + base64_encode(msg));
}

void IBase::LogRemote(const std::string& msg)
{
	LogDevDebug("Remote:" + msg);

	SendMessage("ee:log:" + base64_encode(msg));
}

void IBase::LogLocal(const std::string& msg)
{
	LogDevDebug("Local:" + msg);

	// Removed in 2.19.7, otherwise dumped in CLI edition with sudoers user
	// Re-Added in 2.24.0
	std::cout << msg << std::endl;
}

void IBase::LogDebug(const std::string& msg)
{
	LogDevDebug("Debug:" + msg);

	if (m_debug)
	{
		try
		{
			LogRemote("Elevated: " + msg);
		}
		catch (const std::exception&)
		{
			// Ignore
		}
	}
}

void IBase::LogDevDebug(const std::string& msg)
{
#if defined(Debug) || defined(_DEBUG)
	std::string logPath = GetDevLogPath();
	if (FsFileExists(logPath))
	{
		FILE* f = fopen(logPath.c_str(), "a");
		if (f != NULL)
		{
			fprintf(f, "%lu - Elevated,PID: %d - %s%s", (unsigned long)GetTimestampUnix(), (int)GetCurrentProcessId(), msg.c_str(), FsEndLine.c_str());
			fclose(f);
		}
	}
#endif
}

void IBase::ReplyPID(int pid)
{
	SendMessage("ee:pid:" + base64_encode(std::to_string(pid)));
}

void IBase::ReplyCommand(const std::string& commandId, const std::string& data)
{
	SendMessage("ee:data:" + commandId + ":" + base64_encode(data));
}

// --------------------------
// Engine, Private
// --------------------------

void IBase::ReplyException(const std::string& commandId, const std::string& message)
{
	SendMessage("ee:exception:" + commandId + ":" + base64_encode(message));
}

void IBase::EndCommand(const std::string& commandId)
{
	SendMessage("ee:end:" + commandId);
}

void IBase::SendMessage(const std::string& message)
{
	// Never throws: a failed write means the client is gone, it is marked disconnected and later messages are dropped.
	// A command thread of a previous client session never writes to the current client.
	if ((m_clientConnected == false) || (SessionIsCurrent(m_session) == false))
		return;

	std::string sendBuffer = message + "\n";

	m_mutex_inout.lock();

	if ((m_clientConnected == false) || (SessionIsCurrent(m_session) == false))
	{
		m_mutex_inout.unlock();
		return;
	}

	if (sendBuffer.length() > IPC_MAX_REPLY_SIZE)
	{
		TransportClientClose();
		m_clientConnected = false;
		m_mutex_inout.unlock();
		LogLocal("Outgoing IPC message exceeds cap (" + std::to_string(sendBuffer.length()) + " bytes), client connection closed");
		return;
	}

	int nWrite = TransportWrite(sendBuffer.c_str(), (int)sendBuffer.length());

	if (nWrite < 0)
		m_clientConnected = false;

	m_mutex_inout.unlock();

	if (nWrite < 0)
		LogLocal("Error writing to the client, client marked disconnected");
}

// --------------------------
// Virtual
// --------------------------

int IBase::Main()
{
	// Checkings
	if (IsRoot() == false)
	{
		LogLocal("This application can't be run directly, it's used internally by Eddie. (not root)");
		return 1;
	}

	// Service install/uninstall request
	if (m_cmdline.find("service") != m_cmdline.end())
	{
		if (m_cmdline["service"] == "install")
		{
			if (ServiceInstall())
				return 0;
			else
			{
				LogLocal("Service install fail.");
				return m_serviceInstallExitCode;
			}
		}
		else if (m_cmdline["service"] == "uninstall-full") // Full uninstall request
		{
			if (FullUninstall())
				return 0;
			else
			{
				LogLocal("Service uninstall fail.");
				return 1;
			}
		}
		else if (m_cmdline["service"] == "uninstall") // Service uninstall request
		{
			if (ServiceUninstall())
				return 0;
			else
			{
				LogLocal("Service uninstall fail.");
				return 1;
			}
		}
		else
		{
			LogLocal("Unknown service request");
			return 1;
		}
	}

	m_lastModified = GetProcessModTimeCurrent();

	if ((m_cmdline.find("mode") != m_cmdline.end()) && (m_cmdline["mode"] == "spot"))
	{
		SetLaunchMode("spot");

		// Bind this one-time elevation to the client instance that launched it.
		if (m_cmdline.find("spot_client_pid") != m_cmdline.end())
			m_spotClientPid = StringToInt(m_cmdline["spot_client_pid"]);

		m_singleConnMode = true;

		// If launched in SPOT mode, if service was active, they not accept for some reason (generally upgrade and fail integrity check), so reinstall.
		ServiceReinstall();

		// Update Security Info
		if ((IntegrityCheckUpdate("spot") == false) && (CanRunInPlace() == false))
		{
			// In a writable layout the client gate compares this snapshot against the current
			// directory hashes: without it every client would be rejected as tampered.
			LogLocal("Elevated startup aborted: unable to store the integrity snapshot");
			return 1;
		}
	}
	else if ((m_cmdline.find("mode") != m_cmdline.end()) && (m_cmdline["mode"] == "service"))
	{
		SetLaunchMode("service");

		m_singleConnMode = false;
	}
	else
	{
		LogLocal("This application can't be run directly, it's used internally by Eddie. (unknown mode)");
		return 1;
	}

	// Stage privileged tools into a root-only directory when running from a writable
	// location, so every later exec/load resolves to a copy an unprivileged user cannot swap.
	// Fail-closed: if staging is required (writable layout) but cannot be secured, refuse to
	// start rather than run tools from a swappable directory (privilege-escalation race).
	if (StagingPrepare() == false)
	{
		LogLocal("Elevated startup aborted: privileged-tool staging failed");
		return 1;
	}

	// Prepare the dedicated root-only runtime directory (purge leftovers + secure). Non-fatal here:
	// nothing consumes it yet, and consumers enforce root-only at point of use. Status is reported
	// over IPC once a client connects (see below), not on plain stdout.
	RuntimePrepare();

	// Prepare the dedicated root-only state directory (secure, no purge). Non-fatal here:
	// network lock consumers enforce availability at point of use.
	StatePrepare();

	TransportListen();

	for (;;)
	{
		if (IsStopRequested())
			break;

		m_session_key = "";
		m_clientConnected = false;
		char* buffer = (char*)malloc(NETBUFSIZE);
		if (buffer == NULL)
			break;

		LogDebug("Waiting for client");

		try
		{
			if (TransportAccept())
			{
				// New session under m_mutex_inout: a thread of the previous session inside SendMessage cannot
				// pass its checks once the new client can be written to.
				m_mutex_inout.lock();
				m_session++;
				m_clientConnected = true;
				m_mutex_inout.unlock();

				// Check allowed
				if(true)
				{
					int clientProcessId = TransportGetClientProcessId();

					if (clientProcessId == 0)
						ThrowException("Client not allowed: Cannot detect client process");

					std::string clientProcessPath = GetProcessPathOfId(clientProcessId);
					if (clientProcessPath == "")
						ThrowException("Client not allowed: Cannot detect client process path");

					// Service mode: only a user that has passed a spot elevation (registered below), or the super
					// user, may use the service. Any other user is refused here and its client falls back to spot.
					std::string clientUserId = TransportGetClientUserId();
					if (GetLaunchMode() == "service")
					{
						if (clientUserId == "")
							ThrowException("Client not allowed: Cannot detect client user");

						if (ServiceUserIsAllowed(clientUserId) == false)
						{
							LogLocal("Client rejected, user not authorized for the service: " + clientUserId);
							ThrowException("Client not allowed: user not authorized for the service");
						}
					}

					// Spot mode: the one-time elevation is bound to the client instance that launched it.
					// The expected client PID is passed at launch (spot_client_pid) and compared against the
					// kernel-attested peer PID of the connecting socket. This replaces the previous parent-chain
					// walk, which is unreliable when the launcher is not in the elevated process ancestry
					// (e.g. macOS AuthorizationExecuteWithPrivileges routes through security_authtrampoline).
					if (GetLaunchMode() == "spot")
					{
						if (GetSpotClientPid() == 0)
							ThrowException("Client not allowed: Spot mode, missing client PID binding");

						if (clientProcessId != GetSpotClientPid())
							ThrowException("Client not allowed: Spot mode, client PID mismatch");
					}

#if defined(Debug) || defined(_DEBUG)
#else
					if (true)
					{
						std::string integrityDenyReason = "";
						if (IntegrityCheckFileKnown(clientProcessPath, &integrityDenyReason) == false)
						{
							LogLocal("Client rejected, integrity check failed: " + integrityDenyReason + ". Client path: " + clientProcessPath + ", elevated path: " + GetProcessPathCurrent());
							ThrowException("Client not allowed: Integrity check failed (" + integrityDenyReason + ")");
						}
					}
#endif

					// Spot mode: this client was started by a user and has passed an administrator elevation.
					if ((GetLaunchMode() == "spot") && (clientUserId != ""))
						ServiceUserAllow(clientUserId);
				}

				ReplyPID(GetCurrentProcessId());

				LogRemote("Privileged tools run from: " + (m_stagingDir == "" ? "install directory (secure, no staging)" : "staging directory " + m_stagingDir));
				if ((m_stagingDir != "") && (CanUseDirectPath(GetProcessPathCurrent())))
					LogRemote("Install directory not used in place: " + CheckInPlaceIssues(GetProcessPathCurrent()));
				LogRemote("Runtime directory: " + (m_runtimeDir == "" ? "not available" : m_runtimeDir));

				//char buffer[NETBUFSIZE];
				std::memset(buffer, 0, NETBUFSIZE);
				uint bufferPos = 0;
				bool clientStop = false;

				for (;;)
				{
					if (clientStop)
						break;

					if (IsStopRequested())
						break;

					int nMaxRead = NETBUFSIZE - bufferPos;
					if (nMaxRead <= 0) {
						ThrowException("Unexpected, command too big");
					}

					int n = TransportRead(buffer + bufferPos, nMaxRead);
					if (n < 0) {
						ThrowException("Error reading from socket");
					}

					// LogDebug("Read socket " + std::to_string(n) + " bytes.");

					if (n == 0)
					{
						break;
					}

					bufferPos += n;

					for (;;)
					{
						uint bufferPosEndLine = 0;
						bool bufferPosEndLineFound = false;
						for (uint c = 0; c < bufferPos; c++)
						{
							if (buffer[c] == '\n')
							{
								bufferPosEndLine = c;
								bufferPosEndLineFound = true;
								break;
							}
						}

						if (bufferPosEndLineFound == false)
						{
							break;
						}
						else
						{
							std::string line(buffer, bufferPosEndLine);
							memcpy(&buffer[0], &buffer[0] + bufferPosEndLine + 1, bufferPos - (bufferPosEndLine + 1));
							bufferPos -= (bufferPosEndLine + 1);
							buffer[bufferPos] = 0;

							line = StringTrim(line);
							if (line.empty() || !StringStartsWith(line, "command:"))
							{
								LogLocal("Client protocol rejected");
								clientStop = true;
								break;
							}

							// Process command
							std::map<std::string, std::string> params;

							std::string::size_type pos = 0;

							for (;;)
							{
								std::string::size_type keyEnd = line.find(':', pos);
								if (keyEnd == std::string::npos)
									break;
								std::string::size_type valueEnd = line.find(';', keyEnd + 1);
								if (valueEnd == std::string::npos)
									break;

								std::string key = line.substr(pos, keyEnd - pos);
								std::string value = line.substr(keyEnd + 1, valueEnd - keyEnd - 1);
								value = base64_decode(value);

								params[key] = value;

								pos = valueEnd + 1;
							}

							std::string id = "";
							if (params.find("_id") != params.end())
								id = params["_id"];
							std::string command = "";
							if (params.find("command") != params.end())
								command = params["command"];

							if (command == "exit")
							{
								clientStop = true;
							}
							else if (command != "")
							{
								bool logDebug = true;
								if (command == "ping") logDebug = false; // Too much
								if (command == "dns-switch-rename-do") logDebug = false; // Too much
								if (logDebug)
									LogDebug("Command:" + command);

								std::thread t = std::thread(ThreadCommand, this, id, command, params, (unsigned int)m_session);
								t.detach();
							}
						}
					}
				}
			}
		}
		catch (const std::exception& ex)
		{
			LogFatal(std::string(ex.what()));
		}
		catch (...)
		{
			LogFatal(std::string("Unknown exception"));
		}

		LogDebug("Client soft disconnected");

		// Marked disconnected before the transport is closed: command threads drop their replies instead of writing on it.
		// The close waits under m_mutex_inout for a reply already being written by SendMessage.
		m_clientConnected = false;
		m_mutex_inout.lock();
		TransportClientClose();
		m_mutex_inout.unlock();

		// OpenVPN / Hummingbird processes still running (for example the UI was terminated) are stopped. Taken after
		// m_clientConnected is cleared: a process registered later is stopped by its own thread (ProcessRegister).
		std::vector<pid_t> processes = ProcessUnregisterAll();
		for (std::vector<pid_t>::const_iterator it = processes.begin(); it != processes.end(); ++it)
			KillProcess("sigint", *it);

		// WireGuard tunnels run in their own command threads: stop them and wait until each one has
		// removed its interface, before accepting another client or exiting (spot mode).
		if (WireGuardStopAll(10000) == false)
			LogLocal("WireGuard tunnel still running 10 seconds after the client disconnected");

		// Files handed over by this client: the next client must not be able to name them.
		ClientFilesDeleteAll();

		// The ping engine of the session stops within about a second once the client is marked disconnected.
		{
			std::lock_guard<std::mutex> pingEngineEnded(m_pingEngineMutex);
		}

		free(buffer);

		if (m_singleConnMode)
			break;
	}

	LogDebug("Closing");

	TransportServerClose();

	PrivilegedDataCleanup();

	if (m_singleConnMode)
	{
		if (GetLaunchMode() == "service")
		{
			ServiceUninstall();
		}

		IntegrityCheckClean(GetLaunchMode());
	}

	return 0;
}

void IBase::Idle()
{
}

void IBase::Do(const std::string& commandId, const std::string& command, std::map<std::string, std::string>& params)
{
	if (command == "exit")
	{
	}
	else if (command == "service-conn-mode")
	{
		if (params.find("mode") != params.end())
			m_singleConnMode = (params["mode"] == "single");
	}
	else if (command == "ping-request")
	{
		uint16_t id = StringToInt(params["id"]);
		std::string ip = StringEnsureIpAddress(params["ip"]);
		int timeoutMs = StringToInt(params["timeout"]);

		m_pinger.Request(id, ip, timeoutMs, "");
	}
	else if (command == "ping-engine")
	{
		// One engine at a time: the engine of a new client session waits until the previous one has stopped.
		// It runs until its client disconnects or another session starts.
		std::lock_guard<std::mutex> lock(m_pingEngineMutex);

		m_pinger.m_pBase = this;
		m_pinger.m_commandId = commandId;
		m_pinger.Start();

		for (;;)
		{
			int nPending = m_pinger.Check();

			int sleepMs = 1000; // one second
			if (nPending > 0)
				sleepMs = 1;
			Sleep(sleepMs);

			if (IsStopRequested())
				break;

			if ((m_clientConnected == false) || (SessionIsCurrent(m_session) == false))
				break;
		}

		m_pinger.Stop();
	}
	else if (command == "openvpn-file")
	{
		// 'content': the bytes of the file, base64.
		ReplyCommand(commandId, ClientFileCreate(params["id"], base64_decode(params["content"])));
	}
	else
	{
		ReplyException(commandId, "Unknown elevated command: " + command);
	}
}

bool IBase::IsStopRequested()
{
	return false;
}

std::string IBase::GetServiceId()
{
	return "EddieElevationService";
}

std::string IBase::GetServiceName()
{
	return "Eddie Elevation Service";
}

std::string IBase::GetServiceDesc()
{
	return "Eddie Elevation Service";
}

bool IBase::IsServiceInstalled()
{
	return false;
}

bool IBase::ServiceInstall()
{
	return false;
}

bool IBase::ServiceUninstall()
{
	return false;
}

bool IBase::ServiceReinstall()
{
	if (IsServiceInstalled())
	{
		return ServiceInstall();
	}
	else
	{
		return false;
	}
}

bool IBase::FullUninstall()
{
	bool result = true;
	if (!ServiceUninstall()) result = false;
	if (!SystemWideDataClean()) result = false;
	return result;
}

bool IBase::IntegrityCheckUpdate(const std::string mode)
{
	// List of hashes of the executables and libraries of the folder of the helper, stored when the helper is
	// started as spot (after an administrator elevation) and when the service is installed.
	// - Spot from a folder that is not root-only: the client gate compares it with the folder at every connection.
	// - Service installed from a folder that is not root-only: the service runs a copy (ServiceDirPrepare) and
	//   nothing from that folder; the client gate compares the list with the folder at every connection, to
	//   notice that it was updated after the install.
	// - Root-only folder: not compared.

	return SystemWideDataSet("integrity_" + mode, IntegrityCheckBuild(GetProcessPathCurrentDir()));
}

void IBase::IntegrityCheckClean(const std::string mode)
{
	SystemWideDataDel("integrity_" + mode);	
}

std::string IBase::IntegrityCheckRead(const std::string mode)
{
	return SystemWideDataGet("integrity_" + mode, "");
}

std::string IBase::IntegrityCheckBuild(const std::string& dir)
{
	std::string output;
	std::string checkPath = dir;
	std::vector<std::string> files = FsFilesInPath(checkPath);
	std::sort(files.begin(), files.end());
	for (std::vector<std::string>::const_iterator i = files.begin(); i != files.end(); ++i)
	{
		std::string file = *i;
		std::string filePathFull = checkPath + FsPathSeparator + file;

		std::string ext = "";
		std::string::size_type extPos = file.rfind('.');

		if (extPos != std::string::npos)
			ext = StringToLower(file.substr(extPos + 1));

		bool include = ((FsFileIsExecutable(filePathFull)) || (StringEndsWith(file, ".dll")) || (StringEndsWith(file, ".dylib")) || (StringEndsWith(file, ".so")) || (StringContain(file, ".so.")));

		if (StringStartsWith(file, "System.")) include = false; // Hack, dotnet7, avoid a lots of intermediary files

		if (include)
		{
			std::string sha256 = FsFileSHA256Sum(filePathFull);
			output += sha256 + ";" + filePathFull + "\n";
		}
	}
	return output;
}

bool IBase::IntegrityCheckFileKnown(const std::string& path, std::string* denyReason)
{
	if (FsFileExists(path) == false)
	{
		if (denyReason != NULL) *denyReason = "client not found";
		return false;
	}

	if (FsFileGetDirectory(path) != GetClientDir())
	{
		// Not Elevated Path
		if (denyReason != NULL) *denyReason = "client not in elevated directory";
		return false;
	}

	// Secure install (root-only file + dir): the co-located client cannot have been planted or
	// swapped by an unprivileged user, so the full-directory SHA256 recompute adds nothing. Skip it.
	if ((IsServiceCopy() == false) && (CanRunInPlace()))
		return true;

	// A service runs from a folder that can be used as it is, or is the copy made at the install. One registered
	// on a folder that no longer qualifies refuses its clients: they fall back to spot, and the spot helper
	// installs the service again, as a copy (ServiceReinstall).
	if ((GetLaunchMode() == "service") && (IsServiceCopy() == false))
	{
		if (denyReason != NULL) *denyReason = "service not in a root-only folder";
		return false;
	}

	std::string integrityKnown = IntegrityCheckRead(GetLaunchMode());
	if (integrityKnown == "")
	{
		if (denyReason != NULL) *denyReason = "integrity snapshot not stored";
		return false;
	}

	// Writable layout: recompute and compare the whole-directory hash against the stored snapshot
	// to detect a swapped client binary or an injected library since startup/install. For the copy
	// run by a service the folder is the one the service was installed from, and a difference means
	// that it was updated after the install: the client falls back to spot, which installs the
	// service again (ServiceReinstall).
	std::string integrityComputed = IntegrityCheckBuild(GetClientDir());
	if (integrityKnown != integrityComputed)
	{
		if (denyReason != NULL) *denyReason = "integrity snapshot mismatch";
		return false;
	}

	return true;
}

std::string IBase::GetClientDir()
{
	if (IsServiceCopy())
		return SystemWideDataGet("service_origin", "");

	return GetProcessPathCurrentDir();
}

bool IBase::ServiceUserIsAllowed(const std::string& userId)
{
	if (IsSuperUserId(userId))
		return true;

	// The login name stored with the id must still be the name of that id: an id given to a new account after
	// the authorized one was deleted is not allowed.
	std::string stored = SystemWideDataGet("service_user_" + userId, "");
	return ((stored != "") && (stored == "allowed:" + GetUserNameOfId(userId)));
}

void IBase::ServiceUserAllow(const std::string& userId)
{
	if (ServiceUserIsAllowed(userId))
		return;

	if (SystemWideDataSet("service_user_" + userId, "allowed:" + GetUserNameOfId(userId)) == false)
		LogLocal("Unable to store the service authorization of user " + userId);
}

// Executable security

bool IBase::IsRunnableExecutable(const std::string& path)
{
	// Safe to execute/load as root iff the file AND its parent directory are root-only, so an
	// unprivileged user cannot swap it (TOCTOU). Bundled tools are guaranteed this by staging
	// (or a secure install dir); system tools resolve from root-only $PATH dirs. The integrity
	// snapshot is not needed here: in a root-only directory only root can change the bytes.
	return CanUseDirectPath(path);
}

bool IBase::IsSecureServiceLocation(const std::string& path)
{
	// The service repeatedly launches this binary as root: both the file and its directory
	// must be root-only, otherwise the binary could be swapped between launches.
	return CanUseDirectPath(path);
}

bool IBase::CanUseDirectPath(const std::string& path)
{
	// True when both the file and its directory are root-only: the executable can be run
	// in place without staging, with no writable-path TOCTOU window.
	return FsFileIsRootOnly(path) && FsDirectoryIsRootOnly(FsFileGetDirectory(path));
}

bool IBase::CanRunInPlace()
{
	std::string path = GetProcessPathCurrent();
	if (CanUseDirectPath(path) == false)
		return false;

	// The copy run by a service: made by ServiceDirPrepare in a folder of the helper, checked there.
	if (FsFileGetDirectory(path) == GetServiceDir())
		return true;

	return (CheckInPlaceIssues(path) == "");
}

bool IBase::IsBundledToolFileName(const std::string& file)
{
	// OS-agnostic: covers .exe, extensionless POSIX names, .so/.dylib/.dll and driver files alike.
	if (StringStartsWith(file, "openvpn")) return true;
	if (StringStartsWith(file, "hummingbird")) return true;
	if (StringStartsWith(file, "wireguard")) return true;
	if (StringStartsWith(file, "wg")) return true;
	if (StringStartsWith(file, "amnezia")) return true;
	if (StringStartsWith(file, "awg")) return true;
	if (StringStartsWith(file, "tapctl")) return true;
	if (StringStartsWith(file, "libssl")) return true;
	if (StringStartsWith(file, "libpkcs11")) return true;
	if (StringStartsWith(file, "liblzo")) return true;
	if (StringStartsWith(file, "liblz4")) return true;
	if (StringStartsWith(file, "libcrypto")) return true;
	if (StringStartsWith(file, "libnl")) return true;
	if (StringStartsWith(file, "libssp")) return true;
	if (StringStartsWith(file, "libcap")) return true;
	if (StringStartsWith(file, "ovpn-dco")) return true;
	if (StringStartsWith(file, "tap0901")) return true;
	return false;
}

bool IBase::StagingPrepare()
{
	// Per-launch-mode staging dir (.../stage/spot, .../stage/service): spot and service never share
	// a directory, so installing/uninstalling the service from a connected spot (or vice versa) cannot
	// purge or delete the other's staged tools. Only one spot per machine at a time is supported.
	std::string stagingBase = GetStagingDir();
	std::string stagingDir = stagingBase + FsPathSeparator + GetLaunchMode();

	// Purge only our own leftovers first: covers crashes and persistent backends (e.g. Windows ProgramData).
	FsDirectoryDelete(stagingDir, true);

	m_stagingDir = "";

	// Secure install (root-only elevated directory): run privileged tools in place, no staging needed.
	if (CanRunInPlace())
		return true;

	std::string srcDir = GetProcessPathCurrentDir();
	FsDirectoryCreate(GetPrivilegedDataDir());
	FsDirectoryCreate(stagingBase);                     // .../stage
	FsDirectoryCreate(stagingDir);                      // .../stage/<mode>
	if (FsDirectoryEnsureRootOnly(stagingDir) == false)
	{
		LogLocal("Staging: unable to secure directory " + stagingDir + ", refusing to start (running tools from a writable directory would re-open a privilege-escalation race)");
		FsDirectoryDelete(stagingDir, true);
		return false;
	}

	std::vector<std::string> files = FsFilesInPath(srcDir);
	for (std::vector<std::string>::const_iterator i = files.begin(); i != files.end(); ++i)
	{
		const std::string& file = *i;

		if (IsBundledToolFileName(file) == false)
			continue;

		std::string src = srcDir + FsPathSeparator + file;
		std::string dst = stagingDir + FsPathSeparator + file;
		if (FsFileCopy(src, dst) == false)
		{
			LogLocal("Staging: copy failed for " + file + ", refusing to start (running tools from a writable directory would re-open a privilege-escalation race)");
			FsDirectoryDelete(stagingDir, true);
			return false;
		}
		FsFileMakeRunnable(dst);
	}

	m_stagingDir = stagingDir;
	return true;
}

void IBase::StagingCleanup()
{
	std::string stagingDir = GetStagingDir() + FsPathSeparator + GetLaunchMode();
	if (m_stagingDir != "")
		stagingDir = m_stagingDir;

	m_stagingDir = "";

	if (FsDirectoryExists(stagingDir))
		FsDirectoryDelete(stagingDir, true);
}

void IBase::RuntimeCleanup()
{
	std::string runtimeDir = GetRuntimeDir();
	if (m_runtimeDir != "")
		runtimeDir = m_runtimeDir;

	m_runtimeDir = "";

	if (FsDirectoryExists(runtimeDir))
		FsDirectoryDelete(runtimeDir, true);
}

void IBase::StateCleanup()
{
	m_stateDir = "";

	std::string stateDir = GetStateDir();
	if (FsDirectoryExists(stateDir))
		FsDirectoryDelete(stateDir, false);
}

void IBase::PrivilegedDataCleanup()
{
	StagingCleanup();
	RuntimeCleanup();
	StateCleanup();

	// Best-effort removal of empty parents (non-recursive delete only succeeds when empty).
	std::string base = GetPrivilegedDataDir();
	FsDirectoryDelete(GetStagingDir(), false);
	FsDirectoryDelete(base + FsPathSeparator + "run", false);
	FsDirectoryDelete(base, false);
}

std::string IBase::GetStagingDir()
{
	return GetPrivilegedDataDir() + FsPathSeparator + "stage";
}

std::string IBase::GetServiceDir()
{
	return GetPrivilegedDataDir() + FsPathSeparator + "service";
}

std::string IBase::ServiceDirPrepare(const std::vector<std::string>& moreFiles)
{
	std::string serviceDir = GetServiceDir();
	std::string srcDir = GetProcessPathCurrentDir();
	std::string elevatedName = GetProcessPathCurrent().substr(srcDir.length() + 1);
	std::string elevatedCopy = serviceDir + FsPathSeparator + elevatedName;

	ServiceDirRemove();

	FsDirectoryCreate(FsFileGetDirectory(serviceDir));
	FsDirectoryCreate(serviceDir);
	bool ok = FsDirectoryEnsureRootOnly(serviceDir);

	if (ok)
	{
		std::vector<std::string> files = FsFilesInPath(srcDir);
		for (std::vector<std::string>::const_iterator i = files.begin(); i != files.end(); ++i)
		{
			const std::string& file = *i;

			if ((file != elevatedName) && (IsBundledToolFileName(file) == false) && (std::find(moreFiles.begin(), moreFiles.end(), file) == moreFiles.end()))
				continue;

			std::string dst = serviceDir + FsPathSeparator + file;
			if (FsFileCopy(srcDir + FsPathSeparator + file, dst) == false)
			{
				ok = false;
				break;
			}
			FsFileMakeRunnable(dst);
		}
	}

	// The service runs the copy of the helper with the privileges of the system at every start.
	if (ok)
		ok = IsSecureServiceLocation(elevatedCopy);

	if (ok)
		ok = SystemWideDataSet("service_origin", srcDir);

	if (ok == false)
	{
		LogLocal("Service install: unable to prepare " + serviceDir);
		ServiceDirRemove();
		return "";
	}

	return elevatedCopy;
}

void IBase::ServiceDirRemove()
{
	SystemWideDataDel("service_origin");
	FsDirectoryDelete(GetServiceDir(), true);
}

bool IBase::IsServiceCopy()
{
	return ((GetLaunchMode() == "service") && (SystemWideDataGet("service_origin", "") != ""));
}

std::string IBase::GetRuntimeDir()
{
	return GetPrivilegedDataDir() + FsPathSeparator + "run" + FsPathSeparator + GetLaunchMode();
}

std::string IBase::GetStateDir()
{
	return GetPrivilegedDataDir() + FsPathSeparator + "state";
}

bool IBase::StatePrepare()
{
	std::string stateDir = GetStateDir();

	// Do not purge: persistent backups must survive elevated restarts while network lock is active.
	m_stateDir = "";

	FsDirectoryCreate(FsFileGetDirectory(stateDir));
	FsDirectoryCreate(stateDir);
	if (FsDirectoryEnsureRootOnly(stateDir) == false)
	{
		LogLocal("State: unable to secure directory " + stateDir);
		return false;
	}

	m_stateDir = stateDir;
	return true;
}

bool IBase::RuntimePrepare()
{
	std::string runtimeDir = GetRuntimeDir();

	// Purge our own leftovers first: covers crashes and persistent backends (e.g. Windows ProgramData).
	FsDirectoryDelete(runtimeDir, true);

	m_runtimeDir = "";

	std::string runtimeBase = FsFileGetDirectory(runtimeDir); // .../run
	FsDirectoryCreate(GetPrivilegedDataDir());
	FsDirectoryCreate(runtimeBase);                           // .../run
	FsDirectoryCreate(runtimeDir);                            // .../run/<mode>
	if (FsDirectoryEnsureRootOnly(runtimeDir) == false)
	{
		LogLocal("Runtime: unable to secure directory " + runtimeDir);
		FsDirectoryDelete(runtimeDir, true);
		return false;
	}

	m_runtimeDir = runtimeDir;
	return true;
}

void IBase::EnsureRuntimeDirReady()
{
	if (m_runtimeDir == "")
		RuntimePrepare();
	if (m_runtimeDir == "" || FsDirectoryIsRootOnly(m_runtimeDir) == false)
		ThrowException("Runtime directory not available");
}

void IBase::EnsureStateDirReady()
{
	// Re-prepare also when the cached path stopped being valid: the state directory is shared
	// between launch modes, so another elevated process can remove it while this one is alive.
	if (m_stateDir == "" || FsDirectoryIsRootOnly(m_stateDir) == false)
		StatePrepare();
	if (m_stateDir == "" || FsDirectoryIsRootOnly(m_stateDir) == false)
		ThrowException("State directory not available");
}

std::string IBase::FsRuntimeTempPath(const std::string& filename)
{
	EnsureRuntimeDirReady();

	std::string name = StringEnsureFileName(filename);
	if (name == "")
		name = "runtime";

	return m_runtimeDir + FsPathSeparator + name;
}

std::string IBase::FsWriteRootOnlyRuntimeFile(const std::string& filename, const std::string& body)
{
	std::string path = FsRuntimeTempPath(filename);

	FsFileDelete(path);

	if (FsFileWriteText(path, body) == false)
		ThrowException("Unable to write runtime file");

	FsFileEnsureRootOnly(path);

	return path;
}

std::string IBase::FsWriteRootOnlyTempConfig(const std::string& prefix, const std::string& id, const std::string& ext, const std::string& body)
{
	EnsureRuntimeDirReady();

	std::string namePrefix = StringEnsureFileName(prefix);
	if (namePrefix == "")
		namePrefix = "config";

	std::string name = namePrefix + "_" + StringEnsureFileName(id) + "_" + std::to_string(GetTimestampUnixUsec()) + "." + ext;
	std::string path = m_runtimeDir + FsPathSeparator + name;

	FsFileDelete(path);

	if (FsFileWriteText(path, body) == false)
		ThrowException("Unable to write runtime config file");

	FsFileEnsureRootOnly(path);

	return path;
}

std::string IBase::FsStatePath(const std::string& filename)
{
	EnsureStateDirReady();

	std::string name = StringEnsureFileName(filename);
	if (name == "")
		name = "state";

	return m_stateDir + FsPathSeparator + name;
}

std::string IBase::FsWriteRootOnlyStateFile(const std::string& filename, const std::string& body)
{
	std::string path = FsStatePath(filename);

	FsFileDelete(path);

	if (FsFileWriteText(path, body) == false)
		ThrowException("Unable to write state file");

	FsFileEnsureRootOnly(path);

	return path;
}

std::string IBase::GetProcessPathCurrent()
{
	return GetProcessPathOfId(GetCurrentProcessId());
}

std::string IBase::GetProcessPathCurrentDir()
{
	return FsFileGetDirectory(GetProcessPathCurrent());
}

time_t IBase::GetProcessModTimeStart()
{
	return m_lastModified;
}

time_t IBase::GetProcessModTimeCurrent()
{
	std::string path = GetProcessPathCurrent();

	struct stat st;
	memset(&st, 0, sizeof(struct stat));
	if (stat(path.c_str(), &st) == 0)
	{
		return st.st_mtime;
	}
	else
	{
		return 0;
	}
}

std::vector<std::string> IBase::GetNetworkInterfacesNames()
{
	// Overrided by linux and macos, windows enum at C#
	std::vector<std::string> result;
	return result;
}

std::string IBase::GetTempPath(const std::string& filename)
{
	return FsGetTempPath() + FsPathSeparator + "eddie_tmp_" + filename;
}

// --------------------------
// Utils filesystem
// --------------------------

bool IBase::FsFileWriteText(const std::string& path, const std::string& body)
{
	std::ofstream f(path);
	if (!f)
		return false;
	f << body;
	f.close();
	return true;
}

bool IBase::FsFileAppendText(const std::string& path, const std::string& body)
{
	FILE* f = fopen(path.c_str(), "a");
	if (f == NULL)
		return false;
	fprintf(f, "%s", body.c_str());
	fclose(f);
	return true;
}

std::string IBase::FsFileGetExtension(const std::string& path)
{
	std::string ext = "";
	std::string::size_type extPos = path.rfind('.');
	if (extPos != std::string::npos)
		ext = StringToLower(path.substr(extPos + 1));
	return ext;
}

std::string IBase::FsFileGetDirectory(const std::string& path)
{
	//std::filesystem::path p = path;
	//return p.parent_path();

	return path.substr(0, path.find_last_of("/\\"));
}

std::string IBase::FsFileSHA256Sum(const std::string& path)
{
	if (FsFileExists(path) == false)
		ThrowException("Unable to find for sha256 hash, path: " + path);
	std::vector<char> buf = FsFileReadBytes(path);
	return SHA256((unsigned char*)buf.data(), (unsigned long)buf.size());
}

std::string IBase::FsLocateExecutable(const std::string& name, const bool throwException, const bool includeElevatedPath)
{
	std::vector<std::string> paths;

	if (includeElevatedPath)
	{
		// When staging is active the bundled tools have been copied into a root-only
		// directory; prefer those secured copies over the original writable bundle.
		if (m_stagingDir != "")
			paths.push_back(m_stagingDir);

		// Bundled tools (e.g. tapctl.exe on Windows, wg/wireguard-go on macOS)
		// live next to the elevated executable in production and dev layouts.
		paths.push_back(GetProcessPathCurrentDir());
	}

	{
		std::vector<std::string> envPaths = FsGetEnvPath();
		paths.insert(std::end(paths), std::begin(envPaths), std::end(envPaths));
	}

	std::string foundButNotAllowed = "";
	for (std::vector<std::string>::const_iterator i = paths.begin(); i != paths.end(); ++i)
	{
		std::string fullPath = *i + FsPathSeparator + name;
		if (FsFileExists(fullPath) == false)
			continue;
		if (IsRunnableExecutable(fullPath))
			return fullPath;
		foundButNotAllowed = fullPath;
	}

	if (throwException)
	{
		if (foundButNotAllowed != "")
		{
			std::string reason = foundButNotAllowed + ";";
			std::string fileIssues = CheckExecutablePathPermissions(foundButNotAllowed);
			if (fileIssues != "")
				reason += " " + fileIssues;
			std::string directory = FsFileGetDirectory(foundButNotAllowed);
			std::string directoryIssues = CheckDirectoryRootOnlyIssues(directory);
			if (directoryIssues != "")
				reason += " directory " + directory + ": " + directoryIssues;
			ThrowException("Executable '" + name + "' not allowed: " + reason);
		}
		else
			ThrowException("Executable '" + name + "' not found");
	}

	return "";
}

// --------------------------
// Utils string
// --------------------------

std::string IBase::StringReplaceAll(const std::string& str, const std::string& from, const std::string& to)
{
	std::string result = str;
	size_t start_pos = 0;
	while ((start_pos = result.find(from, start_pos)) != std::string::npos) {
		result.replace(start_pos, from.length(), to);
		start_pos += to.length();
	}
	return result;
}

std::string IBase::StringExtractBetween(const std::string& str, const std::string& from, const std::string& to)
{
	size_t start_pos = str.find(from);
	if (start_pos == std::string::npos)
		return "";
	size_t end_pos = str.find(to, start_pos + from.length());
	if (end_pos == std::string::npos)
		return "";
	return str.substr(start_pos + from.length(), end_pos - start_pos - from.length());
}

std::vector<std::string> IBase::StringToVector(const std::string& s, const char c, bool autoTrim)
{
	std::vector<std::string> result;
	const char* str = s.c_str();

	do
	{
		const char* begin = str;
		while (*str != c && *str)
			str++;
		std::string item = std::string(begin, str);
		if (autoTrim)
		{
			item = StringTrim(item);
			if (item == "")
				continue;
		}

		result.push_back(item);
	} while (0 != *str++);

	return result;
}

std::string IBase::StringFromVector(const std::vector<std::string>& v, const std::string& delimiter)
{
	std::string output;
	for (uint i = 0; i < v.size(); i++)
	{
		if (i != 0)
			output += delimiter;
		output += v[i];
	}
	return output;
}

std::string IBase::StringFrom(const int& i)
{
	return std::to_string(i);
}

int IBase::StringToInt(const std::string& s)
{
	return strtol(s.c_str(), NULL, 10);
}

unsigned long IBase::StringToULong(const std::string& s)
{
	return strtoul(s.c_str(), NULL, 10);
}

bool IBase::StringStartsWith(const std::string& s, const std::string& f)
{
	size_t pos = s.find(f);
	return (pos == 0);
}

bool IBase::StringEndsWith(const std::string& s, const std::string& f)
{
	return(s.size() >= f.size() && s.compare(s.size() - f.size(), f.size(), f) == 0);
}

bool IBase::StringContain(const std::string& s, const std::string& f)
{
	return (s.find(f) != std::string::npos);
}

bool IBase::StringVectorsEqual(const std::vector<std::string>& v1, const std::vector<std::string>& v2)
{
	if (v1.size() != v2.size())
		return false;

	for (uint i = 0; i < v1.size(); i++)
	{
		if (v1[i] != v2[i])
			return false;
	}

	return true;
}

bool IBase::StringVectorsEqualOrdered(const std::vector<std::string>& v1, const std::vector<std::string>& v2)
{
	if (v1.size() != v2.size())
		return false;

	std::vector<std::string> v1o(v1);
	std::vector<std::string> v2o(v2);

	std::sort(v1o.begin(), v1o.end());
	std::sort(v2o.begin(), v2o.end());

	return StringVectorsEqual(v1o, v2o);
}

std::string IBase::StringTrim(const std::string& s, const std::string& chars)
{
	std::string result = s;
	result.erase(0, result.find_first_not_of(chars));
	result.erase(result.find_last_not_of(chars) + 1);
	return result;
}

std::string IBase::StringTrim(const std::string& s)
{
	const std::string& chars = "\t\n\v\f\r ";
	return StringTrim(s, chars);
}

std::string IBase::StringToLower(const std::string& s)
{
	std::string result = s;
	std::transform(result.begin(), result.end(), result.begin(), ::tolower);
	return result;
}

std::string IBase::StringPruneCharsNotIn(const std::string& str, const std::string& allowed)
{
	std::string result = "";
	for (std::string::const_iterator it = str.begin(); it != str.end(); ++it)
	{
		if (allowed.find(*it) != std::string::npos)
			result += *it;
	}
	return result;
}

std::string IBase::StringDeleteLinesContain(const std::string& str, const std::string& search)
{
	std::string n = str;
	for(int t=0;t<1000;t++)
	{
		size_t p = n.find(search);
		if (p == std::string::npos)
			break;
		
		size_t pStart = n.rfind("\n", p);
		if(pStart == std::string::npos) 
			pStart = 0;
		size_t pEnd = n.find("\n", p);
		if(pEnd == std::string::npos) 
			pEnd = n.length();

		n = n.substr(0, pStart) + n.substr(pEnd);
	}
	return n;
}

std::string IBase::StringEnsureAlphaNumeric(const std::string& str)
{
	return StringPruneCharsNotIn(str, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ ");
}

std::string IBase::StringEnsureAsciiName(const std::string& str)
{
	return StringPruneCharsNotIn(str, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-");
}

std::string IBase::StringEnsureHex(const std::string& str)
{
	return StringPruneCharsNotIn(str, "0123456789abcdefABCDEF");
}

std::string IBase::StringEnsureFileName(const std::string& str)
{
	return StringPruneCharsNotIn(str, " .;:-_0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ()[]{}");
}

std::string IBase::StringEnsureDirectoryName(const std::string& str)
{
	return StringPruneCharsNotIn(str, " .;:-_0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ()[]{}");
}

std::string IBase::StringEnsureCidr(const std::string& str)
{
	return StringPruneCharsNotIn(str, "0123456789abcdef.:/");
}

std::string IBase::StringEnsureIpAddress(const std::string& str)
{
	return StringPruneCharsNotIn(str, "0123456789abcdef.:");
}

std::string IBase::StringEnsureNumericInt(const std::string& str)
{
	return StringPruneCharsNotIn(str, "-0123456789");
}

std::string IBase::StringEnsureQuote(const std::string& str)
{
	return StringReplaceAll(str, "\"", "\\\"");
}

std::string IBase::StringBase64Encode(const std::string& str)
{
	return base64_encode(str);
}

std::string IBase::StringBase64Decode(const std::string& str)
{
	return base64_decode(str);
}

std::string IBase::StringXmlEncode(const std::string& str)
{
	std::string result = str;
	result = StringReplaceAll(result, "&", "&amp;");
	result = StringReplaceAll(result, "<", "&lt;");
	result = StringReplaceAll(result, ">", "&gt;");
	result = StringReplaceAll(result, "\"", "&quot;");
	result = StringReplaceAll(result, "'", "&apos;");
	return result;
}

std::string IBase::StringHexEncode(const unsigned char* buf, const size_t s)
{
	const char digitshex[] = "0123456789abcdef";
	std::string hex;
	hex.reserve(s * 2);
	for (size_t i = 0; i < s; i++)
	{
		unsigned char c = buf[i];
		hex.push_back(digitshex[c >> 4]);
		hex.push_back(digitshex[c & 15]);
	}
	return hex;
}

std::string IBase::StringHexEncode(const std::vector<char>& bytes)
{
	return StringHexEncode((const unsigned char*)bytes.data(), bytes.size());
}

std::string IBase::StringSHA256(const std::string& str)
{
	return SHA256((const unsigned char*)str.c_str(), (unsigned long)str.length());
}

bool IBase::StringIsIPv4(const std::string& ip) // TOFIX: can be better
{
	return ip.find('.') != std::string::npos;
}

bool IBase::StringIsIPv6(const std::string& ip) // TOFIX: can be better
{
	return ip.find(':') != std::string::npos;
}

std::string IBase::StringIpRemoveInterface(const std::string& ip)
{
	// "ff01::%lo0/32" => "ff01::/32"	
	size_t start_pos = ip.find('%');
	if (start_pos == std::string::npos)
		return ip;
	size_t range_pos = ip.find('/');
	if (range_pos == std::string::npos)
		return ip.substr(0, start_pos);
	else
		return ip.substr(0, start_pos) + ip.substr(range_pos);
}

// --------------------------
// Utils JSON (avoid library until our usage keep simple)
// --------------------------

std::string IBase::JsonEncode(const std::string& v)
{
	return StringReplaceAll(v, "\"", "\\\"");
}

std::string IBase::JsonFromKeyPairs(std::map<std::string, std::string>& kp)
{
	std::string result;
	int f = 0;
	for (std::map<std::string, std::string>::iterator it = kp.begin(); it != kp.end(); ++it)
	{
		std::string k = it->first;
		std::string v = it->second;
		if (f > 0)
			result += ",";
		result += "\"" + JsonEncode(k) + "\":\"" + JsonEncode(v) + "\"";
		f++;
	}
	return "{" + result + "}";
}

// --------------------------
// Utils other
// --------------------------

std::string IBase::SHA256(const unsigned char* pBuf, const unsigned long s)
{
	sha256_context ctx;
	sha256_starts(&ctx);
	sha256_update(&ctx, (unsigned char*)pBuf, s);
	unsigned char sha256sum[32];
	sha256_finish(&ctx, sha256sum);
	return StringHexEncode(&sha256sum[0], 32);
}

unsigned long IBase::GetTimestampUnix()
{
	return (unsigned long)time(NULL);
}

// Convert a standard INI config to a key-value map. Every section will be prefix for a key. Duplicate key adapted as comma-separated.
std::map<std::string, std::string> IBase::IniConfigToMap(const std::string& ini, std::string sectionKeySeparator, bool convertKeyToLower)
{
	std::map<std::string, std::string> result;

	std::string section = "";
	std::vector<std::string> lines = StringToVector(ini, '\n');
	for (std::vector<std::string>::const_iterator i = lines.begin(); i != lines.end(); ++i)
	{
		std::string lineNormalized = *i;
		lineNormalized = StringTrim(lineNormalized);

		// Comment in standard INI
		if (StringStartsWith(lineNormalized, ";")) 
			continue;

		// WireGuard INI consider comment any text after a #
		// Also systemd use INI-style with # as comment
		size_t posComment = lineNormalized.find("#"); 
		if (posComment != std::string::npos)
			lineNormalized = StringTrim(lineNormalized.substr(0, posComment));

		if (lineNormalized == "") // Empty
			continue;

		if (StringStartsWith(lineNormalized, "[")) // Section
			section = StringExtractBetween(lineNormalized, "[", "]");
		else
		{
			size_t posSep = lineNormalized.find('=');
			if (posSep != std::string::npos)
			{
				std::string key = StringTrim(lineNormalized.substr(0, posSep));
				std::string value = StringTrim(lineNormalized.substr(posSep + 1));

				if (section != "")
					key = section + sectionKeySeparator + key;

				if (convertKeyToLower)
					key = StringToLower(key);
		
				if (result.find(key) != result.end())
					result[key] = result[key] + "," + value;
				else
					result[key] = value;
			}
		}
	}

	return result;
}

std::map<std::string, std::string> IBase::ParseCommandLine(const std::vector<std::string>& args)
{
	// Note: accept "key1 key2=value2 key3" syntax. No "--key", no "--key='value'", no quotes.
	std::map<std::string, std::string> result;

	for (size_t i = 0; i < args.size(); i++)
	{
		std::string f = args[i];

		std::string k = "";
		std::string v = "";

		if (i == 0)
		{
			k = "path";
			v = f;
		}
		else
		{
			size_t posKV = f.find('=');
			if (posKV != std::string::npos)
			{
				k = f.substr(0, posKV);
				v = f.substr(posKV + 1);
			}
			else
			{
				k = f;
				v = "";
			}
		}

		if ((k == "service") && (v == "")) // Compatibility >=2.18.1 and <=2.18.4
		{
			k = "mode";
			v = "service";
		}

		// Remove quote
		if ((v.length() >= 2) && (v[0] == '\"') && (v[v.length() - 1] == '\"'))
			v = v.substr(1, v.length() - 2);

		if (k != "")
		{
			LogDevDebug("CmdLine Arg:" + k + "=" + v);
			result[k] = v;
		}
	}

	return result;
}

bool IBase::StringHasControlChars(const std::string& str)
{
	// Any byte below 0x20 other than TAB, LF, VT, FF, CR, NUL included.
	for (size_t i = 0; i < str.length(); i++)
	{
		const unsigned char c = static_cast<unsigned char>(str[i]);
		if ((c < 0x20) && (isspace(c) == 0))
			return true;
	}
	return false;
}

std::vector<std::string> IBase::ParseOpenVpnConfigLine(const std::string& line)
{
	// Mirrors OpenVPN parse_line() (src/openvpn/options_parse.c): same handling of double quotes,
	// single quotes and backslash escapes, so that a token cannot be hidden from the caller by a
	// spelling OpenVPN still resolves. Deliberately stricter than OpenVPN in two cases, both
	// fail-closed: OpenVPN discards the whole line on a bad backslash or on an unterminated quote,
	// here the tokens read so far are returned anyway.
	// Returns no token when the line carries no directive (empty, blank or comment).
	const int stateInitial = 0;
	const int stateUnquoted = 1;
	const int stateQuoted = 2;
	const int stateSingleQuoted = 3;

	std::vector<std::string> tokens;
	std::string token;
	int state = stateInitial;
	bool backslash = false;

	for (size_t i = 0; i <= line.length(); i++)
	{
		const char in = (i < line.length()) ? line[i] : '\0';
		const bool inIsSpace = ((in == '\0') || (isspace(static_cast<unsigned char>(in)) != 0));
		char out = 0;
		bool done = false;

		if ((backslash == false) && (in == '\\') && (state != stateSingleQuoted))
		{
			backslash = true;
			continue;
		}

		if (state == stateInitial)
		{
			if (inIsSpace == false)
			{
				if ((in == ';') || (in == '#')) // Comment, like OpenVPN regardless of any backslash
					break;

				if ((backslash == false) && (in == '\"'))
					state = stateQuoted;
				else if ((backslash == false) && (in == '\''))
					state = stateSingleQuoted;
				else
				{
					out = in;
					state = stateUnquoted;
				}
			}
		}
		else if (state == stateUnquoted)
		{
			if ((backslash == false) && (inIsSpace))
				done = true;
			else
				out = in;
		}
		else if (state == stateQuoted)
		{
			if ((backslash == false) && (in == '\"'))
				done = true;
			else
				out = in;
		}
		else // stateSingleQuoted, where a backslash is a literal character
		{
			if (in == '\'')
				done = true;
			else
				out = in;
		}

		backslash = false;

		if (done)
		{
			tokens.push_back(token);
			token.clear();
			state = stateInitial;
		}

		if (out != 0)
			token += out;
	}

	if (state != stateInitial)
		tokens.push_back(token);

	return tokens;
}

std::string IBase::NormalizeOpenVpnDirectiveName(const std::string& token)
{
	// bypass_doubledash(): a single leading '--' is stripped, and only when something follows it.
	// check_inline_file(): '<name>' opens an inline block of directive 'name'. Mapped here on any
	// line, not only on a single-token one, and lowercased while OpenVPN matches case-sensitively:
	// both fail-closed.
	std::string name = token;

	if ((name.length() >= 3) && (name.compare(0, 2, "--") == 0))
		name = name.substr(2);

	if ((name.length() >= 2) && (name[0] == '<') && (name[name.length() - 1] == '>'))
		name = name.substr(1, name.length() - 2);

	return StringToLower(name);
}

bool IBase::IsOpenVpnDirectiveRefused(const std::string& name)
{
	// External programs, plugins and config indirection. Scripts are also stopped by the
	// '--script-security 1' the caller puts on the command line.
	if (name == "script-security") return true;
	if (name == "plugin") return true;
	if (name == "up") return true;
	if (name == "down") return true;
	if (name == "client-connect") return true;
	if (name == "client-disconnect") return true;
	if (name == "client-crresponse") return true;
	if (name == "learn-address") return true;
	if (name == "auth-user-pass-verify") return true;
	if (name == "tls-verify") return true;
	if (name == "tls-crypt-v2-verify") return true;
	if (name == "ipchange") return true;
	if (name == "iproute") return true;
	if (name == "route-up") return true;
	if (name == "route-pre-down") return true;
	if (name == "dns-updown") return true;
	if (name == "config") return true;
	if (name == "include") return true;

	// Move the directory the commands OpenVPN runs itself (route, ifconfig, netsh, ...) are taken
	// from: those run at any script-security level, with the privileges of the helper.
	if (name == "win-sys") return true;
	if (name == "chroot") return true;
	if (name == "cd") return true;

	// Writing to a file with the privileges of the helper (e.g. 'log /etc/passwd').
	if (name == "log") return true;
	if (name == "log-append") return true;
	if (name == "status") return true;
	if (name == "status-version") return true;
	if (name == "writepid") return true;
	if (name == "tmp-dir") return true;
	if (name == "ifconfig-pool-persist") return true;
	if (name == "genkey") return true;
	if (name == "replay-persist") return true;
	if (name == "tls-export-cert") return true;
	if (name == "port-share") return true;

	// Directories read with the privileges of the helper: the client can hand over a file
	// (ClientFileCreate), not a directory.
	if (name == "capath") return true;
	if (name == "client-config-dir") return true;

	// Loading an external module inside the privileged process.
	if (name == "pkcs11-providers") return true;
	if (name == "show-pkcs11-ids") return true;
	if (name == "engine") return true;
	if (name == "providers") return true;

	// Devices and process control: persistent or deleted tun devices, TAP access for non-admins,
	// detaching from the helper, SELinux context, service pipe handle.
	if (name == "mktun") return true;
	if (name == "rmtun") return true;
	if (name == "allow-nonadmin") return true;
	if (name == "daemon") return true;
	if (name == "setcon") return true;
	if (name == "msg-channel") return true;

	// Server mode: a privileged OpenVPN listening for peers. 'mode server' is refused by CheckValidOpenVpnConfigContent.
	if (name == "server") return true;
	if (name == "server-ipv6") return true;
	if (name == "server-bridge") return true;
	if (name == "tls-server") return true;

	// The management interface is a control channel on the privileged process: signals, state
	// and cached passwords become reachable by whoever can open its socket or pipe. Matched by
	// prefix to cover the whole family, no other directive name starts with 'management'.
	if (StringStartsWith(name, "management")) return true;

	return false;
}

bool IBase::IsOpenVpnSetenvNameAllowed(const std::string& name)
{
	// Peer info sent to the server, and the names OpenVPN interprets itself. Any other name ends
	// up in the environment of the commands OpenVPN runs (LD_PRELOAD, PATH, ...).
	if (StringStartsWith(name, "IV_")) return true;
	if (StringStartsWith(name, "UV_")) return true;
	if (name == "REMOTE_RANDOM_HOSTNAME") return true;
	if (name == "PUSH_PEER_INFO") return true;
	if (name == "SERVER_POLL_TIMEOUT") return true;
	if (name == "FORWARD_COMPATIBLE") return true;

	// Read by the OpenVPN 3 library (Hummingbird): 0 means the profile needs no client certificate.
	if (name == "CLIENT_CERT") return true;

	return false;
}

std::string IBase::CheckValidOpenVpnConfigFile(const std::string& path)
{
	if (FsFileExists(path) == false)
		return "file not found";

	return CheckValidOpenVpnConfigContent(FsFileReadText(path));
}

std::string IBase::CheckValidOpenVpnConfigContent(const std::string& body, const std::vector<std::string>& clientFiles)
{
	// OpenVPN reads the file with fgets(): a NUL ends the line for its parser but not the read,
	// and on Windows (text mode) Ctrl-Z ends the file. Both make OpenVPN see other lines than
	// this check.
	if (StringHasControlChars(body))
		return "control character not allowed";

	// Inside an inline block OpenVPN reads a line in pieces of 255 bytes (read_inline_file), and
	// a piece starting with the closing tag makes the rest of the same line a new directive.
	// Elsewhere it already stops on a line of 255 bytes or more.
	const size_t maxLineLength = 254;

	size_t lineStart = 0;
	while (lineStart <= body.length())
	{
		size_t lineEnd = body.find('\n', lineStart);
		if (lineEnd == std::string::npos)
			lineEnd = body.length();

		std::string line = body.substr(lineStart, lineEnd - lineStart);
		lineStart = lineEnd + 1;

		if (line.length() > maxLineLength)
			return "line longer than " + std::to_string(maxLineLength) + " characters";

		// UTF-8 BOM, skipped by OpenVPN on the first line.
		if (line.compare(0, 3, "\xEF\xBB\xBF") == 0)
			line = line.substr(3);

		// Matching the raw line would let '--up', '"up"' or 'up' with a TAB through, because
		// OpenVPN resolves them all to the same directive: extract the name the way it does.
		// Inline blocks (<ca>...</ca>) are intentionally not tracked, their lines are checked
		// like any other: that can only refuse more, never less.
		const std::vector<std::string> tokens = ParseOpenVpnConfigLine(line);
		if (tokens.empty())
			continue;

		// 'setenv opt X ...' makes OpenVPN process 'X ...' as a directive of its own.
		size_t first = 0;
		std::string directive = NormalizeOpenVpnDirectiveName(tokens[0]);
		while ((directive == "setenv") && (tokens.size() > first + 2) && (StringToLower(tokens[first + 1]) == "opt"))
		{
			first += 2;
			directive = NormalizeOpenVpnDirectiveName(tokens[first]);
		}

		if (IsOpenVpnDirectiveRefused(directive))
			return "directive '" + directive + "' not allowed";

		// 'mode p2p' is the default and stays allowed.
		if ((directive == "mode") && (tokens.size() > first + 1) && (StringToLower(tokens[first + 1]) == "server"))
			return "directive 'mode server' not allowed";

		if (directive == "setenv")
		{
			const std::string name = (tokens.size() > first + 1) ? tokens[first + 1] : "";
			if (IsOpenVpnSetenvNameAllowed(name) == false)
				return "setenv '" + name + "' not allowed";
		}

		// Directives that read a file. OpenVPN opens it with the privileges of the helper: it sends the first
		// lines of a credentials file to the server or to the proxy named by the same configuration, and it
		// logs in with a private key the client cannot read. Only a file written by this helper for the client
		// may be named (ClientFileCreate), also where OpenVPN accepts a URI ('cert', 'key'); 'http-proxy' also
		// accepts the two keywords that are not a file. OpenVPN compares them case-sensitively.
		size_t fileArg = 0;
		if ((directive == "auth-user-pass") || (directive == "http-proxy-user-pass") || (directive == "askpass") ||
			(directive == "ca") || (directive == "cert") || (directive == "key") || (directive == "extra-certs") ||
			(directive == "dh") || (directive == "pkcs12") || (directive == "crl-verify") ||
			(directive == "tls-auth") || (directive == "tls-crypt") || (directive == "tls-crypt-v2") ||
			(directive == "secret") || (directive == "auth-gen-token-secret"))
			fileArg = first + 1;
		else if ((directive == "http-proxy") || (directive == "socks-proxy"))
			fileArg = first + 3;

		if ((fileArg != 0) && (tokens.size() > fileArg))
		{
			const std::string& file = tokens[fileArg];
			bool allowed = (std::find(clientFiles.begin(), clientFiles.end(), file) != clientFiles.end());
			if ((directive == "http-proxy") && ((file == "auto") || (file == "auto-nct")))
				allowed = true;
			if (allowed == false)
				return "directive '" + directive + "' with a file not written by the helper";
		}
	}

	return "";
}

std::string IBase::CheckValidHummingbirdConfigFile(const std::string& path)
{
	return CheckValidOpenVpnConfigFile(path);
}

std::string IBase::CheckValidWireGuardConfig(const std::string& config)
{
	// StringToVector() stops at the first NUL: the lines after it would never be checked.
	if (StringHasControlChars(config))
		return "control character not allowed";

	std::vector<std::string> lines = StringToVector(config, '\n');
	for (std::vector<std::string>::const_iterator i = lines.begin(); i != lines.end(); ++i)
	{
		std::string lineNormalized = StringTrim(*i);

		size_t posComment = lineNormalized.find("#");
		if (posComment != std::string::npos)
			lineNormalized = StringTrim(lineNormalized.substr(0, posComment));

		if (lineNormalized == "")
			continue;

		if (StringStartsWith(lineNormalized, "["))
			continue;

		size_t posSep = lineNormalized.find('=');
		if (posSep == std::string::npos)
			continue;

		std::string key = StringToLower(StringTrim(lineNormalized.substr(0, posSep)));
		std::string value = StringTrim(lineNormalized.substr(posSep + 1));

		if (key == "preup" || key == "postup" || key == "predown" || key == "postdown")
			return "directive '" + key + "' not allowed";

		if (key == "saveconfig")
			return "directive '" + key + "' not allowed";

		if (key == "table")
		{
			if (StringToLower(value) != "off")
				return "directive 'table' not allowed (only 'off' permitted)";
		}
	}

	return "";
}

// If Elevated launch child process, add to this list.
// Used by some action like 'kill' to allow signal only to child process.

void IBase::PidAdd(pid_t pid)
{
	m_pidManaged[pid] = true;
}

void IBase::PidRemove(pid_t pid)
{
	m_pidManaged.erase(pid);
}

bool IBase::PidManaged(pid_t pid)
{
	if (m_pidManaged.find(pid) != m_pidManaged.end())
		return true;
	else
		return false;
}

bool IBase::ProcessRegister(const std::string& key, pid_t pid)
{
	std::lock_guard<std::mutex> lock(m_keypairMutex);
	// The main loop clears m_clientConnected before it takes the registered processes: a process started
	// after that point, or by a thread of a previous client session, would never be stopped.
	if ((m_clientConnected == false) || (SessionIsCurrent(m_session) == false))
		return false;
	m_keypair[key] = std::to_string(pid);
	return true;
}

pid_t IBase::ProcessFind(const std::string& key)
{
	std::lock_guard<std::mutex> lock(m_keypairMutex);
	std::map<std::string, std::string>::const_iterator it = m_keypair.find(key);
	if (it == m_keypair.end())
		return 0;
	return (pid_t)atoi(it->second.c_str());
}

void IBase::ProcessUnregister(const std::string& key)
{
	std::lock_guard<std::mutex> lock(m_keypairMutex);
	m_keypair.erase(key);
}

std::vector<pid_t> IBase::ProcessUnregisterAll()
{
	std::lock_guard<std::mutex> lock(m_keypairMutex);
	std::vector<pid_t> pids;
	for (std::map<std::string, std::string>::const_iterator it = m_keypair.begin(); it != m_keypair.end(); ++it)
		pids.push_back((pid_t)atoi(it->second.c_str()));
	m_keypair.clear();
	return pids;
}

std::string IBase::ClientFileCreate(const std::string& id, const std::string& content)
{
	// Any bytes: a PKCS#12 file is binary. The limit keeps the command that carries the content, in base64
	// twice, within NETBUFSIZE.
	if ((content.empty()) || (content.length() > 262144))
		ThrowException("File not valid");

	std::lock_guard<std::mutex> lock(m_clientFilesMutex);

	// The main loop deletes the files after it clears m_clientConnected: a file created after that point, or by
	// a thread of a previous client session, would stay for the next client.
	if ((m_clientConnected == false) || (SessionIsCurrent(m_session) == false))
		ThrowException("Client disconnected");

	size_t count = 0;
	for (std::map<std::string, std::vector<std::string>>::const_iterator it = m_clientFiles.begin(); it != m_clientFiles.end(); ++it)
		count += it->second.size();
	if (count >= 64)
		ThrowException("Too many files");

	EnsureRuntimeDirReady();

	std::string path = m_runtimeDir + FsPathSeparator + "clientfile_" + StringEnsureFileName(id) + "_" + std::to_string(++m_clientFilesCounter) + ".dat";

	// Written byte for byte: these are the bytes OpenVPN would have read from the file of the client.
	FsFileDelete(path);
	std::ofstream f(path, std::ios::binary);
	if (f)
	{
		f.write(content.data(), content.size());
		f.close();
	}
	if (!f)
	{
		FsFileDelete(path);
		ThrowException("Unable to write file");
	}
	FsFileEnsureRootOnly(path);

	m_clientFiles[id].push_back(path);
	return path;
}

std::vector<std::string> IBase::ClientFilesList(const std::string& id)
{
	std::lock_guard<std::mutex> lock(m_clientFilesMutex);
	std::map<std::string, std::vector<std::string>>::const_iterator it = m_clientFiles.find(id);
	if (it == m_clientFiles.end())
		return std::vector<std::string>();
	return it->second;
}

void IBase::ClientFilesDelete(const std::string& id)
{
	std::lock_guard<std::mutex> lock(m_clientFilesMutex);
	std::map<std::string, std::vector<std::string>>::iterator it = m_clientFiles.find(id);
	if (it == m_clientFiles.end())
		return;
	for (std::vector<std::string>::const_iterator iFile = it->second.begin(); iFile != it->second.end(); ++iFile)
		FsFileDelete(*iFile);
	m_clientFiles.erase(it);
}

void IBase::ClientFilesDeleteAll()
{
	std::lock_guard<std::mutex> lock(m_clientFilesMutex);
	for (std::map<std::string, std::vector<std::string>>::const_iterator it = m_clientFiles.begin(); it != m_clientFiles.end(); ++it)
	{
		for (std::vector<std::string>::const_iterator iFile = it->second.begin(); iFile != it->second.end(); ++iFile)
			FsFileDelete(*iFile);
	}
	m_clientFiles.clear();
}

bool IBase::WireGuardSessionStart(const std::string& id)
{
	std::lock_guard<std::mutex> lock(m_wireguardMutex);
	// A second session with the id of a running one would be untracked once the first one ends: refused.
	if (m_wireguardRunning.find(id) != m_wireguardRunning.end())
		return false;
	m_wireguardRunning.insert(id);
	// A start command whose client disconnected before this point (after WireGuardStopAll ran), or of a previous
	// client session, stops at once.
	if ((m_clientConnected == false) || (SessionIsCurrent(m_session) == false))
		m_wireguardStopRequests.insert(id);
	return true;
}

void IBase::WireGuardSessionEnd(const std::string& id)
{
	std::lock_guard<std::mutex> lock(m_wireguardMutex);
	m_wireguardRunning.erase(id);
	m_wireguardStopRequests.erase(id);
}

void IBase::WireGuardStopRequest(const std::string& id)
{
	std::lock_guard<std::mutex> lock(m_wireguardMutex);
	m_wireguardStopRequests.insert(id);
}

bool IBase::WireGuardIsStopRequested(const std::string& id)
{
	std::lock_guard<std::mutex> lock(m_wireguardMutex);
	return (m_wireguardStopRequests.find(id) != m_wireguardStopRequests.end());
}

bool IBase::WireGuardStopAll(int timeoutMs)
{
	// Called with no client connected: no stop request can arrive meanwhile, and a session that registers
	// late gets its stop request in WireGuardSessionStart. Once no session runs, any stop request left is stale.
	{
		std::lock_guard<std::mutex> lock(m_wireguardMutex);
		if (m_wireguardRunning.empty())
		{
			m_wireguardStopRequests.clear();
			return true;
		}
		for (std::set<std::string>::const_iterator it = m_wireguardRunning.begin(); it != m_wireguardRunning.end(); ++it)
			m_wireguardStopRequests.insert(*it);
	}

	for (int waited = 0; waited < timeoutMs; waited += 100)
	{
		{
			std::lock_guard<std::mutex> lock(m_wireguardMutex);
			if (m_wireguardRunning.empty())
			{
				m_wireguardStopRequests.clear();
				return true;
			}
		}
		Sleep(100);
	}

	std::lock_guard<std::mutex> lock(m_wireguardMutex);
	if (m_wireguardRunning.empty())
	{
		m_wireguardStopRequests.clear();
		return true;
	}
	return false;
}

// --------------------------
// Helper
// --------------------------

void IBase::ThrowException(const std::string& message)
{
	throw std::runtime_error(message);
}

ExecResult IBase::ExecEx(const std::string& path, const std::vector<std::string>& args)
{
	return ExecEx(path, args, true);
}

ExecResult IBase::ExecEx(const std::string& path, const std::vector<std::string>& args, bool log)
{
	ExecResult result;
	result.path = path;
	result.args = args;
	result.exit = ExecRaw(path, args, false, "", result.out, result.err, log);
	return result;
}

ExecResult IBase::ExecEx(const std::string& path, const std::vector<std::string>& args, const std::string& stdinput)
{
	ExecResult result;
	result.path = path;
	result.args = args;
	result.exit = ExecRaw(path, args, true, stdinput, result.out, result.err, true);
	return result;
}

std::string IBase::GetExecResultReport(const ExecResult& result)
{
	std::string report = "exit:" + std::to_string(result.exit);
	if (StringTrim(result.out) != "")
		report += "; out:" + StringTrim(result.out);
	if (StringTrim(result.err) != "")
		report += "; err:" + StringTrim(result.err);
	if (StringTrim(result.path) != "")
		report += "; path:" + StringTrim(result.path);
	for (std::vector<std::string>::const_iterator i = result.args.begin(); i != result.args.end(); ++i)
	{
		report += "; arg:" + StringTrim(*i);
	}
	return report;
}

void Pinger::OnResponse(const uint16_t& id, const int& result)
{
	std::string r = std::to_string(id) + "," + std::to_string(result);
	m_pBase->ReplyCommand(m_commandId, r);
}

// --------------------------
// Outside class
// --------------------------

void ThreadCommand(IBase* impl, const std::string id, const std::string command, std::map<std::string, std::string> params, unsigned int session)
{
	t_session = session;

	// An exception leaving a detached thread calls std::terminate: none may escape.
	try
	{
		impl->MainDo(id, command, params);
	}
	catch (...)
	{
		std::cout << "Unexpected exception in command thread" << std::endl;
	}
}
