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
using System.Collections.Generic;
using System.Text;

namespace Eddie.Core.ConfigBuilder
{
	public class OpenVPN : IConfigBuilder
	{
		public static string AllowedCharsInDirectiveName = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_<>";
		public static string AllowedCharsInInlineTagName = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";

		public class Directive
		{
			public string Text = "";
			public string Comment = "";
		}

		public Dictionary<string, List<Directive>> Directives = new Dictionary<string, List<Directive>>();

		public bool IsMultipleDirective(string name)
		{
			// If a directive can be specified more time.
			if (
				(name == "remote") ||
				(name == "route") ||
				(name == "route-ipv6") ||
				(name == "dhcp-option") ||
				(name == "plugin") ||
				(name == "x509-track") ||
				(name == "http-proxy-option") ||
				(name == "pull-filter") ||
				(name == "ignore-unknown-option") ||
				(name == "setenv")
			  )
				return true;

			return false;
		}

		// Directives the privileged helper refuses in a config body, mirrored here so that a profile
		// carrying one connects with the directive dropped instead of failing to start. The helper
		// stays the enforcement point: this list is a convenience, never a security boundary.
		public bool IsDirectiveRefusedByElevated(string name, string body)
		{
			name = name.Trim().Trim('"', '\'').ToLowerInvariant();
			if ((name.Length >= 3) && (name.StartsWithInv("--")))
				name = name.Substring(2);
			if ((name.Length >= 2) && (name.StartsWithInv("<")) && (name.EndsWithInv(">")))
				name = name.Substring(1, name.Length - 2);

			if (name == "setenv")
			{
				string[] fields = body.Trim().Split(new char[] { ' ', '\t' }, StringSplitOptions.RemoveEmptyEntries);

				// 'setenv opt X ...' is processed by OpenVPN as directive 'X ...'
				if ((fields.Length >= 2) && (fields[0].ToLowerInvariant() == "opt"))
					return IsDirectiveRefusedByElevated(fields[1], String.Join(" ", fields, 2, fields.Length - 2));

				return (IsSetenvNameAllowedByElevated((fields.Length >= 1) ? fields[0] : "") == false);
			}

			// Code execution and indirection
			if (
				(name == "script-security") ||
				(name == "plugin") ||
				(name == "up") ||
				(name == "down") ||
				(name == "client-connect") ||
				(name == "client-disconnect") ||
				(name == "client-crresponse") ||
				(name == "learn-address") ||
				(name == "auth-user-pass-verify") ||
				(name == "tls-verify") ||
				(name == "tls-crypt-v2-verify") ||
				(name == "ipchange") ||
				(name == "iproute") ||
				(name == "route-up") ||
				(name == "route-pre-down") ||
				(name == "dns-updown") ||
				(name == "config") ||
				(name == "include")
			  )
				return true;

			// Moving the directory of the commands OpenVPN runs itself
			if (
				(name == "win-sys") ||
				(name == "chroot") ||
				(name == "cd")
			  )
				return true;

			// Writing to a file with the privileges of the helper
			if (
				(name == "log") ||
				(name == "log-append") ||
				(name == "status") ||
				(name == "status-version") ||
				(name == "writepid") ||
				(name == "tmp-dir") ||
				(name == "ifconfig-pool-persist") ||
				(name == "genkey") ||
				(name == "replay-persist") ||
				(name == "tls-export-cert") ||
				(name == "port-share")
			  )
				return true;

			// Directories read with the privileges of the helper
			if (
				(name == "capath") ||
				(name == "client-config-dir")
			  )
				return true;

			// Loading an external module inside the privileged process
			if (
				(name == "pkcs11-providers") ||
				(name == "show-pkcs11-ids") ||
				(name == "engine") ||
				(name == "providers")
			  )
				return true;

			// Devices and process control
			if (
				(name == "mktun") ||
				(name == "rmtun") ||
				(name == "allow-nonadmin") ||
				(name == "daemon") ||
				(name == "setcon") ||
				(name == "msg-channel")
			  )
				return true;

			// Server mode ('mode p2p', the default, stays allowed)
			if (
				(name == "server") ||
				(name == "server-ipv6") ||
				(name == "server-bridge") ||
				(name == "tls-server")
			  )
				return true;
			if (name == "mode")
			{
				string[] fields = body.Trim().Split(new char[] { ' ', '\t' }, StringSplitOptions.RemoveEmptyEntries);
				if ((fields.Length >= 1) && (fields[0].Trim('"', '\'').ToLowerInvariant() == "server"))
					return true;
			}

			// Management interface, a control channel on the privileged process
			if (name.StartsWithInv("management"))
				return true;

			return false;
		}

