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

namespace Eddie.Core.ConsoleEdition
{
	public class EngineConsole : Core.Engine
	{
		bool EnableLogOnConsole = true;
		int BreakRequests = 0;

		public EngineConsole(string environmentCommandLine) : base(environmentCommandLine)
		{
		}

		public override bool IsConsole()
		{
			return true;
		}

		public override bool IsUiApp()
		{
			return false;
		}

		public override bool OnInit()
		{
			if (StartCommandLine.Exists("version"))
			{
				EnableLogOnConsole = false;
				Console.WriteLine(Constants.Name + " - version " + GetVersionShow());
				return false;
			}
			else if (StartCommandLine.Exists("version.short"))
			{
				EnableLogOnConsole = false;
				Console.WriteLine(GetVersionShow());
				return false;
			}
			else if (StartCommandLine.Exists("help"))
			{
				EnableLogOnConsole = false;
				ProfileOptions o = new ProfileOptions();
				Console.WriteLine(o.GetMan(StartCommandLine.Get("help.format", "text")));
				return false;
			}

			Console.CancelKeyPress += new ConsoleCancelEventHandler(Console_CancelKeyPress);
#if EDDIE_DOTNET
			RegisterExitOnSigTerm();
#endif

			return base.OnInit();
		}

		public override bool OnInitUi()
		{
			string login = ProfileOptions.Get("login").Trim();
			string password = ProfileOptions.Get("password").Trim();

			string environmentLogin = (Environment.GetEnvironmentVariable("EDDIE_LOGIN") ?? "").Trim();
			string environmentPassword = (Environment.GetEnvironmentVariable("EDDIE_PASSWORD") ?? "").Trim();
			if (environmentLogin != "")
				login = environmentLogin;
			if (environmentPassword != "")
				password = environmentPassword;
			if (login != "")
				ProfileOptions.Set("login", login);
			if (password != "")
				ProfileOptions.Set("password", password);

			if ((login == "") || (password == ""))
			{
				Logs.Log(LogType.Info, LanguageManager.GetText(LanguageItems.ConsoleHelp));
				return false;
			}
			else
			{
				if (StartCommandLine.Exists("batch") == false)
				{
					Logs.Log(LogType.Info, LanguageManager.GetText(LanguageItems.ConsoleKeyboardHelp));

					if (ProfileOptions.GetBool("connect") == false)
						Logs.Log(LogType.Info, LanguageManager.GetText(LanguageItems.ConsoleKeyboardHelpNoConnect));
				}
			}

			return true;
		}

		public override void OnReady()
		{
			Auth();
		}

		public override void OnLog(LogEntry l)
		{
			if (EnableLogOnConsole == false)
				return;

			base.OnLog(l);
		}

		public override string OnAskProfilePassword(bool authFailed)
		{
			if (authFailed == false)
				Logs.Log(LogType.Info, LanguageManager.GetText(LanguageItems.WindowsUnlockFirstAuth));
			else
				Logs.Log(LogType.Info, LanguageManager.GetText(LanguageItems.WindowsUnlockFailedAuth));

			string password = Console.ReadLine();
			return password;
		}

		public override bool OnAskYesNo(string message)
		{
			Logs.Log(LogType.Info, message + " (y/n)");
			for (; ; )
			{
				string answer = Console.ReadLine();
				if (answer == null)
					return false;
				answer = answer.ToLowerInvariant();
				if (answer == "y")
					return true;
				else if (answer == "n")
					return false;
			}
		}

		private void Console_CancelKeyPress(object sender, ConsoleCancelEventArgs e)
		{
			e.Cancel = true;
			BreakRequests++;

			if (BreakRequests == 1)
				Logs.Log(LogType.Info, LanguageManager.GetText(LanguageItems.ConsoleKeyBreak));

			ExitStart();
		}
	}

}
