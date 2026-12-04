using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace Requiem.Launcher
{
    // Where the game is, which build it is, and what of Requiem is installed in it.
    internal static class Game
    {
        public const string EXE = "HitmanBloodMoney.exe";
        public const int STEAM_APP = 6860;

        // The executable is packed, its build number cannot be read from the file: it is known by
        // its SHA-256. Requiem's addresses are those of the first build.
        private static readonly Dictionary<string, (string store, int number, bool supported)> BUILDS =
            new Dictionary<string, (string, int, bool)>
            {
                ["b45bf59665f98b6547152218f33a0fe006836290f004960a49c37918f22d2713"] = ("Steam", 26089, true),
            };

        private static string s_hashedPath;
        private static DateTime s_hashedTime;
        private static string s_hash;

        // The folder holding HitmanBloodMoney.exe, or null.
        public static string Folder { get; private set; }

        public static void Locate()
        {
            Folder = Candidates().FirstOrDefault(IsGameFolder);
        }

        public static bool Choose(string folder)
        {
            if (!IsGameFolder(folder))
                return false;
            Folder = folder;
            Prefs.Set("Game", "folder", folder);
            return true;
        }

        private static bool IsGameFolder(string folder)
        {
            return !string.IsNullOrEmpty(folder) && File.Exists(Path.Combine(folder, EXE));
        }

        private static IEnumerable<string> Candidates()
        {
            // 1. Next to the game, where the launcher is meant to live.
            yield return AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
            // 2. The folder chosen by hand last time.
            string chosen = Prefs.Get("Game", "folder");
            if (chosen.Length > 0)
                yield return chosen;
            // 3. Every Steam library.
            foreach (string library in SteamLibraries())
                yield return Path.Combine(library, "steamapps", "common", "Hitman Blood Money");
        }

        public static string SteamFolder()
        {
            foreach (RegistryKey root in new[] { Registry.LocalMachine, Registry.CurrentUser })
                foreach (string key in new[] { @"Software\WOW6432Node\Valve\Steam", @"Software\Valve\Steam" })
                    using (RegistryKey k = root.OpenSubKey(key))
                    {
                        string path = (k?.GetValue("InstallPath") ?? k?.GetValue("SteamPath")) as string;
                        if (!string.IsNullOrEmpty(path) && Directory.Exists(path))
                            return path.Replace('/', '\\');
                    }
            return null;
        }

        private static IEnumerable<string> SteamLibraries()
        {
            string steam = SteamFolder();
            if (steam == null)
                yield break;
            yield return steam;
            string vdf = Path.Combine(steam, "steamapps", "libraryfolders.vdf");
            if (!File.Exists(vdf))
                yield break;
            foreach (Match m in Regex.Matches(File.ReadAllText(vdf), "\"path\"\\s+\"([^\"]+)\""))
                yield return m.Groups[1].Value.Replace(@"\\", @"\");
        }

        public static string RequiemFolder => Folder == null ? null : Path.Combine(Folder, "Requiem");
        public static string Ini => Folder == null ? null : Path.Combine(RequiemFolder, "requiem.ini");

        public static string Hash()
        {
            string exe = Path.Combine(Folder, EXE);
            DateTime time = File.GetLastWriteTimeUtc(exe);
            if (exe != s_hashedPath || time != s_hashedTime)
            {
                using (SHA256 sha = SHA256.Create())
                using (FileStream file = File.OpenRead(exe))
                    s_hash = string.Concat(sha.ComputeHash(file).Select(b => b.ToString("x2")));
                s_hashedPath = exe;
                s_hashedTime = time;
            }
            return s_hash;
        }

        public static bool Running()
        {
            return Process.GetProcessesByName(Path.GetFileNameWithoutExtension(EXE)).Length > 0;
        }

        // The installed Requiem.dll's version; "" when it is absent. Releases before 0.1.1 carry
        // no version resource.
        public static string InstalledVersion()
        {
            string dll = Path.Combine(RequiemFolder, "Requiem.dll");
            if (!File.Exists(dll) || !File.Exists(Path.Combine(Folder, "nvCPL.dll")))
                return "";
            string v = FileVersionInfo.GetVersionInfo(dll).ProductVersion;
            return string.IsNullOrEmpty(v) ? "0.1.0" : v;
        }

        public static Dictionary<string, object> State()
        {
            var state = new Dictionary<string, object>
            {
                ["launcher"] = Releases.LauncherVersion,
                ["found"] = Folder != null,
                ["steam"] = SteamFolder() != null,
                // the language chosen in the launcher, else Windows' own
                ["language"] = Prefs.Get("Launcher", "language"),
                ["systemLanguage"] = System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName,
            };
            if (Folder == null)
                return state;
            string hash = Hash();
            BUILDS.TryGetValue(hash, out var build);
            state["folder"] = Folder;
            state["hash"] = hash;
            if (build.store != null)
            {
                state["store"] = build.store;
                state["number"] = build.number;
            }
            state["supported"] = build.supported;
            state["running"] = Running();
            state["installed"] = InstalledVersion();
            state["textures"] = CountFiles(Path.Combine(RequiemFolder, "textures", "replace"), "*.dds");
            // an update replaced Requiem.exe: the new one runs from the next start
            state["pack"] = TexturePack.State();
            state["restartNeeded"] = File.Exists(System.Reflection.Assembly.GetExecutingAssembly().Location + ".old");
            return state;
        }

        public static int CountFiles(string folder, string pattern)
        {
            try
            {
                return Directory.Exists(folder) ? Directory.EnumerateFiles(folder, pattern).Count() : 0;
            }
            catch (Exception)
            {
                return 0;
            }
        }
    }
}
