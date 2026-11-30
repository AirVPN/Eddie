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

#ifndef _GNU_SOURCE
#define _GNU_SOURCE // struct ucred / SO_PEERCRED (must precede any system header)
#endif

#include <cstring>

#include <fcntl.h>

#include <sys/socket.h> // getsockopt, SO_PEERCRED, struct ucred
#include <sys/stat.h>
#include <unistd.h>

#include <sys/types.h> // for signal()
#include <signal.h> // for signal()

#include <arpa/inet.h> // for inet_pton()

#include <sstream>

#include "../include/impl.h"

// --------------------------
// Virtual
// --------------------------

std::string serviceName = "eddie-elevated";
std::string serviceDesc = "Eddie VPN Elevation";
std::string serviceLauncherPath = "/sbin/eddie-vpn-service-launcher";
std::string systemWideDataPathOld = "/sbin/eddie-vpn.dat"; // data file of versions before 2.27.3
std::string systemdPath = "/usr/lib/systemd/system";
std::string systemdRunPath = "/run/systemd/system"; // present only when systemd is the running init
std::string systemdUnitName = serviceName + ".service";
std::string systemdUnitPath = systemdPath + "/" + systemdUnitName;

static void SignalNoop(int)
{
}

int Impl::Main()
{
	// A Ctrl+C in the terminal running Eddie does not end the helper before its child processes. Caught, not ignored:
	// an ignored signal is inherited by exec'd children, and OpenVPN would then miss a SIGINT sent before it installs
	// its own handlers; a caught signal reverts to the default in exec'd children.
	signal(SIGINT, SignalNoop);
	signal(SIGHUP, SIG_IGN); // Signal of reboot, ignore, container will manage it

	// A write to a closed IPC socket or child pipe returns EPIPE instead of terminating the process. A caught signal
	// reverts to the default in exec'd children; an inherited SIG_IGN (for example from the service manager) is kept.
	struct sigaction sigpipeCurrent;
	if ((sigaction(SIGPIPE, NULL, &sigpipeCurrent) == 0) && (sigpipeCurrent.sa_handler == SIG_DFL))
		signal(SIGPIPE, SignalNoop);

	StopSignalInstall();

	std::string systemctlPath = FsLocateExecutable("systemctl", false);
	m_hasSystemd = (systemctlPath != ""
		&& FsDirectoryExists(systemdPath)
		&& FsDirectoryExists(systemdRunPath));
	m_hasSystemdResolved = (m_hasSystemd
		&& ExecEx(systemctlPath, { "is-active", "--quiet", "systemd-resolved" }).exit == 0);

	// The data file of versions before 2.27.3 held only the lists of hashes, stored again at every spot start and at
	// the install of the service: removed, not read.
	if (FsFileExists(systemWideDataPathOld))
		FsFileDelete(systemWideDataPathOld);

	return IPosix::Main();
}