		public static bool IsSetenvNameAllowedByElevated(string name)
		{
			if (name.StartsWith("IV_", StringComparison.Ordinal))
				return true;
			if (name.StartsWith("UV_", StringComparison.Ordinal))
				return true;
			if ((name == "REMOTE_RANDOM_HOSTNAME") || (name == "PUSH_PEER_INFO") || (name == "SERVER_POLL_TIMEOUT") || (name == "FORWARD_COMPATIBLE"))
				return true;
			// Read by the OpenVPN 3 library (Hummingbird): 0 means the profile needs no client certificate.
			if (name == "CLIENT_CERT")
				return true;
			return false;
		}

		// Warnings already written by LogDirectiveRefused in this run of the application.
		private static HashSet<string> m_refusedReported = new HashSet<string>();

		// Writes the warning about a refused directive, once for each directive and origin in a run of the
		// application. For 'setenv' the variable is named, never its value.
		private static void LogDirectiveRefused(string name, string body, string origin)
		{
			string what = name;
			if (name.ToLowerInvariant() == "setenv")
			{
				string[] fields = body.Trim().Split(new char[] { ' ', '\t' }, StringSplitOptions.RemoveEmptyEntries);
				int named = ((fields.Length >= 2) && (fields[0].ToLowerInvariant() == "opt")) ? 2 : 1;
				for (int f = 0; (f < named) && (f < fields.Length); f++)
				{
					string field = fields[f].PruneCharsNotIn(AllowedCharsInDirectiveName);
					if (field.Length > 64)
						field = field.Substring(0, 64);
					what += " " + field;
				}
			}

			string message = "OpenVPN directive '" + what + "'";
			if (origin != "")
				message += " (" + origin + ")";
			message += " ignored, not allowed in the privileged process";

			lock (m_refusedReported)
			{
				if (m_refusedReported.Contains(message))
					return;
				m_refusedReported.Add(message);
			}

			Engine.Instance.Logs.LogWarning(message);
		}

		public static int DirectiveOrder(string name)
		{
			// Some directive, for example 'max-routes', must be before the other 'route' directives.
			// Some ordering it's only for readability.

			if (name == "dev")
				return 0;
			else if (name == "proto")
				return 1;
			else if (name == "remote")
				return 2;
			else if (name == "max-routes")
				return 100;
			else if (name == "ca")
				return 10000;
			else if (name == "cert")
				return 10001;
			else if (name == "key")
				return 10001;
			else if (name.StartsWith("<", StringComparison.InvariantCulture))
				return 10010;
			else
				return 1000;
		}

		public static int CompareDirectiveOrder(string d1, string d2)
		{
			int w1 = DirectiveOrder(d1);
			int w2 = DirectiveOrder(d2);
			return w1.CompareTo(w2);
		}

		public OpenVPN Clone()
		{
			// Note: only directives
			OpenVPN n = new OpenVPN();
			foreach (KeyValuePair<string, List<Directive>> kp in Directives)
			{
				foreach (Directive d in kp.Value)
				{
					n.AppendDirective(kp.Key, d.Text, d.Comment);
				}
			}
			return n;
		}

		public override string HasError()
		{
			if (ExistsDirective("remote") == false)
				return "Missing 'remote' directive";
			return "";
		}

