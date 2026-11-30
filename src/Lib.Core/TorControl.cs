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
using System.IO;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;

namespace Eddie.Core
{
	public static class TorControl
	{
		public static IpAddresses m_lastGuardIps;
		public static Int64 m_lastGuardTime;

		// Tor control specification: every authentication cookie is 32 bytes long.
		private const int CookieSize = 32;
		private const int ReplyTimeoutMs = 10000;
		private static readonly byte[] SafeCookieServerKey = Encoding.ASCII.GetBytes("Tor safe cookie authentication server-to-controller hash");
		private static readonly byte[] SafeCookieClientKey = Encoding.ASCII.GetBytes("Tor safe cookie authentication controller-to-server hash");

		// Tor executable for the Windows Network Lock allow rule: proxy.tor.path when it exists, otherwise the executable
		// of the process that a Tor on this machine reports (GETINFO process/pid). Empty when unknown.
		public static string GetTorExecutablePath()
		{
			string optionPath = Engine.Instance.ProfileOptions.Get("proxy.tor.path");
			if ((optionPath != "") && (File.Exists(optionPath)))
				return optionPath;

			string controlHost = Engine.Instance.ProfileOptions.Get("proxy.host").ToLowerInvariant().Trim();
			if ((controlHost != "127.0.0.1") && (controlHost != "localhost"))
				return "";

			try
			{
				using (TcpClient s = new TcpClient())
				{
					Connect(s);

					Write(s, "GETINFO process/pid\r\n");
					string reply = Read(s);
					int pid;
					if (int.TryParse(reply.RegExMatchOne("process/pid=(\\d+)"), out pid) == false)
						throw new Exception(reply);

					using (System.Diagnostics.Process process = System.Diagnostics.Process.GetProcessById(pid))
					{
						return process.MainModule.FileName;
					}
				}
			}
			catch (Exception ex)
			{
				Engine.Instance.Logs.Log(LogType.Warning, LanguageManager.GetText(LanguageItems.TorControlNoPath, ex.Message));
			}

			return "";
		}

		public static void Connect(TcpClient client)
		{
			string controlHost = Engine.Instance.ProfileOptions.Get("proxy.host").ToLowerInvariant().Trim();
			int controlPort = Engine.Instance.ProfileOptions.GetInt("proxy.tor.control.port");
			string controlPassword = Engine.Instance.ProfileOptions.Get("proxy.tor.control.password");

			Connect(client, controlHost, controlPort, controlPassword);
		}

		public static void Connect(TcpClient client, string host, int controlPort, string controlPassword)
		{
			if (client == null)
				throw new Exception("Internal error (client is null)");

			bool controlAuthenticate = Engine.Instance.ProfileOptions.GetBool("proxy.tor.control.auth");

			client.Connect(host, controlPort);
			client.ReceiveTimeout = ReplyTimeoutMs;
			client.SendTimeout = ReplyTimeoutMs;

			if (controlAuthenticate)
				Authenticate(client, controlPassword);

			Flush(client);
		}