void Impl::Do(const std::string& commandId, const std::string& command, std::map<std::string, std::string>& params)
{
	if (command == "dns-flush")
	{
		std::map<std::string, int> restarted;
		std::vector<std::string> services = StringToVector(params["services"], ';');

		if (m_hasSystemd)
		{
			std::string systemctlPath = FsLocateExecutable("systemctl", false);

			if (systemctlPath != "")
			{
				for (std::vector<std::string>::const_iterator iS = services.begin(); iS != services.end(); ++iS)
				{
					std::string service = StringEnsureAsciiName(*iS);
					if (!service.empty())
					{
						if (ExecEx(systemctlPath, { "is-active", "--quiet", service }).exit == 0)
						{
							LogRemote("Flush DNS - " + service + " restarted via systemctl");
							ExecEx(systemctlPath, { "restart", service });
							restarted[service] = 1;
						}
					}
				}
			}

			// systemd-resolved
			if(m_hasSystemdResolved)
			{
				std::string resolvectlPath = FsLocateExecutable("resolvectl", false);
				if (resolvectlPath != "")
				{
					LogRemote("Flush DNS - systemd-resolved flush-caches");
					ExecEx(resolvectlPath, { "flush-caches" });
				}
			}
		}

		// InitD
		{
			for (std::vector<std::string>::const_iterator i = services.begin(); i != services.end(); ++i)
			{
				std::string service = StringEnsureAsciiName(*i);
				if (!service.empty())
				{
					if (restarted.find(service) == restarted.end())
					{
						if (FsFileExists("/etc/init.d/" + service))
						{
							LogRemote("Flush DNS - " + service + " restart via init.d");
							ExecEx("/etc/init.d/" + service, { "restart" });
						}
					}
				}
			}
		}

		// Other specific approach
		{
			for (std::vector<std::string>::const_iterator i = services.begin(); i != services.end(); ++i)
			{
				std::string service = StringEnsureAsciiName(*i);
				if (!service.empty())
				{
					if (restarted.find(service) == restarted.end())
					{
						if (service == "nscd")
						{
							// Special case
							// On some system, for example Fedora, nscd caches are saved to disk,
							// located in /var/db/nscd, and not flushed with a simple restart. 
							std::string nscdPath = FsLocateExecutable("nscd", false);
							if (nscdPath != "")
							{
								LogRemote("Flush DNS - nscd");
								ExecEx(nscdPath, { "--invalidate=hosts" });
							}
						}
					}
				}
			}
		}

		ReplyCommand(commandId, "1");
	}
	else if (command == "dns-switch-do")
	{
		bool success = false;

		bool check = false;
		if (params.find("check") != params.end()) // Note: called also periodically
			check = true;

		std::vector<std::string> dns = StringToVector(params["dns"], ',');

		if(m_hasSystemdResolved)
		{
			std::string resolvectlPath = FsLocateExecutable("resolvectl", false);
			if (resolvectlPath != "")
			{
				std::string resolveNetifPath = "/run/systemd/resolve/netif";
				if(FsDirectoryExists(resolveNetifPath))
				{
					struct if_nameindex *ifndx, *iface;
					ifndx = if_nameindex();
					if (ifndx != NULL)
					{
						for(iface = ifndx; iface->if_index != 0 || iface->if_name != NULL; iface++)
						{
							int iFaceIndex = iface->if_index;
							std::string iFaceName = iface->if_name;

							if(iFaceName == "lo") continue;
							if(iFaceName == "lo0") continue;

							std::string expectedServers = StringFromVector(dns, " ");
							std::string expectedDefaultRoute = StringStartsWith(iFaceName, "tun") ? "yes":"no";

							std::string servers;
							std::string defaultRoute;

							std::string resolveNetifAdapterPath = resolveNetifPath + FsPathSeparator + std::to_string(iFaceIndex);
							
							if(FsFileExists(resolveNetifAdapterPath))
							{
								if(check == false)
								{
									// Backup at start
									std::string resolveNetifAdapterBackupPath = "/etc/systemd_resolve_netif_" + iFaceName + ".eddievpn";								
									if(FsFileExists(resolveNetifAdapterBackupPath) == false)
									{
										FsFileWriteText(resolveNetifAdapterBackupPath, FsFileReadText(resolveNetifAdapterPath));
									}
								}	

								std::map<std::string, std::string> resolveNetIfMap = IniConfigToMap(FsFileReadText(resolveNetifAdapterPath), "", true);
								if (resolveNetIfMap.find("servers") != resolveNetIfMap.end())
									servers = resolveNetIfMap["servers"];
								if (resolveNetIfMap.find("default_route") != resolveNetIfMap.end())
									defaultRoute = resolveNetIfMap["default_route"];
							}

							if(servers != expectedServers)
							{
								std::vector<std::string> args;
								args.push_back("dns");
								args.push_back(StringEnsureInterfaceName(iFaceName));
								
								for (std::vector<std::string>::const_iterator iDns = dns.begin(); iDns != dns.end(); ++iDns)
								{
									args.push_back(StringEnsureIpAddress(*iDns));
								}
								ExecResult execResultDns = ExecEx(resolvectlPath, args);
								if (execResultDns.exit != 0)
									ThrowException("resolvectl issue: " + GetExecResultReport(execResultDns));

								success = true;

								// TOFIX: some users report flood of this, need investigation
								//LogRemote("DNS of the interface '" + iFaceName + "' switched to VPN DNS - via systemd-resolved (from '" + servers + "' to '" + expectedServers + "')");
							}

							if(defaultRoute != expectedDefaultRoute)
							{
								std::vector<std::string> args;
								args.push_back("default-route");
								args.push_back(StringEnsureInterfaceName(iFaceName));
								args.push_back(StringStartsWith(iFaceName, "tun") ? "true":"false");
								ExecResult execResultDefaultRoute = ExecEx(resolvectlPath, args);
								if (execResultDefaultRoute.exit != 0)
									ThrowException("resolvectl issue: " + GetExecResultReport(execResultDefaultRoute));

								success = true;

								// TOFIX: some users report flood of this, need investigation
								//LogRemote("Default Route of the interface '" + iFaceName + "' switched to VPN Route - via systemd-resolved (from '" + defaultRoute + "' to '" + expectedDefaultRoute + "')");
							}
							
						}

						if_freenameindex(ifndx);
					}
				}
				else
				{
					// TOFIX, Linux Arch don't have this directory
					//LogRemote("Detected systemd-resolved active, but " + resolveNetifPath + " missing. Unexpected.");
				}
			}
			else
			{
				LogRemote("Detected systemd-resolved active, but resolvectl missing. Unexpected.");
			}
		}
		
		//if(success == false) // Done anyway
		{
			if (FsFileExists("/etc/resolv.conf")) // /etc/resolv.conf method
			{
				std::string resolvConfExpected = "";
				resolvConfExpected += "#\n";
				resolvConfExpected += "# Created by Eddie. Do not edit.\n";
				resolvConfExpected += "#\n";
				resolvConfExpected += "# Your resolv.conf file is temporarily backed up in /etc/resolv.conf.eddievpn\n";
				resolvConfExpected += "# To restore your resolv.conf file you need to log in as root\n";
				resolvConfExpected += "# and execute the below command from the shell:\n";
				resolvConfExpected += "#\n";
				resolvConfExpected += "# mv /etc/resolv.conf.eddievpn /etc/resolv.conf\n";
				resolvConfExpected += "#\n";

				for (std::vector<std::string>::const_iterator iDns = dns.begin(); iDns != dns.end(); ++iDns)
				{
					resolvConfExpected += "nameserver " + StringEnsureIpAddress(*iDns) + "\n";
				}
				resolvConfExpected += "\n\n";
				
				bool update = false;
				if (FsFileExists("/etc/resolv.conf.eddievpn") == false)
					update = true;
				else
				{
					std::string current = FsFileReadText("/etc/resolv.conf");
					if (current != resolvConfExpected)
						update = true;
				}

				if (update)
				{
					if (FsFileExists("/etc/resolv.conf.eddievpn") == false)
					{
						if (FsFileMove("/etc/resolv.conf", "/etc/resolv.conf.eddievpn") == false)
							ThrowException("resolv.conf move fail");
					}

					if (FsFileWriteText("/etc/resolv.conf", resolvConfExpected) == false)
						ThrowException("resolv.conf write fail");
					// Intentional: world-readable resolv.conf (644), required for system-wide DNS resolution.
					chmod("/etc/resolv.conf", S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);

					LogRemote("DNS of the system switched to VPN DNS - via /etc/resolv.conf");

					success = true;
				}			
			}
		}

		ReplyCommand(commandId, success ? "1":"0");
	}
	else if (command == "dns-switch-restore")
	{
		bool success = false;

		if (FsFileExists("/etc/resolv.conf.eddievpn")) // /etc/resolv.conf method
		{
			if (FsFileExists("/etc/resolv.conf"))
				FsFileDelete("/etc/resolv.conf");
			FsFileMove("/etc/resolv.conf.eddievpn", "/etc/resolv.conf");
			LogRemote("DNS of the system restored - via /etc/resolv.conf");
			success = true;			
		}
		
		std::string systemctlPath = FsLocateExecutable("systemctl", false);
		if (systemctlPath != "" && ExecEx(systemctlPath, { "is-active", "--quiet", "systemd-resolved" }).exit == 0) // systemd-resolved active
		{
			// First, restart, otherwise don't see the resolv.conf switch
			ExecEx(systemctlPath, { "restart", "systemd-resolved" });
			LogRemote("systemd-resolved restarted via systemctl");

			std::string resolvectlPath = FsLocateExecutable("resolvectl", false);
			if (resolvectlPath != "")
			{
				struct if_nameindex *ifndx, *iface;
				ifndx = if_nameindex();
				if (ifndx != NULL)
				{
					for(iface = ifndx; iface->if_index != 0 || iface->if_name != NULL; iface++)
					{
						//int iFaceIndex = iface->if_index;
						std::string iFaceName = iface->if_name;
						
						if(iFaceName == "lo") continue;
						if(iFaceName == "lo0") continue;

						std::string resolveNetifAdapterBackupPath = "/etc/systemd_resolve_netif_" + iFaceName + ".eddievpn";

						if(FsFileExists(resolveNetifAdapterBackupPath))
						{
							std::map<std::string, std::string> resolveNetIfMap = IniConfigToMap(FsFileReadText(resolveNetifAdapterBackupPath), "", true);

							if (resolveNetIfMap.find("servers") != resolveNetIfMap.end())
							{
								std::vector<std::string> args;
								args.push_back("dns");
								args.push_back(StringEnsureInterfaceName(iFaceName));
								std::string servers = resolveNetIfMap["servers"];
								args.push_back(servers);
								ExecResult execResultDns = ExecEx(resolvectlPath, args);
								// No exception if fail
								//if (execResultDns.exit != 0)
								//	ThrowException("resolvectl issue: " + GetExecResultReport(execResultDns));

								LogRemote("DNS of the interface '" + iFaceName + "' restored to '" + servers + "' - via systemd-resolved");
							}

							if (resolveNetIfMap.find("default_route") != resolveNetIfMap.end())
							{
								std::vector<std::string> args;
								args.push_back("default-route");
								args.push_back(StringEnsureInterfaceName(iFaceName));
								std::string defaultRouteValue = (resolveNetIfMap["default_route"] == "yes") ? "yes":"no";
								args.push_back(defaultRouteValue);
								ExecResult execResultDefaultRoute = ExecEx(resolvectlPath, args);
								// No exception if fail
								//if (execResultDefaultRoute.exit != 0)
								//	ThrowException("resolvectl issue: " + GetExecResultReport(execResultDefaultRoute));

								LogRemote("Default Route of the interface '" + iFaceName + "' restored to '" + defaultRouteValue + "' - via systemd-resolved");
							}

							FsFileDelete(resolveNetifAdapterBackupPath);							
						}
						/*
						else
						{
							std::vector<std::string> args;
							args.push_back("revert");
							args.push_back(StringEnsureInterfaceName(interface));
							ExecResult execResultRevert = ExecEx(resolvectlPath, args);
							// No exception if fail
							//if (execResultRevert.exit != 0)
							//	ThrowException("resolvectl issue: " + GetExecResultReport(execResultRevert));						

							LogRemote("DNS of the interface '" + interface + "' restored - via systemd-resolved, revert");
						}
						*/

						success = true;
					}

					if_freenameindex(ifndx);
				}
			}
		}
		
		ReplyCommand(commandId, success ? "1":"0");
	}
	else if (command == "ipv6-block")
	{
		std::vector<std::string> interfaces = FsFilesInPath("/proc/sys/net/ipv6/conf");
		for (std::vector<std::string>::const_iterator i = interfaces.begin(); i != interfaces.end(); ++i)
		{
			std::string interfaceName = *i;

			if (interfaceName == "all") // When switch all, all others autoswitch. Prefer a specific approach.
				continue;

			if (interfaceName == "lo")
				continue;

			if (interfaceName == "lo0")
				continue;

			interfaceName = StringEnsureInterfaceName(interfaceName);
			if (interfaceName.empty() || interfaceName.find("..") != std::string::npos)
				continue;

			std::string path = "/proc/sys/net/ipv6/conf/" + interfaceName + "/disable_ipv6";
			if (FsFileExists(path) == false)
				continue;

			std::string curVal = StringTrim(FsFileReadText(path));

			if (curVal == "1")
			{
				// Nothing to do
			}
			else if (curVal == "0")
			{
				if (FsFileWriteText(path, "1"))
					ReplyCommand(commandId, interfaceName);
				else
					ThrowException("Unexpected error when disable IPv6 on interface " + interfaceName);
			}
			else
			{
				// Unexpected, nothing to do
				LogRemote("Unexpected status " + curVal + " of disable_ipv6 for interface " + interfaceName);
			}
		}
	}
	else if (command == "ipv6-restore")
	{
		std::string interfaceName = StringEnsureInterfaceName(params["interface"]);
		if (interfaceName.empty() || interfaceName.find("..") != std::string::npos)
			ThrowException("Invalid interface name");

		std::string path = "/proc/sys/net/ipv6/conf/" + interfaceName + "/disable_ipv6";
		if (FsFileExists(path) == false)
			ThrowException("Interface not found: " + interfaceName);

		if (FsFileWriteText(path, "0") == false)
			ThrowException("Failed to enable IPv6 on interface " + interfaceName);
	}
	else if (command == "netlock-owned-tables")
	{
		std::string result = "";

		std::string path = FsLocateExecutable("nft", false);
		if (path != "")
		{
			ExecResult ruleset = ExecEx(path, { "list", "ruleset" });
			if (ruleset.exit == 0)
				result = NftablesOwnedTables(ruleset.out);
		}

		ReplyCommand(commandId, result);
	}
	else if (command == "netlock-nftables-available")
	{
		std::string result = "";
		
		if (true)
		{
			/*
			// Try to up kernel module
#ifndef EDDIE_NOLZMA
			int ret = load_kernel_module("nf_tables", "");
			if ((ret != MODULE_LOAD_SUCCESS) && (ret != MODULE_ALREADY_LOADED))
				ThrowException("Unable to initialize nf_tables module");
#else
			*/
			// Exec version, used under Linux Arch, for issue with link LZMA
			std::string modprobePath = FsLocateExecutable("modprobe", false);
			if (modprobePath != "")
			{
				ExecResult modprobeResult = ExecEx(modprobePath, { "nf_tables" });
				if (modprobeResult.exit != 0)
				{
					// An user report that if module is embedded in kernel, the above modprobe fail.
					// Commented, if module are not available, anyway will throw error in successive step				
					//ThrowException("Unable to initialize nf_tables module");
				}
			}
			/*
			#endif
			*/
		}

		bool available = true;

		std::string path = FsLocateExecutable("nft", false);

		if (path == "")
			available = false;

		if (available)
		{
			// Test
			ExecResult result = ExecEx(path, { "list", "ruleset" });
			if (result.exit != 0)
				available = false;

			if (StringTrim(result.err) != "")
				available = false;
		}

		ReplyCommand(commandId, available ? "1" : "0");
	}
	else if (command == "netlock-nftables-activate")
	{
		// nft 'include' is the only ruleset directive that reads a file from disk; Eddie's
		// generated rules never use it. Reject it so a caller cannot exfiltrate file contents
		// through nft error output. The verbose reason stays in the local log only.
		if (StringContain(StringToLower(params["rules"]), "include"))
		{
			LogLocal("Rejected netlock-nftables-activate: rules contain an 'include' directive");
			ThrowException("Invalid netlock rules");
		}

		std::string nft = FsLocateExecutable("nft");

		NetlockStateMoveLegacy();

		std::string pathBackup = FsStatePath("netlock_nftables_backup.nft");

		std::string result = "";

		// Current ruleset
		ExecResult execResultCurrent = ExecEx(nft, { "list", "ruleset" });
		if (execResultCurrent.exit != 0)
			ThrowException("nft issue: " + GetExecResultReport(execResultCurrent));

		// A lock is in the ruleset when it has the rules the client marks with these comments.
		bool lockPresent = (StringContain(execResultCurrent.out, "eddie_ip_filter_OUTPUT_latest_rule")) ||
			(StringContain(execResultCurrent.out, "eddie_ip6_filter_OUTPUT_latest_rule"));

		if ((FsFileExists(pathBackup)) && (lockPresent))
		{
			// A lock that was never deactivated (for example the helper was stopped while it was active): the
			// saved file holds the rules of before that lock and is kept, the rules below replace the lock.
			LogRemote("Network Lock: found active, its rules are replaced; the firewall rules saved before it are kept");
		}
		else
		{
			// A saved file without a lock in the ruleset was left by a lock that is gone (ruleset flushed by
			// another program, or a file of a version that kept it across a restart of the system).
			if (FsFileExists(pathBackup))
				LogRemote("Network Lock: the firewall rules saved by a previous activation are discarded, the lock is not in the firewall");

			// Backup of current
			FsWriteRootOnlyStateFile("netlock_nftables_backup.nft", execResultCurrent.out);
		}

		// Apply new
		std::string path = FsWriteRootOnlyRuntimeFile("netlock_nftables_apply.nft", params["rules"]);
		ExecResult execResultApply = ExecEx(nft, { "-f", path });
		FsFileDelete(path);
		if (execResultApply.exit != 0)
			ThrowException("nft issue: " + GetExecResultReport(execResultApply));

		ReplyCommand(commandId, StringTrim(result));
	}
	else if (command == "netlock-nftables-deactivate")
	{
		std::string nft = FsLocateExecutable("nft");

		NetlockStateMoveLegacy();

		std::string path = FsStatePath("netlock_nftables_backup.nft");

		if (FsFileExists(path))
		{
			ExecResult execResultFlush = ExecEx(nft, { "flush", "ruleset" });
			if (execResultFlush.exit != 0)
				ThrowException("nft issue: " + GetExecResultReport(execResultFlush));

			if (true)
			{
				// There is a bug in iptables-translate, discussed here: https://forums.debian.net/viewtopic.php?t=153296
				// We need to clean rules that trigger a "syntax error" before restore, waiting for a better fix (not related to Eddie, seem related to ip6tables-translate).
				std::string body = FsFileReadText(path);
				std::string source = body;
		
				body = StringDeleteLinesContain(body, "type  ip6");
				body = StringDeleteLinesContain(body, "type  counter");

				if (body != source)
					FsFileWriteText(path, body);
			}

			ExecResult execResultRestore = ExecEx(nft, { "-f", path });
			FsFileDelete(path);

			if (execResultRestore.exit != 0)
				ThrowException("nft issue: " + GetExecResultReport(execResultRestore));
		}
	}	
	else if (command == "netlock-nftables-accept-ip")
	{
		std::string nft = FsLocateExecutable("nft");

		std::string layer = "";
		if (params["layer"] == "ipv4")
			layer = "ip";
		else if (params["layer"] == "ipv6")
			layer = "ip6";
		else
			ThrowException("Unknown layer");

		std::string filter = "";
		if (params["direction"] == "in")
			filter = "INPUT";
		else if (params["direction"] == "out")
			filter = "OUTPUT";
		else
			ThrowException("Unknown direction");

		ExecResult execRulesList = ExecEx(nft, { "-n", "-a", "list", "ruleset" }); // To obtain handles for insert/delete
		if (execRulesList.exit != 0)
			ThrowException("nft issue: " + GetExecResultReport(execRulesList));

		std::string output = "";

		if (params["action"] == "add")
		{
			if (true)
			{
				std::string commentSearch = "eddie_" + layer + "_filter_" + filter + "_latest_rule";
				std::string handle = NftablesSearchHandle(execRulesList.out, commentSearch);
				if (handle == "")
					ThrowException("nft issue: expected rule with comment '" + commentSearch + "' not found");

				std::vector<std::string> args;
				args.push_back("insert");
				args.push_back("rule");
				args.push_back(layer);			
				args.push_back("filter");
				args.push_back(filter);
				args.push_back("position");
				args.push_back(handle);	
				args.push_back(layer);		

				if (params["direction"] == "in")
					args.push_back("saddr");
				else if (params["direction"] == "out")
					args.push_back("daddr");
				else
					ThrowException("Unknown direction");

				args.push_back(StringEnsureCidr(params["cidr"]));

				args.push_back("counter");
				args.push_back("accept");

				std::string comment = params["layer"] + "_" + params["direction"] + "_" + params["cidr"] + "_1";
				args.push_back("comment");
				args.push_back("eddie_ip_" + StringSHA256(comment));

				ExecResult execResultRule = ExecEx(nft, args);
				if (execResultRule.exit != 0)
					ThrowException("nft issue: " + GetExecResultReport(execResultRule));
				//output += GetExecResultReport(execResultRule) + "\n"; // TOCLEAN, removed in 2.24.0
			}			

			// Additional rule for incoming
			if (params["direction"] == "in")
			{
				std::string commentSearch = "eddie_" + layer + "_filter_OUTPUT_latest_rule";
				std::string handle = NftablesSearchHandle(execRulesList.out, commentSearch);
				if (handle == "")
					ThrowException("nft issue: expected rule with comment '" + commentSearch + "' not found");

				std::vector<std::string> args;
				args.push_back("insert");
				args.push_back("rule");
				args.push_back(layer);				
				args.push_back("filter");
				args.push_back("OUTPUT");
				args.push_back("position");
				args.push_back(handle);
				args.push_back(layer);
				args.push_back("daddr");
				args.push_back(StringEnsureCidr(params["cidr"]));

				args.push_back("ct");
				args.push_back("state");
				args.push_back("established");
				args.push_back("counter");
				args.push_back("accept");

				std::string comment = params["layer"] + "_" + params["direction"] + "_" + params["cidr"] + "_2";
				args.push_back("comment");
				args.push_back("eddie_ip_" + StringSHA256(comment));	

				ExecResult execResultRule = ExecEx(nft, args);
				if (execResultRule.exit != 0)
					ThrowException("nft issue: " + GetExecResultReport(execResultRule));
				// output += GetExecResultReport(execResultRule) + "\n"; // TOCLEAN, removed in 2.24.0
			}
		}
		else if (params["action"] == "del")
		{
			if (true)
			{
				std::string commentSearch = params["layer"] + "_" + params["direction"] + "_" + params["cidr"] + "_1";
				std::string handle = NftablesSearchHandle(execRulesList.out, "eddie_ip_" + StringSHA256(commentSearch));
				if (handle != "") // Already removed?
				{
					std::vector<std::string> args;
					args.push_back("delete");
					args.push_back("rule");
					args.push_back(layer);
					args.push_back("filter");
					args.push_back(filter);
					args.push_back("handle");
					args.push_back(handle);	
					ExecResult execResultRule = ExecEx(nft, args); // Ignore if fail								
					//output += GetExecResultReport(execResultRule) + "\n"; // TOCLEAN, removed in 2.24.0
				}				
			}
						
			// Additional rule for incoming
			if (params["direction"] == "in")
			{
				std::string commentSearch = params["layer"] + "_" + params["direction"] + "_" + params["cidr"] + "_2";
				std::string handle = NftablesSearchHandle(execRulesList.out, "eddie_ip_" + StringSHA256(commentSearch));
				if (handle != "") // Already removed?
				{
					std::vector<std::string> args;
					args.push_back("delete");
					args.push_back("rule");
					args.push_back(layer);					
					args.push_back("filter");
					args.push_back("OUTPUT");
					args.push_back("handle");
					args.push_back(handle);									
					ExecResult execResultRule = ExecEx(nft, args); // Ignore if fail								
					//output += GetExecResultReport(execResultRule) + "\n"; // TOCLEAN, removed in 2.24.0
				}				
			}
		}
		else
			ThrowException("Unknown action");

		ReplyCommand(commandId, StringTrim(output));
	}
	else if (command == "netlock-nftables-interface")
	{
		std::string nft = FsLocateExecutable("nft");

		ExecResult execRulesList = ExecEx(nft, { "-n", "-a", "list", "ruleset" }); // To obtain handles for insert/delete
		if (execRulesList.exit != 0)
			ThrowException("nft issue: " + GetExecResultReport(execRulesList));
		
		std::string id = StringEnsureInterfaceName(params["id"]);
		std::string action = params["action"];
		
		std::vector<std::string> layers;
		if (params["ipv4"] == "1")
			layers.push_back("ip");
		if (params["ipv6"] == "1")
			layers.push_back("ip6");

		std::vector<std::string> filters;
		filters.push_back("INPUT");
		filters.push_back("FORWARD");
		filters.push_back("OUTPUT");
		
		for (std::vector<std::string>::const_iterator l = layers.begin(); l != layers.end(); ++l)
		{
			std::string layer = *l;

			for (std::vector<std::string>::const_iterator f = filters.begin(); f != filters.end(); ++f)
			{
				std::string filter = *f;

				if (action == "add")
				{
					std::string commentSearch = "eddie_" + layer + "_filter_" + filter + "_latest_rule";
					std::string handle = NftablesSearchHandle(execRulesList.out, commentSearch);
					if (handle == "")
						ThrowException("nft issue: expected rule with comment '" + commentSearch + "' not found");

					std::vector<std::string> args;					
					args.push_back("insert");
					args.push_back("rule");					
					args.push_back(layer);
					args.push_back("filter");
					args.push_back(filter);
					args.push_back("position");
					args.push_back(handle);					
					if (filter == "INPUT")
						args.push_back("iifname");
					else if (filter == "FORWARD")
						args.push_back("iifname");
					else if (filter == "OUTPUT")
						args.push_back("oifname");
					args.push_back(id);					
					args.push_back("counter");
					args.push_back("accept");
					args.push_back("comment");
					args.push_back("eddie_" + layer + "_filter_" + filter + "_interface_" + id);

					ExecResult execRule = ExecEx(nft, args);					
					if (execRule.exit != 0)
						ThrowException("nft issue: " + GetExecResultReport(execRule));
				}
				else if (action == "del")
				{
					std::string commentSearch = "eddie_" + layer + "_filter_" + filter + "_interface_" + id;
					std::string handle = NftablesSearchHandle(execRulesList.out, commentSearch);
					if (handle != "") // Already removed?
					{
						std::vector<std::string> args;
						args.push_back("delete");
						args.push_back("rule");
						args.push_back(layer);					
						args.push_back("filter");
						args.push_back(filter);
						args.push_back("handle");
						args.push_back(handle);									
					
						ExecEx(nft, args); // Ignore if fail
					}					
				}
			}
		}
	}
	else if (command == "netlock-iptables-available")
	{
		std::string compatibility = params["compatibility"];
		std::string result = "";

		std::vector<std::string> layers;
		layers.push_back("ipv4");
		layers.push_back("ipv6");
		std::vector<std::string> actions;
		actions.push_back("");
		actions.push_back("save");
		actions.push_back("restore");

		// Try to up kernel module - Some distro don't have it loaded by default
		if (true)
		{
			/*
#ifndef EDDIE_NOLZMA
			int ret = load_kernel_module("iptable_filter", "");
			if ((ret != MODULE_LOAD_SUCCESS) && (ret != MODULE_ALREADY_LOADED))
				ThrowException("Unable to initialize iptable_filter module");
#else
			*/
			// Exec version, used under Linux Arch, for issue with link LZMA
			std::string modprobePath = FsLocateExecutable("modprobe", false);
			if (modprobePath != "")
			{
				ExecResult modprobeIptable4FilterResult = ExecEx(modprobePath, { "iptable_filter" });
				if (modprobeIptable4FilterResult.exit != 0)
				{
					// An user report that if module is embedded in kernel, the above modprobe fail.
					// Commented, if module are not available, anyway will throw error in successive step				
					//ThrowException("Unable to initialize iptable_filter module");
				}
			}
			/*
#endif
			*/
		}

		if (true)
		{
			/*
#ifndef EDDIE_NOLZMA
			int ret = load_kernel_module("ip6table_filter", "");
			if ((ret != MODULE_LOAD_SUCCESS) && (ret != MODULE_ALREADY_LOADED))
				ThrowException("Unable to initialize iptable_filter module");
#else
			*/
			// Exec version, used under Linux Arch, for issue with link LZMA
			std::string modprobePath = FsLocateExecutable("modprobe", false);
			if (modprobePath != "")
			{
				ExecResult modprobeIptable6FilterResult = ExecEx(modprobePath, { "ip6table_filter" });
				if (modprobeIptable6FilterResult.exit != 0)
				{
					// An user report that if module is embedded in kernel, the above modprobe fail.
					// Commented, if module are not available, anyway will throw error in successive step				
					//ThrowException("Unable to initialize ip6table_filter module");
				}
			}
			/*
#endif
			*/
		}

		for (std::vector<std::string>::const_iterator l = layers.begin(); l != layers.end(); ++l)
		{
			std::string layer = *l;
			bool available = true;
			
			for (std::vector<std::string>::const_iterator a = actions.begin(); a != actions.end(); ++a)
			{
				std::string action = *a;
				
				std::string path = IptablesExecutable(compatibility, layer, action, false);
				if (path == "")
					available = false;
			}

			if (available)
			{
				if (true)
				{
					// In some distro, for example Pop, even modprobe don't load module, so the iptables-save below return empty.
					// Test insert/delete a useless rule.
					std::vector<std::string> args;
					args.resize(10);
					args[0] = "-A";
					args[1] = "INPUT";
					args[2] = "-s";
					if (layer == "ipv4")
						args[3] = "127.0.0.1";
					else if (layer == "ipv6")
						args[3] = "::1";
					args[4] = "-p";
					args[5] = "tcp";
					args[6] = "--dport";
					args[7] = "59126";
					args[8] = "-j";
					args[9] = "ACCEPT";
					
					ExecResult resultI = ExecEx(IptablesExecutable(compatibility, layer, ""), args);
					if (resultI.exit != 0)
						available = false;
					args[0] = "-D";
					ExecResult resultD = ExecEx(IptablesExecutable(compatibility, layer, ""), args);
					if (resultD.exit != 0)
						available = false;
				}
				
				// Test save
				ExecResult result = ExecEx(IptablesExecutable(compatibility, layer, "save"), {});
				if (result.exit != 0)
					available = false;

				// ex. -legacy tables present
				if (StringTrim(result.err) != "")
					available = false;
								
				if (StringContain(result.out, "*filter") == false)
					available = false;
			}
			
			if (available)
				result += layer + ";";
		}

		ReplyCommand(commandId, result);
	}
	else if (command == "netlock-iptables-activate")
	{
		std::string compatibility = params["compatibility"];

		NetlockStateMoveLegacy();

		std::string pathIPv4 = FsStatePath("netlock_iptables_backup_ipv4.txt");
		std::string pathIPv6 = FsStatePath("netlock_iptables_backup_ipv6.txt");
		
		std::string result = "";

		std::vector<std::string> args;

		// A saved file found here is of a lock that was never deactivated (for example the helper was stopped
		// while it was active): it holds the rules of before that lock and is kept, the rules below replace the lock.
		if ((FsFileExists(pathIPv4)) || (FsFileExists(pathIPv6)))
			LogRemote("Network Lock: firewall rules saved by a previous activation found and kept, the rules of the lock are loaded again");

		// Backup of current
		if ((params.count("rules-ipv4") > 0) && (FsFileExists(pathIPv4) == false))
		{
			std::string backupIPv4 = IptablesExec(IptablesExecutable(compatibility, "ipv4", "save"), args, false, "");
			if (StringContain(backupIPv4, "*filter") == false)
				ThrowException("iptables don't reply, probably kernel modules issue");
			FsWriteRootOnlyStateFile("netlock_iptables_backup_ipv4.txt", backupIPv4);
		}
		if ((params.count("rules-ipv6") > 0) && (FsFileExists(pathIPv6) == false))
		{
			std::string backupIPv6 = IptablesExec(IptablesExecutable(compatibility, "ipv6", "save"), args, false, "");
			if (StringContain(backupIPv6, "*filter") == false)
				ThrowException("ip6tables don't reply, probably kernel modules issue");
			FsWriteRootOnlyStateFile("netlock_iptables_backup_ipv6.txt", backupIPv6);
		}

		// Apply new
		if (params.count("rules-ipv4") > 0)
			result += IptablesExec(IptablesExecutable(compatibility, "ipv4", "restore"), args, true, params["rules-ipv4"]);
		if (params.count("rules-ipv6") > 0)
			result += IptablesExec(IptablesExecutable(compatibility, "ipv6", "restore"), args, true, params["rules-ipv6"]);

		ReplyCommand(commandId, StringTrim(result));
	}
	else if (command == "netlock-iptables-deactivate")
	{
		std::string compatibility = params["compatibility"];

		NetlockStateMoveLegacy();

		std::string pathIPv4 = FsStatePath("netlock_iptables_backup_ipv4.txt");
		std::string pathIPv6 = FsStatePath("netlock_iptables_backup_ipv6.txt");

		std::string result = "";

		if (FsFileExists(pathIPv4))
		{
			std::vector<std::string> args;
			std::string body = FsFileReadText(pathIPv4);
			result += IptablesExec(IptablesExecutable(compatibility, "ipv4", "restore"), args, true, body);

			FsFileDelete(pathIPv4);
		}

		if (FsFileExists(pathIPv6))
		{
			std::vector<std::string> args;
			std::string body = FsFileReadText(pathIPv6);
			result += IptablesExec(IptablesExecutable(compatibility, "ipv6", "restore"), args, true, body);

			FsFileDelete(pathIPv6);
		}
		
		ReplyCommand(commandId, StringTrim(result));
	}
	else if (command == "netlock-iptables-accept-ip")
	{
		std::string compatibility = params["compatibility"];

		std::string path = "";
		std::vector<std::string> args1;
		std::vector<std::string> args2;
		bool stdinWrite = false;
		std::string stdinBody = "";
		int nCommands = 1;

		if (params["layer"] == "ipv4")
			path = IptablesExecutable(compatibility, "ipv4", "");
		else if (params["layer"] == "ipv6")
			path = IptablesExecutable(compatibility, "ipv6", "");
		else
			ThrowException("Unknown layer");

		std::string directionName = "";
		std::string directionIp = "";
		if (params["direction"] == "in")
		{
			directionName = "INPUT";
			directionIp = "-s";
		}
		else if (params["direction"] == "out")
		{
			directionName = "OUTPUT";
			directionIp = "-d";
		}
		else
			ThrowException("Unknown direction");

		if (params["action"] == "add")
		{
			args1.push_back("-I");
			args1.push_back(directionName);
			args1.push_back("1");
			args1.push_back(directionIp);
		}
		else if (params["action"] == "del")
		{
			args1.push_back("-D");
			args1.push_back(directionName);
			args1.push_back(directionIp);
		}
		else
			ThrowException("Unknown action");

		args1.push_back(StringEnsureCidr(params["cidr"]));
		args1.push_back("-j");
		args1.push_back("ACCEPT");

		// Additional rule for incoming
		if ((directionName == "INPUT") && (directionIp == "-s"))
		{
			nCommands++;
			if (params["action"] == "add")
			{
				args2.push_back("-I");
				args2.push_back("OUTPUT");
				args2.push_back("1");
				args2.push_back("-d");
			}
			else if (params["action"] == "del")
			{
				args2.push_back("-D");
				args2.push_back("OUTPUT");
				args2.push_back("-d");
			}
			else
				ThrowException("Unknown action");

			args2.push_back(StringEnsureCidr(params["cidr"]));
			args2.push_back("-m");
			args2.push_back("state");
			args2.push_back("--state");
			args2.push_back("ESTABLISHED");
			args2.push_back("-j");
			args2.push_back("ACCEPT");
		}

		std::string output = "";

		if (params["action"] == "add")
		{
			for (int l = 0; l < nCommands; l++)
			{
				std::vector<std::string>* args;
				if (l == 0)
					args = &args1;
				else
					args = &args2;

				output += IptablesExec(path, *args, stdinWrite, stdinBody);
			}
		}
		else
		{
			for (int l = 0; l < nCommands; l++)
			{
				std::vector<std::string>* args;
				if (l == 0)
					args = &args1;
				else
					args = &args2;

				// A rule already missing is not an error.
				try
				{
					IptablesExec(path, *args, stdinWrite, stdinBody);
				}
				catch (const std::exception&)
				{
				}
			}
		}

		ReplyCommand(commandId, StringTrim(output));
	}
	else if (command == "netlock-iptables-interface")
	{
		std::string compatibility = params["compatibility"];

		std::string id = StringEnsureInterfaceName(params["id"]);
		std::string action = params["action"];
		
		std::vector<std::string> layers;
		if (params["ipv4"] == "1")
			layers.push_back("ipv4");
		if (params["ipv6"] == "1")
			layers.push_back("ipv6");
		
		for (std::vector<std::string>::const_iterator l = layers.begin(); l != layers.end(); ++l)
		{
			std::string layer = *l;
			if (action == "add")
			{
				std::vector<std::string> args;
				args.push_back("-I");
				args.push_back("?");
				args.push_back("1");
				args.push_back("?");
				args.push_back(id);
				args.push_back("-j");
				args.push_back("ACCEPT");
				
				args[1] = "INPUT";
				args[3] = "-i";
				IptablesExec(IptablesExecutable(compatibility, layer,""), args, false, "");
				
				args[1] = "FORWARD";
				args[3] = "-i";
				IptablesExec(IptablesExecutable(compatibility, layer,""), args, false, "");
				
				args[1] = "OUTPUT";
				args[3] = "-o";
				IptablesExec(IptablesExecutable(compatibility, layer,""), args, false, "");
			}
			else if (action == "del")
			{
				std::vector<std::string> args;
				args.push_back("-D");
				args.push_back("?");
				args.push_back("?");
				args.push_back(id);
				args.push_back("-j");
				args.push_back("ACCEPT");
				
				args[1] = "INPUT";
				args[2] = "-i";
				IptablesExec(IptablesExecutable(compatibility, layer,""), args, false, "");
				
				args[1] = "FORWARD";
				args[2] = "-i";
				IptablesExec(IptablesExecutable(compatibility, layer,""), args, false, "");
				
				args[1] = "OUTPUT";
				args[2] = "-o";
				IptablesExec(IptablesExecutable(compatibility, layer,""), args, false, "");
			}
		}
	}
	else if (command == "route-list")
	{
		std::string json = GetRoutesAsJson();

		ReplyCommand(commandId, json);
	}
	else if (command == "route")
	{
		std::vector<std::string> args;

		if (params["layer"] == "ipv4")
			args.push_back("-4");
		else if (params["layer"] == "ipv6")
			args.push_back("-6");
		args.push_back("route");
		args.push_back(StringEnsureAlphaNumeric(params["action"]));
		args.push_back(StringEnsureCidr(params["destination"]));
		if (params.find("gateway") != params.end())
		{
			args.push_back("via");
			args.push_back(StringEnsureIpAddress(params["gateway"]));
		}
		if (params.find("interface") != params.end())
		{
			args.push_back("dev");
			args.push_back(StringEnsureInterfaceName(params["interface"]));
		}
		if (params.find("metric") != params.end())
		{
			args.push_back("metric");
			args.push_back(StringEnsureNumericInt(params["metric"]));
		}

		ExecResult execResult = ExecEx(FsLocateExecutable("ip"), args);
		if (execResult.exit != 0)
			ThrowException(GetExecResultReport(execResult));
	}
	else if (command == "wireguard-version")
	{
		std::string versionPath = "/sys/module/wireguard/version";
		if (FsFileExists(versionPath) == false)
		{
			// Try to up
			std::string modprobePath = FsLocateExecutable("modprobe", false);
			if (modprobePath != "")
			{
				ExecResult modprobeResult = ExecEx(modprobePath, { "wireguard" });
				if (modprobeResult.exit != 0)
				{
					// An user report that if module is embedded in kernel, the above modprobe fail.
					// Commented, if module are not available, anyway will throw error in successive step				
					//ThrowException("Unable to initialize wireguard module");
				}
			}
		}

		std::string version = "";
		if (FsFileExists(versionPath))
			version = FsFileReadText(versionPath);
		ReplyCommand(commandId, version);
	}
	else if (command == "wireguard")
	{
		std::string id = params["id"];
		std::string action = params["action"];
		std::string interfaceId = StringEnsureInterfaceName(params["interface"]);
		if (interfaceId.empty())
			ThrowException("Invalid interface name");

		if (action == "stop")
		{
			WireGuardStopRequest(id);
		}
		else if (action == "start")
		{
			std::string config = params["config"];
			std::string checkResult = CheckValidWireGuardConfig(config);
			if (checkResult != "")
			{
				ThrowException("Not supported WireGuard config: " + checkResult);
			}
			else
			{
				unsigned long handshakeTimeoutFirst = StringToULong(params["handshake_timeout_first"]);
				unsigned long handshakeTimeoutConnected = StringToULong(params["handshake_timeout_connected"]);

				WireGuardSession wireguardSession(this, id);

				try
				{
					std::map<std::string, std::string> configmap = IniConfigToMap(config);

					std::string ipPath = FsLocateExecutable("ip");

					ReplyCommand(commandId, "log:setup-start");

					// Intentional: configure WireGuard via in-kernel UAPI.
					// Try to delete interface if already exists
					if (FsDirectoryExists("/proc/sys/net/ipv4/conf/" + interfaceId))
						ExecEx(ipPath, { "link", "delete", "dev", interfaceId });

					// Configure WireGuard Peer
					/*
					// Prefer old syntax for more compiler support
					wg_peer wgPeer = {
						.flags = wg_peer_flags(0)
					};
					*/
					wg_peer wgPeer;
					memset(&wgPeer, 0, sizeof wgPeer);
					wgPeer.flags = wg_peer_flags(0);

					if (configmap.find("peer.publickey") != configmap.end())
					{
						wgPeer.flags = wg_peer_flags(wgPeer.flags | WGPEER_HAS_PUBLIC_KEY);
						wg_key_from_base64(wgPeer.public_key, configmap["peer.publickey"].c_str());
					}
					if (configmap.find("peer.presharedkey") != configmap.end())
					{
						wgPeer.flags = wg_peer_flags(wgPeer.flags | WGPEER_HAS_PRESHARED_KEY);
						wg_key_from_base64(wgPeer.preshared_key, configmap["peer.presharedkey"].c_str());
					}
					if (configmap.find("peer.persistentkeepalive") != configmap.end())
					{
						wgPeer.flags = wg_peer_flags(wgPeer.flags | WGPEER_HAS_PERSISTENT_KEEPALIVE_INTERVAL);
						wgPeer.persistent_keepalive_interval = StringToInt(configmap["peer.persistentkeepalive"]);
					}
					if (configmap.find("peer.allowedips") != configmap.end())
					{
						wgPeer.flags = wg_peer_flags(wgPeer.flags | WGPEER_REPLACE_ALLOWEDIPS);
						WireGuardParseAllowedIPs(configmap["peer.allowedips"].c_str(), &wgPeer);
					}

					if (configmap.find("peer.endpoint") != configmap.end())
					{
						std::size_t posPort = configmap["peer.endpoint"].find_last_of(":");
						if (posPort == std::string::npos)
							ThrowException("Port not found");
						std::string configEndpointIp = configmap["peer.endpoint"].substr(0, posPort);
						int configEndpointPort = StringToInt(configmap["peer.endpoint"].substr(posPort + 1));

						int err = inet_pton(AF_INET, configEndpointIp.c_str(), &wgPeer.endpoint.addr4.sin_addr);
						if (err == 1)
						{
							wgPeer.endpoint.addr.sa_family = AF_INET;
							wgPeer.endpoint.addr4.sin_port = htons(configEndpointPort);
						}
						else
						{
							if (configEndpointIp.length() > 2)
								configEndpointIp = configEndpointIp.substr(1, configEndpointIp.length() - 2); // remove []
							err = inet_pton(AF_INET6, configEndpointIp.c_str(), &wgPeer.endpoint.addr6.sin6_addr);
							if (err == 1)
							{
								wgPeer.endpoint.addr.sa_family = AF_INET6;
								wgPeer.endpoint.addr6.sin6_port = htons(configEndpointPort);
							}
							else
								ThrowException("Unknown endpoint");
						}
					}

					// Configure WireGuard Device
					/*
					// Prefer old syntax for more compiler support
					wg_device wgDevice = {
						.flags = wg_device_flags(0)
					};
					*/
					wg_device wgDevice;
					memset(&wgDevice, 0, sizeof wgDevice);
					wgDevice.flags = wg_device_flags(0);

					strcpy(wgDevice.name, interfaceId.c_str());
					// WGDEVICE_HAS_PUBLIC_KEY ?
					if (configmap.find("interface.privatekey") != configmap.end())
					{
						wgDevice.flags = wg_device_flags(wgDevice.flags | WGDEVICE_HAS_PRIVATE_KEY);
						wg_key_from_base64(wgDevice.private_key, configmap["interface.privatekey"].c_str());
					}
					if (configmap.find("interface.listenport") != configmap.end())
					{
						wgDevice.flags = wg_device_flags(wgDevice.flags | WGDEVICE_HAS_LISTEN_PORT);
						wgDevice.listen_port = StringToInt(configmap["interface.listenport"]);
					}
					if (configmap.find("interface.fwmark") != configmap.end())
					{
						wgDevice.flags = wg_device_flags(wgDevice.flags | WGDEVICE_HAS_FWMARK);
						wgDevice.fwmark = StringToInt(configmap["interface.fwmark"]);
					}

					wgDevice.first_peer = &wgPeer;
					wgDevice.last_peer = &wgPeer;

					if (wg_add_device(wgDevice.name) < 0)
						ThrowException("Unable to add device");

					NetworkManagerSetInterfaceUnmanaged(interfaceId);

					if (wg_set_device(&wgDevice) < 0)
						ThrowException("Unable to setup device");

					// Add interface addresses
					if (configmap.find("interface.address") != configmap.end())
					{
						std::vector<std::string> interfaceAddresses = StringToVector(configmap["interface.address"], ',');
						for (std::vector<std::string>::const_iterator i = interfaceAddresses.begin(); i != interfaceAddresses.end(); ++i)
						{
							std::string address = *i;

							std::string flagLayer = "";
							if (StringIsIPv4(address))
								flagLayer = "-4";
							else if (StringIsIPv6(address))
								flagLayer = "-6";

							if (flagLayer == "")
								ThrowException("Unknown address type '" + address + "'");

							if (ExecEx(ipPath, { flagLayer, "address", "add", address, "dev", interfaceId }).exit != 0)
								ThrowException("Failed to add address '" + address + "'");
						}
					}

					if (configmap.find("interface.mtu") != configmap.end())
					{
						int mtu = StringToInt(configmap["interface.mtu"]);

						if (ExecEx(ipPath, { "link", "set", "mtu", StringFrom(mtu), "dev", interfaceId }).exit != 0)
							ThrowException("Failed to set mtu '" + StringFrom(mtu) + "'");
					}

					// Interface up
					if (ExecEx(ipPath, { "link", "set", interfaceId, "up" }).exit != 0)
						ThrowException("Failed to set interface '" + interfaceId + "' up");

					ReplyCommand(commandId, "log:setup-complete");

					ReplyCommand(commandId, "log:setup-interface");

					unsigned long handshakeStart = GetTimestampUnix();
					unsigned long handshakeLast = 0;

					for (;;)
					{
						unsigned long handshakeNow = WireGuardLastHandshake(interfaceId);

						if (handshakeLast != handshakeNow)
						{
							if (handshakeLast == 0)
							{
								// First							
								ReplyCommand(commandId, "log:handshake-first");
							}

							//ReplyCommand(commandId, "log:last-handshake:" + StringFrom(handshakeNow));
							handshakeLast = handshakeNow;
						}

						unsigned long timeNow = GetTimestampUnix();
						if (handshakeLast > 0)
						{
							unsigned long handshakeDelta = timeNow - handshakeLast;

							if (handshakeDelta > handshakeTimeoutConnected)
							{
								// Too much, suggest disconnect
								ReplyCommand(commandId, "log:handshake-out");
							}
						}
						else
						{
							unsigned long handshakeDelta = timeNow - handshakeStart;

							if (handshakeDelta > handshakeTimeoutFirst)
							{
								// Too much, suggest disconnect
								ReplyCommand(commandId, "log:handshake-out");
							}
						}

						// Check stop requested
						if (WireGuardIsStopRequested(id))
						{
							ReplyCommand(commandId, "log:stop-requested");
							break;
						}

						Sleep(1000);
					}
				}
				catch (std::exception& e)
				{
					ReplyCommand(commandId, "err:" + std::string(e.what()));
				}
				catch (...)
				{
					ReplyCommand(commandId, "err:Unknown exception");
				}

				ReplyCommand(commandId, "log:stop-interface");

				if (wg_del_device(interfaceId.c_str()) < 0)
					LogRemote("WireGuard > Unable to delete device");

				ReplyCommand(commandId, "log:stop");
			}			
		}
	}
	else
	{
		IPosix::Do(commandId, command, params);
	}
}