		public override string Build()
		{
			string result = "";

			result += "# " + Utils.GenerateFileHeader() + Platform.Instance.EndOfLineSep + Platform.Instance.EndOfLineSep;

			// Obtain directive key list
			List<string> directives = new List<string>();
			foreach (KeyValuePair<string, List<Directive>> kp in Directives)
			{
				directives.Add(kp.Key);
			}

			// Sorting
			directives.Sort(CompareDirectiveOrder);

			foreach (string directiveKey in directives)
			{
				List<Directive> directivesKey = Directives[directiveKey];
				foreach (Directive value in directivesKey)
				{
					if (directiveKey.StartsWithInv("<"))
					{
						result += directiveKey + "\n" + value.Text.Trim() + "\n" + directiveKey.Replace("<", "</");
					}
					else
					{
						if (value.Text.Trim() != "")
							result += directiveKey + " " + value.Text.Trim();
						else
							result += directiveKey;
					}

					if (GetSupportCommentInConfig())
						if (value.Comment != "")
							result += " # " + value.Comment;
					result += "\n";
				}
			}

			return result;
		}

		public override void Parse(string config)
		{
			base.Parse(config);

			AppendDirectives(config, "Original");
		}

		public override void Adaptation()
		{
			base.Adaptation();

			// TOOPTIMIZE: Currently Eddie don't work well with verb>3
			AppendDirective("verb", "3", "");

			// Eddie have it's own Lock DNS (based on WFP, same as block-outside-dns)
			if (ExistsDirective("block-outside-dns"))
				RemoveDirective("block-outside-dns");

			// explicit-exit-notify works only with udp
			if (GetOneDirectiveText("proto").ToLowerInvariant().StartsWith("udp", StringComparison.InvariantCulture) == false)
				RemoveDirective("explicit-exit-notify");

			// If exists "keepalive", don't use any ping-* directives
			if (ExistsDirective("keepalive"))
			{
				RemoveDirective("ping");
				RemoveDirective("ping-exit");
				RemoveDirective("ping-restart");
			}

			// OpenVPN < 2.4 allows 100 route directives max by default.
			// Since Eddie can't know here how many routes are pulled from an OpenVPN server, it uses some tolerance. In any case manual setting is possible.
			if (Engine.Instance.GetOpenVpnTool().VersionUnder("2.4")) // max-routes is deprecated in 2.4
			{
				if (ExistsDirective("max-routes") == false) // Only if not manually specified
				{
					if (ExistsDirective("route"))
					{
						List<Directive> routes = Directives["route"];
						if ((routes != null) && (routes.Count > 50))
						{
							AppendDirective("max-routes", (routes.Count + 100).ToString(), "Automatic");
						}
					}
				}
			}

			if (Engine.Instance.GetOpenVpnTool().VersionAboveOrEqual("2.5"))
			{
				RemoveDirective("cipher");
				RemoveDirective("ncp-disable");
				if (ExistsDirective("data-ciphers") == false)
				{
					string dataCiphers = Engine.Instance.ProfileOptions.Get("openvpn.directives.data-ciphers");
					if ((Engine.Instance.ProfileOptions.GetBool("openvpn.directives.chacha20")) && (dataCiphers.IndexOfInv("chacha20-poly1305") == -1))
						dataCiphers = "CHACHA20-POLY1305:" + dataCiphers;
					AppendDirective("data-ciphers", dataCiphers, "");
				}

				if (ExistsDirective("data-ciphers-fallback") == false)
					AppendDirective("data-ciphers-fallback", Engine.Instance.ProfileOptions.Get("openvpn.directives.data-ciphers-fallback"), "");
			}

			if (Engine.Instance.GetOpenVpnTool().VersionAboveOrEqual("2.7")) // 2.26.0
			{
				RemoveDirective("persist-key");				
				RemoveDirective("secret");
				RemoveDirective("opt-verify");
				RemoveDirective("memstats");
				RemoveDirective("reneg-byte");
				RemoveDirective("reneg-packets");
			}

			if (Engine.Instance.GetOpenVpnTool().VersionAboveOrEqual("2.6")) // 'disable-dco' is unknown before OpenVPN 2.6
			{
				if (DisablesDataChannelOffload())
				{
					if (ExistsDirective("disable-dco") == false)
						AppendDirective("disable-dco", "", "OS");
				}
			}

			// Platform specific
			Platform.Instance.AdaptConfigOpenVpn(this);
		}

