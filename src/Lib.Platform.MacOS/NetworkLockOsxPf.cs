// <eddie_source_header>
// This file is part of Eddie/AirVPN software.
// Copyright (C)2014-2026 AirVPN (support@airvpn.org) / https://airvpn.org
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

using System;
using System.Xml;
using Eddie.Core;

namespace Eddie.Platform.MacOS
{
	public class NetworkLockOsxPf : NetworkLockPlugin
	{
		private bool m_prevActive = false;
		private bool m_connected = false;

		public override string GetCode()
		{
			return "osx_pf";
		}

		public override string GetName()
		{
			return "macOS - PF";
		}

		public override bool GetSupport()
		{
			if (Platform.Instance.LocateExecutable("pfctl") == "")
				return false;
			if (Platform.Instance.FileExists("/etc/pf.conf") == false)
				return false;

			return true;
		}

		public override void Init()
		{
			base.Init();
		}

		public override void Activation()
		{
			base.Activation();

			try
			{
				string result = Engine.Instance.Elevated.DoCommandSync("netlock-pf-activate");
				if (result == "activated")
					m_prevActive = false;
				else if (result == "active")
					m_prevActive = true;
				else
					throw new Exception("Unexpected PF Firewall activation");

				OnUpdateIps();
			}
			catch (Exception ex)
			{
				Deactivation();
				throw new Exception(ex.Message);
			}

		}

		public override void Deactivation()
		{
			base.Deactivation();

			m_connected = false;

			string result = Engine.Instance.Elevated.DoCommandSync("netlock-pf-deactivate", "prev", (m_prevActive ? "enabled" : "disabled"));
			if (result != "")
				throw new Exception("Unexpected result: " + result);
		}

		public override void OnUpdateIps()
		{
			base.OnUpdateIps();

			string pfConfig = BuildPfConfig();

			// Engine.Instance.Logs.Log(LogType.Verbose, "macOS - PF rules updated, reloading");
			string result = Engine.Instance.Elevated.DoCommandSync("netlock-pf-update", "config", pfConfig);
			if (result != "")
				throw new Exception("Unexpected result: " + result);
		}

		public override void OnVpnEstablished()
		{
			base.OnVpnEstablished();

			m_connected = true;
			OnUpdateIps();
		}

		public override void OnVpnDisconnected()
		{
			base.OnVpnDisconnected();

			m_connected = false;
			OnUpdateIps();
		}

		public override void OnRecoveryLoad(XmlElement root)
		{
			base.OnRecoveryLoad(root);

			m_prevActive = (root.GetAttribute("prev_active") == "1");
		}

		public override void OnRecoverySave(XmlElement root)
		{
			base.OnRecoverySave(root);

			root.SetAttribute("prev_active", m_prevActive ? "1" : "0");
		}