bool Impl::IsServiceInstalled()
{
	if (FsDirectoryExists(systemdPath))
	{
		if (FsFileExists(systemdUnitPath))
		{
			return true;
		}
	}

	return false;
}

bool Impl::ServiceInstall()
{
	if (m_hasSystemd)
	{
		std::string systemctlPath = FsLocateExecutable("systemctl", false);
		if (systemctlPath == "")
			return true;

		if (FsFileExists(systemdUnitPath)) // Remove if exists
		{
			ExecEx(systemctlPath, { "stop", systemdUnitName });
			ExecEx(systemctlPath, { "disable", systemdUnitName });
			FsFileDelete(systemdUnitPath);
		}

		std::string elevatedPath = GetProcessPathCurrent();

		std::string serviceExecStart = "";
		if (CanRunInPlace())
		{
			ServiceDirRemove();
			serviceExecStart = "\"" + elevatedPath + "\" \"mode=service\"";
		}
		else
		{
			// The service runs a copy of the helper and of the tools, see IBase::ServiceDirPrepare.
			std::string elevatedCopy = ServiceDirPrepare();
			if (elevatedCopy == "")
				return false;

			serviceExecStart = "\"" + elevatedCopy + "\" \"mode=service\"";
		}

		// Launcher installed by versions before 2.27.3.
		if (FsFileExists(serviceLauncherPath))
			FsFileDelete(serviceLauncherPath);

		// List of hashes of the folder this service is installed from, read by the client gate.
		if (IntegrityCheckUpdate("service") == false)
			return false;

		std::string unit = "";
		unit += "[Unit]\n";
		unit += "Description=" + serviceDesc + "\n";
		unit += "Requires=network.target\n";
		unit += "After=network.target\n";
		unit += "\n";
		unit += "[Service]\n";
		unit += "Type=simple\n";
		unit += "ExecStart=" + serviceExecStart + "\n";
		unit += "Restart=always\n";
		unit += "RestartSec=5s\n";
		unit += "TimeoutStopSec=5s\n";
		unit += "User=root\n";
		unit += "Group=root\n";
		unit += "\n";
		unit += "[Install]\n";
		unit += "WantedBy=multi-user.target\n";

		FsFileWriteText(systemdUnitPath, unit);		

		ExecResult enableResult = ExecEx(systemctlPath, { "enable", systemdUnitName });
		if (enableResult.exit != 0)
		{
			LogLocal("Enable " + systemdUnitName + " failed");
			return false;
		}

		ExecResult startResult = ExecEx(systemctlPath, { "start", systemdUnitName });
		if (startResult.exit != 0)
		{
			LogLocal("Start " + systemdUnitName + " failed");
			return false;
		}

		LogRemote("Service installed");

		return true;
	}
	else
	{
		LogLocal("Can't create service in this OS");
	}

	// Intentional: return true when no systemd; false breaks deb postinst on non-service distros.
	return true;
}

