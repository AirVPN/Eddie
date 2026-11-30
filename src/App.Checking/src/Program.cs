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

// Note: run on Windows, not tested on other OS.
// No arguments: rewrite version and copyright fields under src/ from Constants.VersionDesc.
// --check: write nothing, list files whose version fields differ from VersionDesc.
// Exit code: 0 ok, 1 version mismatch (--check only), 2 error.

using System;
using System.Collections.Generic;
using System.IO;
using System.Text.RegularExpressions;

bool checkOnly = (args.Length > 0) && (args[0] == "--check");

string repoDir = FindRepoDir(AppContext.BaseDirectory);
if (repoDir == "")
{
	Console.WriteLine("Error: repository root not found (src/Lib.Core/Constants.cs).");
	return 2;
}

string constantsCsPath = Path.Combine(repoDir, "src", "Lib.Core", "Constants.cs");
string constantsBody = File.ReadAllText(constantsCsPath);
string version = Regex.Match(constantsBody, "VersionDesc = \"([0-9\\.]+)\"").Groups[1].Value;
if (version == "")
{
	Console.WriteLine("Error: VersionDesc not found in " + constantsCsPath);
	return 2;
}
string year = DateTime.Now.Year.ToString(System.Globalization.CultureInfo.InvariantCulture);

Console.WriteLine((checkOnly ? "Checking" : "Processing") + " version " + version + "...");

List<FileInfo> srcFiles = new();
FilesList(Path.Combine(repoDir, "src"), srcFiles);

List<string> Extensions = new();
Extensions.Add(".cs");
Extensions.Add(".cpp");
Extensions.Add(".c");
Extensions.Add(".hpp");
Extensions.Add(".h");
Extensions.Add(".rc");
Extensions.Add(".plist");
Extensions.Add(".csproj");

int mismatches = 0;

foreach (FileInfo f in srcFiles)
{
	if (Extensions.Contains(f.Extension.ToLowerInvariant()))
	{
		string original = File.ReadAllText(f.FullName);
		string versioned = AdaptVersion(f, original, version);

		if (checkOnly)
		{
			if (versioned != original)
			{
				Console.WriteLine("Version mismatch: " + f.FullName);
				mismatches++;
			}
			continue;
		}

		string adapted = AdaptCopyright(f, versioned, year);

		if (original != adapted)
		{
			Console.WriteLine("Updated " + f.FullName);

			File.WriteAllText(f.FullName, adapted);
		}
	}
}

if (checkOnly)
{
	if (mismatches > 0)
	{
		Console.WriteLine(mismatches + " file(s) not at version " + version + ". Run App.Checking without arguments and commit.");
		return 1;
	}

	Console.WriteLine("All version fields at " + version + ".");
	return 0;
}

Console.WriteLine("Done.");
return 0;

// We know we can share an unique AssemblyInfo.cs between project, but we prefer keep distinct.
static string AdaptVersion(FileInfo f, string body, string version)
{
	if (f.Name == "AssemblyInfo.cs")
	{
		body = Regex.Replace(body, "\\[assembly: AssemblyVersion\\(\".+?\"\\)\\]", "[assembly: AssemblyVersion(\"" + version + ".0\")]");
		body = Regex.Replace(body, "\\[assembly: AssemblyFileVersion\\(\".+?\"\\)\\]", "[assembly: AssemblyFileVersion(\"" + version + ".0\")]");
	}

	if (f.Extension == ".rc")
	{
		body = Regex.Replace(body, "FILEVERSION [^\r\n]+", "FILEVERSION " + version.Replace(".", ",") + ",0");
		body = Regex.Replace(body, "PRODUCTVERSION [^\r\n]+", "PRODUCTVERSION " + version.Replace(".", ",") + ",0");
		body = Regex.Replace(body, "VALUE \"FileVersion\", \".+?\"", "VALUE \"FileVersion\", \"" + version + ".0\"");
		body = Regex.Replace(body, "VALUE \"ProductVersion\", \".+?\"", "VALUE \"ProductVersion\", \"" + version + ".0\"");
	}

	if (f.Extension == ".csproj")
	{
		// Element form only: PackageReference uses the Version="..." attribute, which is intentionally not matched.
		body = Regex.Replace(body, "<FileVersion>.+?</FileVersion>", "<FileVersion>" + version + ".0</FileVersion>");
		body = Regex.Replace(body, "<AssemblyVersion>.+?</AssemblyVersion>", "<AssemblyVersion>" + version + ".0</AssemblyVersion>");
		body = Regex.Replace(body, "<Version>.+?</Version>", "<Version>" + version + "</Version>");
		body = Regex.Replace(body, "<ReleaseVersion>.+?</ReleaseVersion>", "<ReleaseVersion>" + version + "</ReleaseVersion>");
	}

	if (f.Name == "Info.plist")
	{
		body = Regex.Replace(body, "\\<key\\>CFBundleShortVersionString\\</key\\>\\s+\\<string\\>(.*?)\\</string\\>", "<key>CFBundleShortVersionString</key>\r\n\t<string>" + version + "</string>", RegexOptions.Multiline);
	}

	return body;
}

static string AdaptCopyright(FileInfo f, string body, string year)
{
	if (f.Name == "AssemblyInfo.cs")
		body = Regex.Replace(body, "\\[assembly: AssemblyCopyright\\(\".+?\"\\)\\]", "[assembly: AssemblyCopyright(\"Copyright (C) 2011 - " + year + " AirVPN\")]");

	if (f.Extension == ".rc")
		body = Regex.Replace(body, "VALUE \"LegalCopyright\", \".+?\"", "VALUE \"LegalCopyright\", \"Copyright (C) 2011 - " + year + " AirVPN\"");

	if (f.Extension == ".cs")
		body = Regex.Replace(body, "^// Copyright \\(C\\)2014-.+ AirVPN", "// Copyright (C)2014-" + year + " AirVPN", RegexOptions.Multiline);

	return body;
}

// First ancestor of the executable directory that contains src/Lib.Core/Constants.cs, "" if none.
static string FindRepoDir(string startDir)
{
	DirectoryInfo d = new DirectoryInfo(startDir);
	while (d != null)
	{
		if (File.Exists(Path.Combine(d.FullName, "src", "Lib.Core", "Constants.cs")))
			return d.FullName;
		d = d.Parent;
	}
	return "";
}

// Build output folders are skipped: they hold copies of sources and generated files.
static void FilesList(string dir, List<FileInfo> result)
{
	foreach (string d in Directory.GetDirectories(dir))
	{
		string name = Path.GetFileName(d);
		if ((name == "bin") || (name == "obj"))
			continue;

		foreach (string f in Directory.GetFiles(d))
		{
			result.Add(new FileInfo(f));
		}
		FilesList(d, result);
	}
}