		// Methods offered by Tor (PROTOCOLINFO): the control password when one is set, otherwise SAFECOOKIE with the cookie
		// file named by Tor, read as the current user, otherwise NULL. Nothing derived from the cookie is sent before Tor
		// proves that it knows the cookie (SERVERHASH), so a listener that is not Tor learns nothing. The plain COOKIE
		// method, which sends the file content itself, is never used.
		private static void Authenticate(TcpClient client, string controlPassword)
		{
			Write(client, "PROTOCOLINFO 1\r\n");
			string info = Read(client);
			if (info.EndsWithInv("250 OK") == false)
				throw new Exception(info);

			string methodsList = info.RegExMatchOne("METHODS=([A-Za-z0-9_,]+)");
			List<string> methods = new List<string>(methodsList.ToUpperInvariant().Split(','));

			if (controlPassword != "")
			{
				if (methods.Contains("HASHEDPASSWORD") == false)
					throw new Exception(LanguageManager.GetText(LanguageItems.TorControlPasswordNotAccepted, methodsList));

				Engine.Instance.Logs.Log(LogType.Verbose, LanguageManager.GetText(LanguageItems.TorControlAuth, "Password"));

				Write(client, "AUTHENTICATE " + ExtensionsString.BytesToHex(Encoding.ASCII.GetBytes(controlPassword)) + "\r\n");
			}
			else if (methods.Contains("SAFECOOKIE"))
			{
				string cookiePath = GetQuotedValue(info, "COOKIEFILE");
				byte[] cookie = ReadCookie(cookiePath);

				Engine.Instance.Logs.Log(LogType.Verbose, LanguageManager.GetText(LanguageItems.TorControlAuth, "SafeCookie, from " + cookiePath));

				byte[] clientNonce = new byte[32];
				using (RandomNumberGenerator rng = RandomNumberGenerator.Create())
				{
					rng.GetBytes(clientNonce);
				}

				Write(client, "AUTHCHALLENGE SAFECOOKIE " + ExtensionsString.BytesToHex(clientNonce) + "\r\n");
				string challenge = Read(client);
				byte[] serverHash = ExtensionsString.HexToBytes(challenge.RegExMatchOne("SERVERHASH=([0-9A-Fa-f]{64})"));
				byte[] serverNonce = ExtensionsString.HexToBytes(challenge.RegExMatchOne("SERVERNONCE=([0-9A-Fa-f]{64})"));
				if ((serverHash == null) || (serverHash.Length != 32) || (serverNonce == null) || (serverNonce.Length != 32))
					throw new Exception(challenge);

				byte[] message = new byte[cookie.Length + clientNonce.Length + serverNonce.Length];
				Buffer.BlockCopy(cookie, 0, message, 0, cookie.Length);
				Buffer.BlockCopy(clientNonce, 0, message, cookie.Length, clientNonce.Length);
				Buffer.BlockCopy(serverNonce, 0, message, cookie.Length + clientNonce.Length, serverNonce.Length);

				if (FixedTimeEquals(HmacSha256(SafeCookieServerKey, message), serverHash) == false)
					throw new Exception(LanguageManager.GetText(LanguageItems.TorControlServerHashMismatch));

				Write(client, "AUTHENTICATE " + ExtensionsString.BytesToHex(HmacSha256(SafeCookieClientKey, message)) + "\r\n");
			}
			else if (methods.Contains("NULL"))
			{
				Engine.Instance.Logs.Log(LogType.Verbose, LanguageManager.GetText(LanguageItems.TorControlAuth, "None"));

				Write(client, "AUTHENTICATE\r\n");
			}
			else
			{
				throw new Exception(LanguageManager.GetText(LanguageItems.TorControlAuthUnsupported, methodsList));
			}

			string result = Read(client);
			if (result != "250 OK")
				throw new Exception(result);
		}