bool Impl::ServiceUninstall()
{
	if (FsFileExists(systemdUnitPath))
	{
		std::string systemctlPath = FsLocateExecutable("systemctl", false);
		if (systemctlPath != "")
		{
			ExecEx(systemctlPath, { "stop", systemdUnitName });
			ExecEx(systemctlPath, { "disable", systemdUnitName });
		}
		FsFileDelete(systemdUnitPath);
	}

	// Launcher installed by versions before 2.27.3.
	if (FsFileExists(serviceLauncherPath))
	{
		FsFileDelete(serviceLauncherPath);
	}

	ServiceDirRemove();

	IntegrityCheckClean("service");

	LogRemote("Service uninstalled");

	return true;
}

std::string Impl::SystemWideDataPath()
{
	return GetPrivilegedDataDir() + "/eddie-vpn.dat";
}

std::string Impl::GetStateDir()
{
	// /run/eddie-vpn/state. Its files are the firewall rules found when Network Lock was activated; /run is
	// emptied at every boot, as the rules of the kernel are.
	return GetIpcRuntimeDir() + "/state";
}

// --------------------------
// Virtual Pure, OS
// --------------------------

std::string Impl::GetProcessPathCurrent()
{
	char buffer[4096];
	int n = readlink("/proc/self/exe", buffer, sizeof(buffer));
	if (n == -1)
	{
		ThrowException("Fail to detect exe path");
		return "";
	}
	else
	{
		std::string path = std::string(buffer, n);
		return path;
	}
}

