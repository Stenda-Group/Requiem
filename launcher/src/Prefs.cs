using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace Requiem.Launcher
{
    // %LOCALAPPDATA%\Requiem\launcher.ini: the game folder chosen by hand, the language.
    internal static class Prefs
    {
        private static readonly string File = Path.Combine(Paths.Data, "launcher.ini");

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetPrivateProfileString(string section, string key, string def, StringBuilder value, int size, string file);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern bool WritePrivateProfileString(string section, string key, string value, string file);

        public static string Get(string section, string key)
        {
            var value = new StringBuilder(1024);
            GetPrivateProfileString(section, key, "", value, value.Capacity, File);
            return value.ToString();
        }

        public static void Set(string section, string key, string value)
        {
            Directory.CreateDirectory(Paths.Data);
            WritePrivateProfileString(section, key, value, File);
        }
    }
}