		public string BuildPfConfig()
		{
			// Remember: Rules must be in order: options, normalization, queueing, translation, filtering

			string pf = "";
			pf += "# " + Utils.GenerateFileHeader() + Platform.Instance.EndOfLineSep;

			pf += "# Block policy, RST for quickly notice\n";
			pf += "set block-policy return\n"; // 2.9 

			pf += "# Skip interfaces: lo0 and utun (only when connected)\n"; // 2.9
			if ((m_connected) && (Engine.Instance.Connection != null) && (Engine.Instance.Connection.Interface != null))
			{
				pf += "set skip on { lo0 " + Engine.Instance.Connection.Interface.Id + " }\n";
			}
			else
			{
				pf += "set skip on { lo0 }\n";
			}

			pf += "# Scrub\n";
			pf += "scrub in all\n"; // 2.9

			pf += "# General rule\n";
			if (Engine.Instance.ProfileOptions.Get("netlock.incoming") == "allow")
				pf += "pass in all\n";
			else
				pf += "block in all\n";
			if (Engine.Instance.ProfileOptions.Get("netlock.outgoing") == "allow")
				pf += "pass out all\n";
			else
				pf += "block out all\n";

			if (Engine.Instance.ProfileOptions.GetBool("netlock.allow_dhcp") == true)
			{
				pf += "pass in quick inet from 255.255.255.255\n";
				pf += "pass in quick inet6 from ff02::1:2\n";
				pf += "pass in quick inet6 from ff05::1:3\n";

				pf += "pass out quick inet to 255.255.255.255\n";
				pf += "pass out quick inet6 to ff02::1:2\n";
				pf += "pass out quick inet6 to ff05::1:3\n";
			}

			if (Engine.Instance.ProfileOptions.GetBool("netlock.allow_ipv4ipv6translation") == true) // 2.24.3
			{
				pf += "pass in quick inet6 from 64:ff9b::/96 to 64:ff9b::/96\n"; // RFC 6052
				pf += "pass out quick inet6 from 64:ff9b::/96 to 64:ff9b::/96\n"; // RFC 6052
				pf += "pass in quick inet6 from 64:ff9b:1::/48 to 64:ff9b:1::/48\n"; // RFC 8215
				pf += "pass out quick inet6 from 64:ff9b:1::/48 to 64:ff9b:1::/48\n"; // RFC 8215
			}

			if (Engine.Instance.ProfileOptions.GetBool("netlock.allow_private"))
			{
				pf += "# IPv4 - Private networks\n";
				pf += "pass out quick inet from 192.168.0.0/16 to 192.168.0.0/16\n";
				pf += "pass in quick inet from 192.168.0.0/16 to 192.168.0.0/16\n";
				pf += "pass out quick inet from 172.16.0.0/12 to 172.16.0.0/12\n";
				pf += "pass in quick inet from 172.16.0.0/12 to 172.16.0.0/12\n";
				pf += "pass out quick inet from 10.0.0.0/8 to 10.0.0.0/8\n";
				pf += "pass in quick inet from 10.0.0.0/8 to 10.0.0.0/8\n";

				pf += "# IPv4 - Multicast\n";
				pf += "pass out quick inet from 192.168.0.0/16 to 224.0.0.0/24\n";
				pf += "pass out quick inet from 172.16.0.0/12 to 224.0.0.0/24\n";
				pf += "pass out quick inet from 10.0.0.0/8 to 224.0.0.0/24\n";

				pf += "# IPv4 - Simple Service Discovery Protocol address\n";
				pf += "pass out quick inet from 192.168.0.0/16 to 239.255.255.250/32\n";
				pf += "pass out quick inet from 172.16.0.0/12 to 239.255.255.250/32\n";
				pf += "pass out quick inet from 10.0.0.0/8 to 239.255.255.250/32\n";

				pf += "# IPv4 - Service Location Protocol version 2 address\n";
				pf += "pass out quick inet from 192.168.0.0/16 to 239.255.255.253/32\n";
				pf += "pass out quick inet from 172.16.0.0/12 to 239.255.255.253/32\n";
				pf += "pass out quick inet from 10.0.0.0/8 to 239.255.255.253/32\n";

				pf += "# IPv4 - Multicast and broadcast from private networks (service discovery announcements and responses, e.g. mDNS, SSDP)\n";
				pf += "pass in quick inet from 192.168.0.0/16 to 224.0.0.0/4\n";
				pf += "pass in quick inet from 172.16.0.0/12 to 224.0.0.0/4\n";
				pf += "pass in quick inet from 10.0.0.0/8 to 224.0.0.0/4\n";
				pf += "pass in quick inet from 192.168.0.0/16 to 255.255.255.255/32\n";
				pf += "pass in quick inet from 172.16.0.0/12 to 255.255.255.255/32\n";
				pf += "pass in quick inet from 10.0.0.0/8 to 255.255.255.255/32\n";

				pf += "# IPv6 - Allow Link-Local addresses\n";
				pf += "pass out quick inet6 from fe80::/10 to fe80::/10\n";
				pf += "pass in quick inet6 from fe80::/10 to fe80::/10\n";

				pf += "# IPv6 - Allow multicast from Link-Local addresses\n";
				pf += "pass out quick inet6 from fe80::/10 to ff00::/8\n";
				pf += "pass in quick inet6 from fe80::/10 to ff00::/8\n";

				pf += "# IPv6 - Allow ULA addresses\n"; // 2.24.3
				pf += "pass out quick inet6 from fc00::/7 to fc00::/7\n";
				pf += "pass in quick inet6 from fc00::/7 to fc00::/7\n";
			}

			if (Engine.Instance.ProfileOptions.GetBool("netlock.allow_ping"))
			{
				pf += "# Allow ICMP\n";
				//pf += "pass quick proto icmp\n"; // 2.9-2.24.6
				pf += "pass quick inet proto icmp icmp-type echoreq\n";
				pf += "pass quick inet proto icmp icmp-type echorep\n";

				// Old macOS throw "unknown protocol icmp6". We don't known from when, so use icmp6 if High Sierra and above.
				if (Platform.Instance.GetVersion().VersionAboveOrEqual("10.13"))
				{
					//pf += "pass quick proto icmp6 all\n"; // 2.14.0-2.24.6
					pf += "pass quick inet6 proto icmp6 icmp6-type echoreq\n";
					pf += "pass quick inet6 proto icmp6 icmp6-type echorep\n";
				}
			}

			if (Engine.Instance.ProfileOptions.GetBool("netlock.allow_ndp"))
			{
				// Old macOS throw "unknown protocol icmp6". We don't known from when, so use icmp6 if High Sierra and above.
				// Some old version don't recognize some icmp6-type names, so we use code (for example 137 and not 'redirect')
				if (Platform.Instance.GetVersion().VersionAboveOrEqual("10.13"))
				{
					pf += "# Allow NDP\n";
					pf += "pass quick inet6 proto icmp6 from fe80::/10 icmp6-type 134\n"; // 134: routeradv
					pf += "pass quick inet6 proto icmp6 from fe80::/10 icmp6-type 135\n"; // 135: neighbrsol
					pf += "pass quick inet6 proto icmp6 from fe80::/10 icmp6-type 137\n"; // 137: redirect
					pf += "pass quick inet6 proto icmp6 icmp6-type 136\n"; // 136: neighbradv

					pf += "pass quick inet6 proto icmp6 from any to ff02::2 icmp6-type 133\n"; // 133: routersol
					pf += "pass quick inet6 proto icmp6 from any to ff02::1:ff00:0/104 icmp6-type 135\n"; // 135: neighbrsol
					pf += "pass quick inet6 proto icmp6 from any to fe80::/10 icmp6-type 136\n"; // 136: neighbradv
				}
			}

			IpAddresses ipsAllowlistIncoming = GetIpsAllowlistIncoming();
			pf += "# Specific ranges - incoming\n";
			foreach (IpAddress ip in ipsAllowlistIncoming.IPs)
			{
				if (ip.IsV4)
					pf += "pass in quick inet from " + ip.ToCIDR() + " to any\n";
				else if (ip.IsV6)
					pf += "pass in quick inet6 from " + ip.ToCIDR() + " to any\n";
			}

			IpAddresses ipsAllowlistOutgoing = GetIpsAllowlistOutgoing(true);
			pf += "# Specific ranges - outgoing\n";
			foreach (IpAddress ip in ipsAllowlistOutgoing.IPs)
			{
				if (ip.IsV4)
					pf += "pass out quick inet from any to " + ip.ToCIDR() + "\n";
				else if (ip.IsV6)
					pf += "pass out quick inet6 from any to " + ip.ToCIDR() + "\n";
			}

			return pf;
		}
	}
}