std::string Impl::GetProcessPathOfId(int pid)
{
	char fullPath[FILENAME_MAX];
	std::string procExePath = "/proc/" + std::to_string(pid) + "/exe";
	int length = readlink(procExePath.c_str(), fullPath, sizeof(fullPath));
	if (length < 0)
		return "";
	else if (length >= FILENAME_MAX)
		return "";
	else
		return std::string(fullPath, length);
}

std::string Impl::GetUserNameOfId(const std::string& userId)
{
	// Read from /etc/passwd (name:password:uid:...): this helper is linked statically, where the getpw*
	// functions depend on the NSS libraries of the running system. A user known only to a directory
	// service has no name here.
	std::istringstream passwd(FsFileReadText("/etc/passwd"));
	std::string line;
	while (std::getline(passwd, line))
	{
		size_t nameEnd = line.find(':');
		if (nameEnd == std::string::npos)
			continue;
		size_t passwordEnd = line.find(':', nameEnd + 1);
		if (passwordEnd == std::string::npos)
			continue;
		size_t uidEnd = line.find(':', passwordEnd + 1);
		if (uidEnd == std::string::npos)
			continue;

		if (line.substr(passwordEnd + 1, uidEnd - passwordEnd - 1) == userId)
			return line.substr(0, nameEnd);
	}

	return "";
}

