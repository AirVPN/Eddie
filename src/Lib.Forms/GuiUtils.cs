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

using Eddie.Core;
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Reflection;
using System.Windows.Forms;

#pragma warning disable CA1416 // Windows only

namespace Eddie.Forms
{
	public static class GuiUtils
	{
		private static Dictionary<String, Bitmap> ImageResourceCache = new Dictionary<String, Bitmap>();

		public static bool IsUnix()
		{
			return (Environment.OSVersion.Platform.ToString() == "Unix");
		}

		public static bool IsWindows()
		{
			return (Environment.OSVersion.VersionString.IndexOf("Windows", StringComparison.InvariantCulture) != -1);
		}

		// Mono on X11 builds these cursors from bitmaps scaled to the size returned by XQueryBestCursor.
		// An X server without a hardware cursor can answer 0x0, then every Form constructor throws (SizeGrip uses SizeNWSE).
		// Each cursor that cannot be created is replaced by the default one. Returns true if any was replaced.
		public static bool EnsureUnixBitmapCursors()
		{
			if (IsUnix() == false)
				return false;

			bool replaced = false;
			replaced |= EnsureUnixBitmapCursor("size_nwse", () => Cursors.SizeNWSE);
			replaced |= EnsureUnixBitmapCursor("size_nesw", () => Cursors.SizeNESW);
			replaced |= EnsureUnixBitmapCursor("hsplit", () => Cursors.HSplit);
			replaced |= EnsureUnixBitmapCursor("vsplit", () => Cursors.VSplit);
			return replaced;
		}

		private static bool EnsureUnixBitmapCursor(string fieldName, Func<Cursor> getter)
		{
			try
			{
				getter();
				return false;
			}
			catch (Exception)
			{
				FieldInfo field = typeof(Cursors).GetField(fieldName, BindingFlags.NonPublic | BindingFlags.Static);
				if ((field == null) || (field.FieldType != typeof(Cursor)))
					return false;
				field.SetValue(null, Cursors.Default);
				return true;
			}
		}

		public static Image GetResourceImage(string name)
		{
			// Accessing Properties.Resources.xxx is a lot cpu extensive, probably conversions every time. We cache image resources.
			if (ImageResourceCache.ContainsKey(name))
				return ImageResourceCache[name];
			else
			{
				Bitmap i = (Bitmap)global::Eddie.Forms.Properties.Resources.ResourceManager.GetObject(name);
				ImageResourceCache[name] = i;
				return i;
			}
		}

		public static string DirectoryPicker(string description, string startPath)
		{
			using (FolderBrowserDialog dlg = new FolderBrowserDialog())
			{
				dlg.Description = description;
				dlg.SelectedPath = startPath;
				if (dlg.ShowDialog() == DialogResult.OK)
				{
					return dlg.SelectedPath;
				}
				else
					return "";
			}
		}

		public static string FilePicker()
		{
			return FilePicker(LanguageManager.GetText(LanguageItems.FilterAllFiles));
		}

		public static string FilePicker(string filter)
		{
			using (OpenFileDialog sd = new OpenFileDialog())
			{
				sd.Filter = filter;
				if (sd.ShowDialog() == DialogResult.OK)
					return sd.FileName;
				else
					return "";
			}
		}

		public static void MessageBoxInfo(Form parent, string message)
		{
			Forms.WindowMessage dlg = new Forms.WindowMessage();
			dlg.Kind = Forms.WindowMessage.MessageKind.Info;
			dlg.Body = message;
			dlg.ShowDialog(parent);
			//MessageBox.Show(parent, message, Constants.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
		}

		public static void MessageBoxError(Form parent, string message)
		{
			Forms.WindowMessage dlg = new Forms.WindowMessage();
			dlg.Kind = Forms.WindowMessage.MessageKind.Error;
			dlg.Body = message;
			dlg.ShowDialog(parent);
		}

		public static bool MessageBoxAskYesNo(Form parent, string message)
		{
			Forms.WindowMessage dlg = new Forms.WindowMessage();
			dlg.Kind = Forms.WindowMessage.MessageKind.YesNo;
			dlg.Body = message;
			dlg.ShowDialog(parent);
			return dlg.YesNoAnswer;
			//return (MessageBox.Show(parent, message, Constants.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes);
		}

		public static void ClipboardSetText(Form parent, string text)
		{
			string error = "";

			Application.UseWaitCursor = true;

			// Loop retry because sometime throw "Requested Clipboard operation did not succeed.", probably concurrency with other apps.
			for (int t = 0; t < 10; t++)
			{
				System.Threading.Thread.Sleep(100);
				try
				{
					Clipboard.SetText(text);
					error = "";
					break;
				}
				catch (Exception ex)
				{
					error = ex.Message;
				}
			}

			Application.UseWaitCursor = false;

			if (error == "")
				MessageBoxInfo(parent, LanguageManager.GetText(LanguageItems.LogsCopyClipboardDone));
			else
				MessageBoxError(parent, error);
		}

		public static void OpenUrl(string url)
		{
			if (Skin.SkinUtils.IsWindows())
			{
				System.Diagnostics.Process.Start(url);
			}
			else
			{
				// Temporary, TOFIX
				Eddie.Core.Platform.Instance.OpenUrl(url);
			}
		}

		// Workaround to Windows 64-chars limit
		public static void SetNotifyIconText(NotifyIcon ni, string text)
		{
			if (text.Length >= 128) throw new ArgumentOutOfRangeException("Text limited to 127 characters");
			Type t = typeof(NotifyIcon);
			BindingFlags hidden = BindingFlags.NonPublic | BindingFlags.Instance;
			t.GetField("text", hidden).SetValue(ni, text);
			if ((bool)t.GetField("added", hidden).GetValue(ni))
				t.GetMethod("UpdateIcon", hidden).Invoke(ni, new object[] { true });
		}
	}
}

#pragma warning restore CA1416 // Windows only