		public void AppendDirective(string name, string body, string comment)
		{
			AppendDirective(name, body, comment, false);
		}

		public void AppendDirective(string name, string body, string comment, bool force)
		{
			name = name.Trim().PruneCharsNotIn(AllowedCharsInDirectiveName);

			// Eddie-special: If start with -, remove.
			if (name.StartsWithInv("-"))
			{
				if (Directives.ContainsKey(name.Substring(1)))
					Directives.Remove(name.Substring(1));
			}
			else
			{
				// Checked before the directive list is touched, so a dropped directive leaves no
				// empty entry behind and ExistsDirective() keeps answering on what is really built.
				if (force == false)
					if (IsDirectiveRefusedByElevated(name, body))
					{
						LogDirectiveRefused(name, body, comment);
						return;
					}

				if (IsMultipleDirective(name))
				{
					if (Directives.ContainsKey(name) == false)
						Directives[name] = new List<Directive>();
				}
				else
				{
					Directives[name] = new List<Directive>();
				}

				if ((name.StartsWithInv("<")) && (name.ToLowerInvariant() != "<connection>"))
					body = RemoveInlineTextRefusedByElevated(name, body);

				Directive d = new Directive();
				d.Text = body.Trim();
				d.Comment = comment.Trim();
				Directives[name].Add(d);
			}
		}

		// An inline block without the text lines, outside its PEM sections, that read as a directive the elevated
		// helper refuses. The helper checks every line of a configuration as a directive, also inside the inline
		// blocks: the text form of a certificate or the attributes of a key exported from a PKCS#12 file have lines
		// such as "Key Attributes: <No Attributes>", directive 'key' with a file. OpenVPN ignores the text outside
		// the sections. A block without sections (credentials, fingerprints, base64) is returned as it is.
		public string RemoveInlineTextRefusedByElevated(string name, string body)
		{
			string[] lines = body.Split('\n');

			bool hasSection = false;
			foreach (string line in lines)
			{
				if (line.Trim().StartsWith("-----BEGIN ", StringComparison.Ordinal))
					hasSection = true;
			}
			if (hasSection == false)
				return body;

			List<string> result = new List<string>();
			bool inSection = false;
			int removed = 0;
			foreach (string line in lines)
			{
				string lineTrim = line.Trim();
				if (lineTrim.StartsWith("-----BEGIN ", StringComparison.Ordinal))
					inSection = true;

				bool remove = false;
				if (inSection == false)
				{
					List<LineToken> tokens = ParseLine(line);
					if (tokens.Count > 0)
						remove = ((GetFileToken(tokens) != -1) || (IsDirectiveRefusedByElevated(tokens[0].Value, line.Substring(tokens[0].End))));
				}

				if (remove)
					removed++;
				else
					result.Add(line);

				if (lineTrim.StartsWith("-----END ", StringComparison.Ordinal))
					inSection = false;
			}

			if (removed > 0)
				Engine.Instance.Logs.LogVerbose("OpenVPN block " + name + ": " + removed.ToString() + " text line(s) outside its PEM sections removed, not allowed in the privileged process");

			return String.Join("\n", result.ToArray());
		}

		public bool ExistsDirective(string name)
		{
			return Directives.ContainsKey(name);
		}