std::string Impl::GetPrivilegedDataDir()
{
	return "/var/lib/eddie-vpn";
}

int Impl::GetSocketPeerPid(HSOCKET s)
{
	struct ucred peerCred;
	socklen_t peerCredLen = sizeof(peerCred);
	if (getsockopt(s, SOL_SOCKET, SO_PEERCRED, &peerCred, &peerCredLen) != 0)
		return 0;
	return peerCred.pid;
}

bool Impl::GetSocketPeerUid(HSOCKET s, uid_t& uid)
{
	struct ucred peerCred;
	socklen_t peerCredLen = sizeof(peerCred);
	if (getsockopt(s, SOL_SOCKET, SO_PEERCRED, &peerCred, &peerCredLen) != 0)
		return false;
	uid = peerCred.uid;
	return true;
}

// --------------------------
// Private
// --------------------------

void Impl::NetlockStateMoveLegacy()
{
	// Versions 2.26.1 - 2.27.2 saved the rules found at the activation of Network Lock in /var/lib/eddie-vpn/state.
	// A file found there is moved to the state directory, where the netlock commands look for it.
	std::string legacyDir = GetPrivilegedDataDir() + "/state";
	if ((FsDirectoryExists(legacyDir) == false) || (FsDirectoryIsRootOnly(legacyDir) == false))
		return;

	const char* names[] = { "netlock_nftables_backup.nft", "netlock_iptables_backup_ipv4.txt", "netlock_iptables_backup_ipv6.txt" };
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
	{
		std::string legacyPath = legacyDir + "/" + names[i];
		if (FsFileExists(legacyPath) == false)
			continue;

		if (FsFileExists(FsStatePath(names[i])) == false)
			FsWriteRootOnlyStateFile(names[i], FsFileReadText(legacyPath));

		FsFileDelete(legacyPath);
	}

	FsDirectoryDelete(legacyDir, false);
}

