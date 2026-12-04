using System;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Windows.Forms;

namespace Requiem.Launcher
{
    // Requiem.exe is one file: the WebView2 assemblies and its native loader are embedded
    // (Requiem.Launcher.csproj) and loaded from memory, so nothing else sits next to the game.
    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
            // "Requiem.exe --hd ...": the HD texture generator without a window (Hd/Cli.cs).
            if (args.Length > 0 && args[0] == "--hd")
                return Hd.Cli.Run(args);
            // Registered before any method that names a WebView2 type is compiled: Run() is kept
            // out of Main for that reason.
            AppDomain.CurrentDomain.AssemblyResolve += ResolveEmbedded;
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Run();
            return 0;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static void Run()
        {
            // the loader first: the runtime is looked for through it
            Microsoft.Web.WebView2.Core.CoreWebView2Environment.SetLoaderDllFolderPath(ExtractLoader());
            string version;
            try
            {
                version = Microsoft.Web.WebView2.Core.CoreWebView2Environment.GetAvailableBrowserVersionString();
            }
            catch (Exception)
            {
                version = null;
            }
            if (string.IsNullOrEmpty(version))
            {
                if (MessageBox.Show("Requiem's launcher needs the Microsoft Edge WebView2 Runtime, which is not installed.\n\n" +
                                    "Open its download page?", "Requiem", MessageBoxButtons.YesNo,
                                    MessageBoxIcon.Information) == DialogResult.Yes)
                    Shell.Open("https://developer.microsoft.com/microsoft-edge/webview2/#download-section");
                return;
            }
            Application.Run(new MainForm());
        }

        // WebView2Loader.dll cannot be loaded from memory: it goes to the user's local data, in a
        // folder named after the launcher's version so that an update never meets an older copy.
        private static string ExtractLoader()
        {
            string folder = Path.Combine(Paths.Data, "loader", Assembly.GetExecutingAssembly().GetName().Version.ToString());
            string file = Path.Combine(folder, "WebView2Loader.dll");
            if (!File.Exists(file))
            {
                Directory.CreateDirectory(folder);
                using (Stream source = Resource("lib/WebView2Loader.dll"))
                using (FileStream target = File.Create(file + ".tmp"))
                    source.CopyTo(target);
                File.Move(file + ".tmp", file);
            }
            return folder;
        }

        internal static Stream Resource(string name)
        {
            return Assembly.GetExecutingAssembly().GetManifestResourceStream(name);
        }

        private static Assembly ResolveEmbedded(object sender, ResolveEventArgs args)
        {
            string name = new AssemblyName(args.Name).Name;
            using (Stream stream = Resource("lib/" + name + ".dll"))
            {
                if (stream == null)
                    return null;
                byte[] bytes = new byte[stream.Length];
                stream.Read(bytes, 0, bytes.Length);
                return Assembly.Load(bytes);
            }
        }
    }

    internal static class Paths
    {
        // %LOCALAPPDATA%\Requiem: the browser's profile, the loader, the launcher's own choices.
        // Never the game folder: under Program Files it may not be writable.
        public static readonly string Data =
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Requiem");
    }

    internal static class Shell
    {
        public static void Open(string target)
        {
            try
            {
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(target) { UseShellExecute = true });
            }
            catch (Exception)
            {
            }
        }
    }
}