		// Mirrors OpenVPN dco_check_startup_option() / dco_check_option() checks that can be
		// evaluated from the startup config before the tunnel is opened.
		public bool DisablesDataChannelOffload()
		{
			if (ExistsDirective("disable-dco"))
				return true;

			if (ExistsDirective("socks-proxy"))
				return true;

			if (ExistsDirective("http-proxy"))
				return true;

			if (ExistsDirective("fragment"))
				return true;

			if (ExistsDirective("comp-lzo"))
				return true;

			if (ExistsDirective("compress"))
				return true;

			if (ExistsDirective("allow-compression"))
			{
				string allowCompression = GetOneDirectiveText("allow-compression").Trim().ToLowerInvariant();
				if (allowCompression != "no")
					return true;
			}

			if (ExistsDirective("dev"))
			{
				string dev = GetOneDirectiveText("dev").Trim().ToLowerInvariant();
				if ((dev == "tap") || (dev.StartsWithInv("tap ")))
					return true;
			}

			if (ExistsDirective("dev-type"))
			{
				string devType = GetOneDirectiveText("dev-type").Trim().ToLowerInvariant();
				if (devType == "tap")
					return true;
			}

			string dcoCiphers = Platform.Instance.GetDataChannelOffloadSupportedCiphers();

			if (ExistsDirective("data-ciphers"))
			{
				foreach (string cipher in GetOneDirectiveText("data-ciphers").Split(':'))
					if (IsCipherSupportedByDco(cipher, dcoCiphers) == false)
						return true;
			}

			if (ExistsDirective("data-ciphers-fallback"))
			{
				if (IsCipherSupportedByDco(GetOneDirectiveText("data-ciphers-fallback"), dcoCiphers) == false)
					return true;
			}

			return false;
		}

		private static bool IsCipherSupportedByDco(string cipher, string supported)
		{
			cipher = cipher.Trim();
			if (cipher == "")
				return true;

			foreach (string item in supported.Split(':'))
				if (String.Equals(item.Trim(), cipher, StringComparison.OrdinalIgnoreCase))
					return true;

			return false;
		}

		public void RemoveDirective(string name)
		{
			if (Directives.ContainsKey(name))
				Directives.Remove(name);
		}

		public void RemoveDirectiveValueStart(string name, string value)
		{
			if (Directives.ContainsKey(name) == false)
				return;
			List<Directive> directivesToCheck = new List<Directive>(Directives[name]);
			foreach (Directive d in directivesToCheck)
			{
				if (d.Text.ToLowerInvariant().StartsWithInv(value.ToLowerInvariant()))
					Directives[name].Remove(d);
			}
		}

		public List<Directive> GetDirectiveList(string name)
		{
			if (Directives.ContainsKey(name) == false)
				return null;
			else
				return Directives[name];
		}

		public Directive GetOneDirective(string name)
		{
			if (Directives.ContainsKey(name) == false)
				return null;
			if (Directives[name].Count == 0)
				return null;
			return Directives[name][0];
		}

		public string GetOneDirectiveText(string name)
		{
			if (Directives.ContainsKey(name) == false)
				return "";
			if (Directives[name].Count == 0)
				return "";
			return Directives[name][0].Text;
		}