std::string Impl::IptablesExecutable(const std::string& compatibility, const std::string& layer, const std::string& action, const bool throwException)
{
	std::string name = "";

	if (layer == "ipv4")
		name += "iptables";
	else if (layer == "ipv6")
		name += "ip6tables";
	else
		return "";

	if (compatibility != "") // can be "" or "nft" or "legacy"
		name += "-" + compatibility;

	if (action != "")
		name += "-" + action;
	
	std::string path = FsLocateExecutable(name, throwException);
	return path;
}

std::string Impl::IptablesExec(const std::string& path, const std::vector<std::string>& args, const bool stdinWrite, const std::string stdinBody)
{
	std::string stdout;
	std::string stderr;
	bool done = false;
	std::string output;

	for (int t = 0; t < 10; t++)
	{
		int exitCode = ExecRaw(path, args, stdinWrite, stdinBody, stdout, stderr);

		if (StringContain(StringToLower(stderr), "temporarily unavailable")) // Older Debian (iptables without --wait)
		{
			usleep(500000);
			continue;
		}

		if (StringContain(StringToLower(stderr), "xtables lock")) // Newest Debian (iptables with --wait but not automatic)
		{
			usleep(500000);
			continue;
		}

		if (exitCode != 0)
			ThrowException(stderr);
		else
		{
			done = true;
			output += stdout + "\n";
			break;
		}
	}

	if (done == false)
		ThrowException(stderr);

	return output;
}

