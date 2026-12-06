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
        // its SHA-256. Requiem's addresses are those of the first build. Another executable (GOG's
        // build 26123, a retail copy) is not refused: it is "untested", its hash written to
        // launcher.log, and Requiem.dll looks for every function by its bytes and leaves out
        // whatever it does not find.
        private static readonly Dictionary<string, (string store, int number, bool supported)> BUILDS =
            new Dictionary<string, (string, int, bool)>
            {
                ["b45bf59665f98b6547152218f33a0fe006836290f004960a49c37918f22d2713"] = ("Steam", 26089, true),
            };

        private static string s_hashedPath;
        private static DateTime s_hashedTime;
        private static string s_hash;
        private static readonly HashSet<string> s_logged = new HashSet<string>();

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
            try
            {
                return !string.IsNullOrEmpty(folder) && File.Exists(Path.Combine(folder, EXE));
            }
            catch (ArgumentException)
            {
                return false; // a registry value with characters no path may hold
            }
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
            // 4. GOG: its installers and GOG Galaxy.
            foreach (string folder in GogFolders())
                yield return folder;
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

        // Where a GOG copy may be. Nothing here is taken on trust: Candidates() keeps the first
        // folder that holds HitmanBloodMoney.exe.
        private static List<string> GogFolders()
        {
            var folders = new List<string>();
            // GOG writes one key per game, from its offline installer as from Galaxy: "path" is the
            // folder, "exe" the executable. The game's id is not assumed: every game is tried.
            foreach (RegistryKey root in new[] { Registry.LocalMachine, Registry.CurrentUser })
                foreach (string key in new[] { @"Software\WOW6432Node\GOG.com\Games", @"Software\GOG.com\Games" })
                    Try(() =>
                    {
                        using (RegistryKey games = root.OpenSubKey(key))
                            foreach (string id in games?.GetSubKeyNames() ?? new string[0])
                                Try(() =>
                                {
                                    using (RegistryKey game = games.OpenSubKey(id))
                                    {
                                        if (game?.GetValue("path") is string path && path.Length > 0)
                                            folders.Add(path);
                                        if (game?.GetValue("exe") is string exe && exe.Length > 0)
                                            folders.Add(Path.GetDirectoryName(exe));
                                    }
                                });
                    });
            // Windows' list of installed programs: GOG's installers (and retail copies) add one.
            foreach (string key in new[] { @"Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall",
                                           @"Software\Microsoft\Windows\CurrentVersion\Uninstall" })
                foreach (RegistryKey root in new[] { Registry.LocalMachine, Registry.CurrentUser })
                    Try(() =>
                    {
                        using (RegistryKey programs = root.OpenSubKey(key))
                            foreach (string id in programs?.GetSubKeyNames() ?? new string[0])
                                using (RegistryKey program = programs.OpenSubKey(id))
                                    if (program?.GetValue("DisplayName") is string name && IsBloodMoney(name) &&
                                        program.GetValue("InstallLocation") is string location && location.Length > 0)
                                        folders.Add(location);
                    });
            // GOG Galaxy's library folders, the one set in Galaxy first, then the usual ones.
            var libraries = new List<string>();
            Try(() =>
            {
                string config = Path.Combine(
                    Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData), "GOG.com", "Galaxy", "config.json");
                if (File.Exists(config))
                    foreach (Match m in Regex.Matches(File.ReadAllText(config), "\"libraryPath\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\""))
                        libraries.Add(Regex.Unescape(m.Groups[1].Value));
            });
            string programFiles = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86);
            libraries.Add(Path.Combine(programFiles, "GOG Galaxy", "Games"));
            libraries.Add(Path.Combine(programFiles, "GOG.com"));
            libraries.Add(Path.Combine(Path.GetPathRoot(programFiles), "GOG Games"));
            foreach (string library in libraries)
                Try(() =>
                {
                    if (Directory.Exists(library))
                        folders.AddRange(Directory.EnumerateDirectories(library).Where(d => IsBloodMoney(Path.GetFileName(d))));
                });
            return folders.Select(f => f.TrimEnd('\\')).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        }

        private static bool IsBloodMoney(string name)
        {
            return name.IndexOf("Blood Money", StringComparison.OrdinalIgnoreCase) >= 0 &&
                   name.IndexOf("Hitman", StringComparison.OrdinalIgnoreCase) >= 0;
        }

        // A registry key, a folder or a file that cannot be read is a place where the game is not.
        private static void Try(Action action)
        {
            try
            {
                action();
            }
            catch (Exception)
            {
            }
        }

        // The store the copy in a folder comes from, by what that store leaves in it; null when
        // nothing says.
        private static string StoreOf(string folder)
        {
            try
            {
                if (Directory.EnumerateFiles(folder, "goggame-*.info").Any())
                    return "GOG";
            }
            catch (Exception)
            {
            }
            return folder.IndexOf(@"\steamapps\common\", StringComparison.OrdinalIgnoreCase) >= 0 ? "Steam" : null;
        }

        // The store of the copy found: its build when it is known, else the folder.
        public static string Store()
        {
            BUILDS.TryGetValue(Hash(), out var build);
            return build.store ?? StoreOf(Folder);
        }

        // Steam's executable will not start without Steam ("Failed to find Steam"): it is
        // started through Steam. Any other copy is started from its own folder.
        public static void Start()
        {
            if (Store() == "Steam")
            {
                Shell.Open("steam://rungameid/" + STEAM_APP);
                return;
            }
            try
            {
                Process.Start(new ProcessStartInfo(Path.Combine(Folder, EXE))
                {
                    WorkingDirectory = Folder,
                    UseShellExecute = true, // as Explorer would: compatibility settings and elevation included
                });
            }
            catch (Exception error)
            {
                throw new BridgeError("start_failed", error.Message);
            }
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

        // An executable Requiem does not know, written once to %LOCALAPPDATA%\Requiem\launcher.log:
        // what a player can send to have their build added.
        private static void LogUnknown(string hash)
        {
            if (!s_logged.Add(hash))
                return;
            Try(() =>
            {
                string log = Path.Combine(Paths.Data, "launcher.log");
                if (File.Exists(log) && File.ReadAllText(log).Contains(hash))
                    return;
                Directory.CreateDirectory(Paths.Data);
                long size = new FileInfo(Path.Combine(Folder, EXE)).Length;
                File.AppendAllText(log, string.Format("{0:yyyy-MM-dd HH:mm:ss}  Unknown {1}: SHA-256 {2}, {3} bytes, store {4}, in {5}\r\n",
                    DateTime.Now, EXE, hash, size, StoreOf(Folder) ?? "unknown", Folder));
            });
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
                // the language chosen in the launcher, else Windows' own
                ["language"] = Prefs.Get("Launcher", "language"),
                ["systemLanguage"] = System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName,
            };
            if (Folder == null)
                return state;
            string hash = Hash();
            bool known = BUILDS.TryGetValue(hash, out var build);
            if (!known)
                LogUnknown(hash);
            string store = Store();
            state["folder"] = Folder;
            state["hash"] = hash;
            if (store != null)
                state["store"] = store;
            if (known)
                state["number"] = build.number;
            state["supported"] = build.supported;
            // not refused: Requiem's patterns were taken on another build
            state["untested"] = !known;
            state["launch"] = store == "Steam" ? "steam" : "direct";
            state["running"] = Running();
            state["installed"] = InstalledVersion();
            state["textures"] = CountFiles(Path.Combine(RequiemFolder, "textures", "replace"), "*.dds");
            // an update replaced Requiem.exe: the new one runs from the next start
            state["hd"] = HdTextures.State();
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