		public void AppendDirectives(string directives, string comment)
		{
			string text = directives;

			// Cleaning			
			text = "\n" + directives.Replace("\r", "\n") + "\n";

			for (; ; )
			{
				string originalText = text;

				text = text.Replace("\n\n", "\n");
				text = text.Replace("  ", " ");
				text = text.Replace("\t", " ");
				text = text.Replace("\u2028", "\n"); // macOS Hack  // TOCLEAN

				int posComment1 = text.IndexOf("#", StringComparison.InvariantCulture);
				if (posComment1 != -1)
				{
					int posEndOfLine = text.IndexOf("\n", posComment1, StringComparison.InvariantCulture);
					text = text.Substring(0, posComment1) + text.Substring(posEndOfLine);
				}

				if (text == originalText)
					break;
			}

			for (; ; )
			{
				text = text.Trim();

				if (text == "")
					break;

				string directiveName;
				string directiveBody;

				if (text.Substring(0, 1) == "<")
				{
					int posEndStartTag = text.IndexOf('>');
					if (posEndStartTag == -1)
						throw new Exception("Syntax error"); // TOTRANSLATE

					directiveName = text.Substring(0, posEndStartTag + 1);

					// A tag name with other characters would be renamed by AppendDirective (e.g. "<c/a>" becomes "<ca>")
					// while its block ends at the original closing tag.
					string tagName = directiveName.Substring(1, directiveName.Length - 2);
					if ((tagName == "") || (tagName.PruneCharsNotIn(AllowedCharsInInlineTagName) != tagName))
						throw new Exception("Syntax error"); // TOTRANSLATE

					string endTag = directiveName.Replace("<", "</");
					int posEndTag = text.IndexOf(endTag, StringComparison.InvariantCulture);
					if (posEndTag == -1)
						throw new Exception("Syntax error"); // TOTRANSLATE
					directiveBody = text.Substring(posEndStartTag + 1, posEndTag - posEndStartTag - 1);
					text = text.Substring(posEndTag + endTag.Length);
				}
				else
				{
					int posEndLine = text.IndexOf("\n", StringComparison.InvariantCulture);

					// v2
					string textL = "";
					if (posEndLine == -1)
					{
						textL = text;
						text = "";
					}
					else
					{
						textL = text.Substring(0, posEndLine);
						text = text.Substring(posEndLine + 1);
					}

					if (textL.StartsWith(";", StringComparison.InvariantCulture))
						continue;

					// Presume there isn't any directive name with two or more words.
					int posSpace = textL.IndexOf(" ", StringComparison.InvariantCulture);
					if (posSpace == -1)
					{
						directiveName = textL;
						directiveBody = "";
					}
					else
					{
						directiveName = textL.Substring(0, posSpace);
						directiveBody = textL.Substring(posSpace + 1);
					}
					/*
					int posSpace = text.IndexOf(" ");
					int posEndLine = text.IndexOf("\n");
					if (posSpace == -1)
					{
						directiveName = text;
						directiveBody = "";
						text = "";
					}
					else if( (posEndLine != -1) && (posEndLine < posSpace) )
					{
						directiveName = text.Substring(0, posEndLine);
						directiveBody = "";
						text = text.Substring(posEndLine);
					}
					else
					{
						directiveName = text.Substring(0, posSpace);
						
						if (posEndLine == -1)
						{
							directiveBody = text.Substring(posSpace +1);
							text = "";
						}
						else
						{
							directiveBody = text.Substring(posSpace + 1, posEndLine - posSpace - 1);
							text = text.Substring(posEndLine);
						}
					}
					*/
				}

				AppendDirective(directiveName.Trim(), directiveBody.Trim(), comment);
			}
		}

		public IpAddresses ExtractVpnIPs()
		{
			IpAddresses result = new IpAddresses();
			if (ExistsDirective("ifconfig"))
			{
				string ip = GetOneDirectiveText("ifconfig");
				result.Add(ip);
			}

			if (ExistsDirective("ifconfig-ipv6"))
			{
				string[] fields = GetOneDirectiveText("ifconfig-ipv6").Split(' ');
				if (fields.Length == 2)
					result.Add(fields[0]);
			}

			return result;
		}

		public IpAddresses ExtractDns()
		{
			IpAddresses result = new IpAddresses();
			List<Directive> directives = GetDirectiveList("dhcp-option");
			if (directives != null)
			{
				foreach (Directive d in directives)
				{
					string[] fields = d.Text.Split(' ');
					if (fields.Length != 2)
						continue;
					if (fields[0] == "DNS")
						result.Add(fields[1]);
					if (fields[0] == "DNS6")
						result.Add(fields[1]);
				}
			}

			return result;
		}

		public IpAddresses ExtractGateway()
		{
			IpAddresses result = new IpAddresses();
			if (ExistsDirective("route-gateway"))
			{
				string ip = GetOneDirectiveText("route-gateway");
				result.Add(ip);
			}

			if (ExistsDirective("ifconfig-ipv6"))
			{
				string[] fields = GetOneDirectiveText("ifconfig-ipv6").Split(' ');
				if (fields.Length == 2)
					result.Add(fields[1]);
			}

			return result;
		}