std::string Impl::NftablesSearchHandle(const std::string& rulesList, const std::string& comment)
{
	size_t commentPos = rulesList.find(comment);
	if (commentPos == std::string::npos)
		return "";
	size_t handlePos = rulesList.find("# handle", commentPos);
	if (handlePos == std::string::npos)
		return "";
	handlePos += 9;
	size_t handleEndPos = rulesList.find("\n", handlePos);
	if (handleEndPos == std::string::npos)
		return "";

	return rulesList.substr(handlePos, handleEndPos-handlePos);
}

std::string Impl::NftablesOwnedTables(const std::string& ruleset)
{
	std::string result = "";

	std::string tableId = "";
	std::string tableOwner = "";
	bool tablePreamble = false;

	std::vector<std::string> lines = StringToVector(ruleset, '\n', false);
	for (std::vector<std::string>::const_iterator iL = lines.begin(); iL != lines.end(); ++iL)
	{
		std::string line = StringTrim(*iL);

		if (StringStartsWith(line, "table "))
		{
			tableId = "";
			tableOwner = "";
			tablePreamble = true;

			std::string header = line.substr(6);

			size_t commentPos = header.find('#');
			if (commentPos != std::string::npos)
			{
				std::string comment = StringTrim(header.substr(commentPos + 1));
				if (StringStartsWith(comment, "progname "))
					tableOwner = StringTrim(comment.substr(9));

				header = header.substr(0, commentPos);
			}

			std::vector<std::string> fields = StringToVector(StringTrim(header, "\t\n\v\f\r {"), ' ');
			if (fields.size() >= 2)
				tableId = fields[0] + "/" + fields[1];
		}
		else if (tablePreamble)
		{
			if (StringStartsWith(line, "flags "))
			{
				std::vector<std::string> flags = StringToVector(StringTrim(line.substr(6), "\t\n\v\f\r ;"), ',');
				for (std::vector<std::string>::const_iterator iF = flags.begin(); iF != flags.end(); ++iF)
				{
					if (*iF == "owner")
					{
						result += "owner:" + tableId + ":" + tableOwner + ";";
						break;
					}
				}

				tablePreamble = false;
			}
			else if (StringStartsWith(line, "comment ") == false)
				tablePreamble = false;
		}
	}

	return result;
}

std::string Impl::GetRoutesAsJson()
{
	int n = 0;
	std::string json;

	std::string list;
	ExecResult listIPv4 = ExecEx(FsLocateExecutable("ip"), { "-4", "route", "show" });
	if (listIPv4.exit == 0)
		list += listIPv4.out + "\n";

	ExecResult listIPv6 = ExecEx(FsLocateExecutable("ip"), { "-6", "route", "show" });
	if (listIPv6.exit == 0)
		list += listIPv6.out + "\n";

	std::vector<std::string> lines = StringToVector(list, '\n');
	for (std::vector<std::string>::const_iterator i = lines.begin(); i != lines.end(); ++i)
	{
		std::string line = StringTrim(*i);

		std::map<std::string, std::string> keypairs;
		std::vector<std::string> fields = StringToVector(line, ' ', true);

		if (fields.size() > 0)
		{
			keypairs["destination"] = fields[0];
			fields.erase(fields.begin());
		}
		while (fields.size() > 1)
		{
			std::string k = fields[0];
			fields.erase(fields.begin());
			std::string v = fields[0];
			fields.erase(fields.begin());
			keypairs[StringToLower(k)] = v;
		}

		// Adapt
		if (keypairs.find("destination") != keypairs.end())
		{
			if (keypairs["destination"] == "default")
			{
				if (keypairs.find("via") != keypairs.end())
				{
					if (StringIsIPv4(keypairs["via"]))
						keypairs["destination"] = "0.0.0.0/0";
					else if (StringIsIPv6(keypairs["via"]))
						keypairs["destination"] = "::/0";
				}
			}
			else if (StringContain(keypairs["destination"], "/") == false)
			{
				// Always full CIDR notation
				if (StringIsIPv4(keypairs["destination"]))
					keypairs["destination"] = keypairs["destination"] + "/32";
				else if (StringIsIPv6(keypairs["destination"]))
					keypairs["destination"] = keypairs["destination"] + "/128";
			}
			keypairs["destination"] = StringIpRemoveInterface(keypairs["destination"]);
		}
		if (keypairs.find("via") != keypairs.end())
		{
			keypairs["gateway"] = StringIpRemoveInterface(keypairs["via"]);
			keypairs.erase("via");
		}
		if (keypairs.find("dev") != keypairs.end())
		{
			keypairs["interface"] = keypairs["dev"];
			keypairs.erase("dev");
		}

		// Build JSON
		if (n > 0)
			json += ",\n";
		json += JsonFromKeyPairs(keypairs);
		n++;
	}

	return "[" + json + "]";
}

void Impl::NetworkManagerSetInterfaceUnmanaged(const std::string& interfaceId)
{
	std::string nmcliPath = FsLocateExecutable("nmcli", false);
	if (nmcliPath == "")
		return;

	ExecEx(nmcliPath, { "device", "set", interfaceId, "managed", "no" });
}

unsigned long Impl::WireGuardLastHandshake(const std::string& interfaceId)
{
	char* device_names, * device_name;
	size_t len;
	bool found = false;
	unsigned long lastHandshake = 0;

	device_names = wg_list_device_names();
	if (!device_names)
		return 0;

	wg_for_each_device_name(device_names, device_name, len)
	{
		wg_device* device;
		wg_peer* peer;

		if (wg_get_device(&device, device_name) < 0)
		{
			continue;
		}

		if (strcmp(device_name, interfaceId.c_str()) == 0)
		{
			wg_for_each_peer(device, peer)
			{
				lastHandshake = peer->last_handshake_time.tv_sec;
				found = true;
			}
		}

		wg_free_device(device);
	}

	free(device_names);

	if (found == false)
		ThrowException("interface '" + interfaceId + "' disappear");

	return lastHandshake;
}

void Impl::WireGuardParseAllowedIPs(const char* allowed_ips, wg_peer* peer)
{
	struct wg_allowedip* latestAllowedIp = NULL;
	int err = 0;

	std::vector<std::string> ips = StringToVector(allowed_ips, ',');
	for (std::vector<std::string>::const_iterator iip = ips.begin(); iip != ips.end(); ++iip)
	{
		struct wg_allowedip* currentAllowedIp;
		char buf[INET6_ADDRSTRLEN];

		std::vector<std::string> parts = StringToVector(*iip, '/');
		if (parts.size() != 2)
			continue;

		currentAllowedIp = new wg_allowedip();

		err = inet_pton(AF_INET, parts[0].c_str(), buf);
		if (err == 1)
		{
			currentAllowedIp->family = AF_INET;
			memcpy(&currentAllowedIp->ip4, buf, sizeof(currentAllowedIp->ip4));
		}
		else
		{
			err = inet_pton(AF_INET6, parts[0].c_str(), buf);
			if (err == 1)
			{
				currentAllowedIp->family = AF_INET6;
				memcpy(&currentAllowedIp->ip6, buf, sizeof(currentAllowedIp->ip6));
			}
		}

		currentAllowedIp->cidr = StringToInt(parts[1]);

		if (err != 1) {
			delete currentAllowedIp;
			continue;
		}

		if (latestAllowedIp == NULL)
			peer->first_allowedip = currentAllowedIp;
		else
			latestAllowedIp->next_allowedip = currentAllowedIp;
		latestAllowedIp = currentAllowedIp;
	}

	peer->last_allowedip = latestAllowedIp;
}
