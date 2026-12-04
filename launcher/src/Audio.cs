using System;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace Requiem.Launcher
{
    // 3D sound. The game asks DirectSound for hardware 3D and EAX 3.0, which Windows has not
    // had since Vista. DSOAL (dsound.dll) answers those calls through OpenAL Soft
    // (dsoal-aldrv.dll), both kept in Requiem\audio. While [Sound] spatial is on, they are
    // copied next to HitmanBloodMoney.exe, with an alsoft.ini for the headphones setting; off,
    // they are taken away. A file Requiem did not put there is never replaced nor deleted.
    internal static class Audio
    {
        private static readonly string[] FILES = { "dsound.dll", "dsoal-aldrv.dll" };
        private const string MARK = "# Written by Requiem";

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetPrivateProfileString(string section, string key, string def, StringBuilder value, int size, string file);

        private static string Setting(string key, string fallback)
        {
            if (Game.Ini == null || !File.Exists(Game.Ini))
                return fallback;
            var buffer = new StringBuilder(64);
            GetPrivateProfileString("Sound", key, fallback, buffer, buffer.Capacity, Game.Ini);
            return buffer.ToString().Trim();
        }

        private static string Hash(string file)
        {
            try
            {
                using (var sha = SHA256.Create())
                using (FileStream stream = File.OpenRead(file))
                    return BitConverter.ToString(sha.ComputeHash(stream));
            }
            catch (IOException)
            {
                return null;
            }
            catch (UnauthorizedAccessException)
            {
                return null;
            }
        }

        // The hashes of what Requiem last put next to the game, one per line: a file that
        // still has one of them is Requiem's, even from an older version.
        private static string PlacedList => Path.Combine(Game.RequiemFolder, "audio", "placed.txt");

        // Puts the files next to the game or takes them away, as the settings say. Nothing
        // while the game runs (they are in use); errors are left for the next time.
        public static void Apply()
        {
            if (Game.Folder == null || Game.Running())
                return;
            string source = Path.Combine(Game.RequiemFolder, "audio");
            bool on = Setting("spatial", "1") != "0";
            var placed = File.Exists(PlacedList)
                ? File.ReadAllLines(PlacedList).Where(l => l.Length > 0).ToList()
                : new System.Collections.Generic.List<string>();
            try
            {
                foreach (string name in FILES)
                {
                    string from = Path.Combine(source, name), to = Path.Combine(Game.Folder, name);
                    string fromHash = File.Exists(from) ? Hash(from) : null;
                    string toHash = File.Exists(to) ? Hash(to) : null;
                    bool ours = toHash != null && (toHash == fromHash || placed.Contains(toHash));
                    if (on && fromHash != null)
                    {
                        if (toHash == fromHash)
                            continue;
                        if (toHash != null && !ours)
                            continue; // somebody else's: left alone
                        File.Copy(from, to, true);
                        if (!placed.Contains(fromHash))
                            placed.Add(fromHash);
                    }
                    else if (ours)
                        File.Delete(to);
                }
                WriteConfig(on);
                Directory.CreateDirectory(source);
                File.WriteAllLines(PlacedList, placed);
            }
            catch (IOException)
            {
            }
            catch (UnauthorizedAccessException)
            {
            }
        }

        // OpenAL Soft reads alsoft.ini next to the executable. Auto: HRTF when Windows says
        // the output is headphones (OpenAL Soft's own rule).
        private static void WriteConfig(bool on)
        {
            string file = Path.Combine(Game.Folder, "alsoft.ini");
            bool ours = !File.Exists(file) || (File.ReadLines(file).FirstOrDefault() ?? "").StartsWith(MARK);
            if (!ours)
                return;
            if (!on)
            {
                if (File.Exists(file))
                    File.Delete(file);
                return;
            }
            string hrtf = Setting("hrtf", "auto");
            var text = new StringBuilder();
            text.AppendLine(MARK + " (3D sound). Taken away when 3D sound is turned off.");
            text.AppendLine("[general]");
            if (hrtf == "on")
                text.AppendLine("stereo-encoding = hrtf");
            else if (hrtf == "off")
                text.AppendLine("stereo-encoding = basic");
            File.WriteAllText(file, text.ToString());
        }
    }
}