		// The cookie must be a 32-byte regular file readable by the current user; the size is checked before opening,
		// so a FIFO or a device named by the control port is never opened.
		private static byte[] ReadCookie(string path)
		{
			try
			{
				if (path == "")
					throw new Exception("not reported by Tor");

				FileInfo info = new FileInfo(path);
				if ((info.Exists == false) || (info.Length != CookieSize))
					throw new Exception("not a " + CookieSize.ToString() + " bytes file");

				byte[] cookie = new byte[CookieSize];
				using (FileStream stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
				{
					if (stream.Length != CookieSize)
						throw new Exception("not a " + CookieSize.ToString() + " bytes file");

					int total = 0;
					while (total < CookieSize)
					{
						int n = stream.Read(cookie, total, CookieSize - total);
						if (n <= 0)
							throw new Exception("not a " + CookieSize.ToString() + " bytes file");
						total += n;
					}
				}
				return cookie;
			}
			catch (Exception ex)
			{
				throw new Exception(LanguageManager.GetText(LanguageItems.TorControlCookieUnusable, path, ex.Message));
			}
		}

		// Value of KEY="..." in a reply, with the escapes of the control protocol QuotedString (\\, \", \n, \r, \t and
		// three-digit octal for other bytes, decoded as UTF-8).
		private static string GetQuotedValue(string reply, string key)
		{
			int start = reply.IndexOfInv(key + "=\"");
			if (start == -1)
				return "";

			List<byte> bytes = new List<byte>();
			for (int i = start + key.Length + 2; i < reply.Length; i++)
			{
				char c = reply[i];
				if (c == '"')
					return Encoding.UTF8.GetString(bytes.ToArray());

				if ((c == '\\') && (i + 1 < reply.Length))
				{
					char e = reply[++i];
					if ((e >= '0') && (e <= '7') && (i + 2 < reply.Length))
					{
						bytes.Add(Convert.ToByte(reply.Substring(i, 3), 8));
						i += 2;
					}
					else if (e == 'n')
						bytes.Add((byte)'\n');
					else if (e == 'r')
						bytes.Add((byte)'\r');
					else if (e == 't')
						bytes.Add((byte)'\t');
					else
						bytes.AddRange(Encoding.UTF8.GetBytes(e.ToString()));
				}
				else
					bytes.AddRange(Encoding.UTF8.GetBytes(c.ToString()));
			}

			return "";
		}

		private static byte[] HmacSha256(byte[] key, byte[] message)
		{
			using (HMACSHA256 hmac = new HMACSHA256(key))
			{
				return hmac.ComputeHash(message);
			}
		}

		private static bool FixedTimeEquals(byte[] a, byte[] b)
		{
			if (a.Length != b.Length)
				return false;

			int diff = 0;
			for (int i = 0; i < a.Length; i++)
				diff |= a[i] ^ b[i];
			return (diff == 0);
		}

		public static string Test()
		{
			return Test(Engine.Instance.ProfileOptions.Get("proxy.host"), Engine.Instance.ProfileOptions.GetInt("proxy.tor.control.port"), Engine.Instance.ProfileOptions.Get("proxy.tor.control.password"));
		}

		public static string Test(string host, int controlPort, string controlPassword)
		{
			string result = "";
			try
			{
				using (TcpClient s = new TcpClient())
				{
					Connect(s, host, controlPort, controlPassword);

					Write(s, "getinfo version\n");

					result = Read(s);

					if ((result.IndexOfInv("250 OK") != -1) && (result.IndexOfInv("version=") != -1))
					{
						result = result.Replace("250-", "").Trim();
						result = result.Replace("250 OK", "");
						result = result.Replace("version=", "");
						result = LanguageManager.GetText(LanguageItems.TorControlTest, result.Trim());
					}
				}
			}
			catch (Exception ex)
			{
				result = LanguageManager.GetText(LanguageItems.TorControlException, ex.Message);
			}

			Engine.Instance.Logs.Log(LogType.Verbose, "Tor Test: " + result);
			return result;
		}

		public static void SendNEWNYM()
		{
			using (TcpClient s = new TcpClient())
			{
				Connect(s);

				Write(s, "SIGNAL NEWNYM\n");
				Flush(s);

				Engine.Instance.Logs.LogVerbose(LanguageManager.GetText(LanguageItems.TorControlNEWNYM));
			}
		}

		public static string SendCommand(string cmd)
		{
			string result = "";
			try
			{
				using (TcpClient s = new TcpClient())
				{
					Connect(s);

					Write(s, cmd + "\n");

					result = Read(s);

					return result;
				}
			}
			catch (Exception ex)
			{
				result = LanguageManager.GetText(LanguageItems.TorControlException, ex.Message);
			}

			Engine.Instance.Logs.Log(LogType.Verbose, "Tor Test: " + result);
			return result;
		}

		public static IpAddresses GetGuardIps(bool force)
		{
			// This is called a lots of time.
			Int64 now = Utils.UnixTimeStamp();
			if ((force == false) && ((now - m_lastGuardTime < 60)))
				return m_lastGuardIps;

			IpAddresses ips = new IpAddresses();

			try
			{
				string controlHost = Engine.Instance.ProfileOptions.Get("proxy.host").ToLowerInvariant().Trim();

				if ((controlHost != "127.0.0.1") && (controlHost.ToLowerInvariant() != "localhost"))
				{
					// Guard IPS are used to avoid routing loop, that occur only if the Tor host is the same machine when OpenVPN run.
					return ips;
				}

				List<string> ipsMessages = new List<string>();

				using (TcpClient s = new TcpClient())
				{
					Connect(s);

					Write(s, "getinfo circuit-status\n");
					Flush(s);
					string circuits = Read(s);

					string[] circuitsLines = circuits.Split('\n');
					foreach (string circuit in circuitsLines)
					{
						string id = circuit.ToLowerInvariant().RegExMatchOne("\\d+\\sbuilt\\s\\$([0-9a-f]+)");

						if (id != "")
						{
							Write(s, "getinfo ns/id/" + id.ToUpperInvariant() + "\n");
							string nodeInfo = Read(s);

							string[] nodeLines = nodeInfo.Split('\n');
							foreach (string line in nodeLines)
							{
								string ip = line.RegExMatchOne("r\\s.+?\\s.+?\\s.+?\\s.+?\\s.+?\\s(.+?)\\s");

								if ((IpAddress.IsIP(ip)) && (!ips.Contains(ip)))
								{
									ips.Add(ip);
									ipsMessages.Add(ip + " (circuit)");
								}
							}
						}
					}

					Write(s, "getconf bridge\n");
					Flush(s);
					string bridges = Read(s);

					if (bridges.Contains("mask") == false) // Panic if we have meek enabled, don't yet know what to do :-(
					{
						string[] bridgeLines = bridges.Split('\n');
						foreach (string bridge in bridgeLines)
						{
							List<string> matches = bridge.ToLowerInvariant().RegExMatchSingle("250.bridge=(.+?)\\s([0-9a-f\\.\\:]+?):\\d+\\s");
							if ((matches != null) && (matches.Count == 2))
							{
								string bridgeType = matches[0];
								string ip = matches[1];

								if ((IpAddress.IsIP(ip)) && (!ips.Contains(ip)))
								{
									ips.Add(matches[1]);
									ipsMessages.Add(matches[1] + " (" + bridgeType + ")");
								}
							}
						}
					}
					else
					{
						Engine.Instance.Logs.Log(LogType.Warning, LanguageManager.GetText(LanguageItems.TorControlMeekUnsupported));
					}

					if (ips.Count == 0)
					{
						Engine.Instance.Logs.Log(LogType.Warning, LanguageManager.GetText(LanguageItems.TorControlNoIps));
						//throw new Exception(Messages.TorControlNoIps);
					}
					else
					{
						string list = String.Join("; ", ipsMessages.ToArray());
						Engine.Instance.Logs.Log(LogType.Verbose, LanguageManager.GetText(LanguageItems.TorControlGuardIps, list));
					}
				}
			}
			catch (Exception ex)
			{
				//throw new Exception(LanguageManager.GetText(LanguageItems.TorControlException, e.Message));
				Engine.Instance.Logs.Log(LogType.Warning, LanguageManager.GetText(LanguageItems.TorControlException, ex.Message));
			}

			m_lastGuardIps = ips;
			m_lastGuardTime = now;

			return ips;
		}

		// One complete control-port reply: lines up to the end line ("NNN " status), with the data blocks of "NNN+"
		// lines read up to their "." line. Lines are returned with CRLF, trimmed at both ends.
		public static string Read(TcpClient s)
		{
			NetworkStream stream = s.GetStream();
			StringBuilder reply = new StringBuilder();
			List<byte> line = new List<byte>();
			bool dataBlock = false;
			byte[] buffer = new byte[4096];

			for (; ; )
			{
				int n = stream.Read(buffer, 0, buffer.Length);
				if (n <= 0)
					break;

				for (int i = 0; i < n; i++)
				{
					if (buffer[i] != '\n')
					{
						line.Add(buffer[i]);
						continue;
					}

					string l = Encoding.ASCII.GetString(line.ToArray()).TrimEnd('\r');
					line.Clear();
					reply.Append(l).Append("\r\n");

					if (dataBlock)
					{
						if (l == ".")
							dataBlock = false;
					}
					else if ((l.Length >= 4) && (l[0] >= '0') && (l[0] <= '9') && (l[1] >= '0') && (l[1] <= '9') && (l[2] >= '0') && (l[2] <= '9'))
					{
						if (l[3] == '+')
							dataBlock = true;
						else if (l[3] == ' ')
							return reply.ToString().Trim('\0').Trim();
					}
				}
			}

			if (line.Count > 0)
				reply.Append(Encoding.ASCII.GetString(line.ToArray()));
			return reply.ToString().Trim('\0').Trim();
		}

		public static void Write(TcpClient s, string v)
		{
			byte[] v2 = System.Text.Encoding.ASCII.GetBytes(v);
			s.GetStream().Write(v2, 0, v2.Length);
		}

		public static void Write(TcpClient s, byte[] v)
		{
			s.GetStream().Write(v, 0, v.Length);
		}

		public static void Flush(TcpClient s)
		{
			s.GetStream().Flush();
		}
	}
}