		// Normalize path if relative
		public void NormalizeRelativePath(string path)
		{
			// NB: Assume that path it's the first field of directive body.
			NormalizeRelativePathDirective("askpass", path);
			NormalizeRelativePathDirective("auth-gen-token-secret", path);
			NormalizeRelativePathDirective("auth-user-pass", path);
			NormalizeRelativePathDirective("ca", path);
			NormalizeRelativePathDirective("cert", path);
			NormalizeRelativePathDirective("crl-verify", path);
			NormalizeRelativePathDirective("dh", path);
			NormalizeRelativePathDirective("extra-certs", path);
			NormalizeRelativePathDirective("http-proxy-user-pass", path);
			NormalizeRelativePathDirective("key", path);
			NormalizeRelativePathDirective("pkcs12", path);
			NormalizeRelativePathDirective("secret", path);
			NormalizeRelativePathDirective("tls-auth", path);
			NormalizeRelativePathDirective("tls-crypt", path);
			NormalizeRelativePathDirective("tls-crypt-v2", path);
		}

		public void NormalizeRelativePathDirective(string name, string basePath)
		{
			List<Directive> list = GetDirectiveList(name);
			if (list != null)
			{
				foreach (Directive d in list)
				{
					string body = d.Text.Trim();
					if (body == "")
						continue;
					List<string> fields = body.StringToList(" ");
					if (fields.Count < 1)
						continue;
					string path = fields[0];
					fields.RemoveAt(0);
					if ((path.StartsWith("\"", StringComparison.InvariantCulture)) && (path.EndsWith("\"", StringComparison.InvariantCulture)))
						path = path.Substring(1, path.Length - 2);
					path = Platform.Instance.FileGetAbsolutePath(path, basePath);
					d.Text = EncodePath(path) + " " + String.Join(" ", fields.ToArray());
					d.Text = d.Text.Trim();
				}
			}
		}

		// Utils
		public string EncodePath(string path)
		{
			path = path.Replace("\\", "\\\\"); // Escaping for Windows
			return "\"" + path + "\"";
		}

		// A token of a config line: its value, and its position in the line (quotes included, End excluded).
		public class LineToken
		{
			public string Value = "";
			public int Start = 0;
			public int End = 0;
		}

		// Reads a config line as the elevated helper does (IBase::ParseOpenVpnConfigLine, which follows OpenVPN
		// parse_line()): double quotes, single quotes, backslash escapes, comments. No token for a line without
		// a directive. A byte order mark at the start of the line is skipped, as the helper does.
		public static List<LineToken> ParseLine(string line)
		{
			const int stateInitial = 0;
			const int stateUnquoted = 1;
			const int stateQuoted = 2;
			const int stateSingleQuoted = 3;

			List<LineToken> tokens = new List<LineToken>();
			StringBuilder token = new StringBuilder();
			int tokenStart = 0;
			int state = stateInitial;
			bool backslash = false;

			for (int i = (line.StartsWith("\uFEFF", StringComparison.Ordinal) ? 1 : 0); i <= line.Length; i++)
			{
				char c = (i < line.Length) ? line[i] : '\0';
				bool isSpace = ((c == '\0') || (c == ' ') || ((c >= '\t') && (c <= '\r')));
				bool output = false;
				bool done = false;

				if ((backslash == false) && (c == '\\') && (state != stateSingleQuoted))
				{
					backslash = true;
					continue;
				}

				if (state == stateInitial)
				{
					if (isSpace == false)
					{
						if ((c == ';') || (c == '#'))
							break;

						tokenStart = backslash ? (i - 1) : i;

						if ((backslash == false) && (c == '"'))
							state = stateQuoted;
						else if ((backslash == false) && (c == '\''))
							state = stateSingleQuoted;
						else
						{
							output = true;
							state = stateUnquoted;
						}
					}
				}
				else if (state == stateUnquoted)
				{
					if ((backslash == false) && (isSpace))
						done = true;
					else
						output = true;
				}
				else if (state == stateQuoted)
				{
					if ((backslash == false) && (c == '"'))
						done = true;
					else
						output = true;
				}
				else
				{
					if (c == '\'')
						done = true;
					else
						output = true;
				}

				backslash = false;

				if (done)
				{
					LineToken t = new LineToken();
					t.Value = token.ToString();
					t.Start = tokenStart;
					t.End = (state == stateUnquoted) ? i : (i + 1);
					tokens.Add(t);
					token.Length = 0;
					state = stateInitial;
				}

				if ((output) && (c != '\0'))
					token.Append(c);
			}

			if (state != stateInitial)
			{
				LineToken t = new LineToken();
				t.Value = token.ToString();
				t.Start = tokenStart;
				t.End = line.Length;
				tokens.Add(t);
			}

			return tokens;
		}

		// The line with a token replaced by a path.
		public string ReplaceLineTokenWithPath(string line, LineToken token, string path)
		{
			return line.Substring(0, token.Start) + EncodePath(path) + line.Substring(token.End);
		}

		// Index, among the tokens of a config line, of the argument that names a file OpenVPN reads (certificates,
		// keys, CRL, user and password of the VPN or of a proxy, key passphrase); -1 when the line has none.
		// Same rule as the elevated helper (IBase::CheckValidOpenVpnConfigContent), which accepts there only a
		// file it wrote itself.
		public static int GetFileToken(List<LineToken> tokens)
		{
			if (tokens.Count == 0)
				return -1;

			// 'setenv opt X ...' makes OpenVPN process 'X ...' as a directive of its own.
			int first = 0;
			string directive = NormalizeLineDirectiveName(tokens[0].Value);
			while ((directive == "setenv") && (tokens.Count > first + 2) && (ToLowerAscii(tokens[first + 1].Value) == "opt"))
			{
				first += 2;
				directive = NormalizeLineDirectiveName(tokens[first].Value);
			}

			int fileToken = -1;
			if ((directive == "auth-user-pass") || (directive == "http-proxy-user-pass") || (directive == "askpass") ||
				(directive == "ca") || (directive == "cert") || (directive == "key") || (directive == "extra-certs") ||
				(directive == "dh") || (directive == "pkcs12") || (directive == "crl-verify") ||
				(directive == "tls-auth") || (directive == "tls-crypt") || (directive == "tls-crypt-v2") ||
				(directive == "secret") || (directive == "auth-gen-token-secret"))
				fileToken = first + 1;
			else if ((directive == "http-proxy") || (directive == "socks-proxy"))
				fileToken = first + 3;

			if ((fileToken == -1) || (tokens.Count <= fileToken))
				return -1;

			// The two keywords of 'http-proxy' that are not a file.
			if ((directive == "http-proxy") && ((tokens[fileToken].Value == "auto") || (tokens[fileToken].Value == "auto-nct")))
				return -1;

			return fileToken;
		}

		// Same as IBase::NormalizeOpenVpnDirectiveName of the elevated helper.
		private static string NormalizeLineDirectiveName(string token)
		{
			string name = token;

			if ((name.Length >= 3) && (name.StartsWith("--", StringComparison.Ordinal)))
				name = name.Substring(2);

			if ((name.Length >= 2) && (name[0] == '<') && (name[name.Length - 1] == '>'))
				name = name.Substring(1, name.Length - 2);

			return ToLowerAscii(name);
		}

		private static string ToLowerAscii(string value)
		{
			StringBuilder result = new StringBuilder(value.Length);
			foreach (char c in value)
				result.Append(((c >= 'A') && (c <= 'Z')) ? (char)(c + 32) : c);
			return result.ToString();
		}

		// Virtual
		public virtual bool GetSupportCommentInConfig()
		{
			return true;
		}
	}
}
