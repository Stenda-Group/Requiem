using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Requiem.Launcher
{
    // What the page asks of the launcher. Each message is { id, cmd, args }; the answer goes
    // back as { id, ok, result | error, detail } (MainForm.cs). An error is a code that the page
    // words in its language (ui/i18n.js). Nothing the page sends is trusted:
    // ini keys are those of the settings list below, mod names are checked against the folder.
    internal sealed class Bridge
    {
        private readonly MainForm m_form;

        public Bridge(MainForm form)
        {
            m_form = form;
        }

        // The settings the launcher may change: section.key, as Requiem's Settings.cpp writes them.
        private static readonly HashSet<string> SETTINGS = new HashSet<string>
        {
            "Display.borderless", "Display.hor_plus", "Display.ui_scale",
            "Graphics.anisotropy", "Graphics.antialiasing", "Graphics.ambient_occlusion", "Graphics.colour_grading", "Graphics.bloom", "Graphics.sharpen", "Graphics.engine_blur", "Graphics.level_filter_percent", "Graphics.tone", "Graphics.shadow_resolution",
            "Graphics.detail_distance_percent",
            "Textures.replace", "Textures.dump", "Textures.video_budget_mb",
            "Videos.skip",
            "Game.run_in_background", "Game.unlock_missions", "Game.auto_profile", "Game.free_saves", "Game.unlock_weapons", "Game.trespass_hud", "Game.suspicion_hud", "Game.rating_hud",
            "Gamepad.enabled", "Gamepad.look_speed_percent", "Gamepad.invert_y",
            "Sound.spatial", "Sound.hrtf",
            "Overlay.key", "Overlay.show_fps", "Overlay.scale",
            "Screenshot.key", "Update.check",
        };

        public async Task<object> Handle(string cmd, Dictionary<string, object> args)
        {
            switch (cmd)
            {
                case "state":
                    return await Task.Run(() => Game.State());
                case "latest":
                    return await Releases.Latest();
                case "install":
                    await Releases.Install((stage, value) => Progress("install", stage, value));
                    Audio.Apply();
                    return Game.State();
                case "hdCheck":
                    return await HdTextures.Check();
                case "hdGenerate":
                    {
                        Dictionary<string, object> result = await HdTextures.Generate(m_form.Send);
                        result["state"] = Game.State();
                        return result;
                    }
                case "hdDownload":
                    {
                        Dictionary<string, object> result = await HdTextures.Download(m_form.Send);
                        result["state"] = Game.State();
                        return result;
                    }
                case "hdCancel":
                    HdTextures.Cancel();
                    return true;
                case "setLanguage":
                    {
                        string language = Text(args, "language");
                        if (language.Length != 2 || !language.All(char.IsLetter))
                            throw new BridgeError("invalid_value");
                        Prefs.Set("Launcher", "language", language);
                        return true;
                    }
                case "shownLanguage":
                    {
                        // The language the launcher shows when none was chosen: the game's
                        // texts (Requiem's HUD) follow it.
                        string language = Text(args, "language");
                        if (language.Length != 2 || !language.All(char.IsLetter))
                            throw new BridgeError("invalid_value");
                        if (Prefs.Get("Launcher", "shown_language") != language)
                            Prefs.Set("Launcher", "shown_language", language);
                        return true;
                    }
                case "play":
                    if (Game.Folder == null)
                        throw new BridgeError("game_not_found");
                    if (Game.Running())
                        throw new BridgeError("game_running");
                    Audio.Apply(); // a setting changed by hand, an update: the files follow
                    Game.Start(); // through Steam for Steam's copy, else from the game folder
                    return true;
                case "pickFolder":
                    return PickFolder();
                case "settings":
                    return ReadSettings();
                case "setSetting":
                    SetSetting(Text(args, "key"), Text(args, "value"));
                    if (Text(args, "key").StartsWith("Sound."))
                        Audio.Apply();
                    return true;
                case "mods":
                    return Mods();
                case "setMod":
                    SetMod(Text(args, "name"), args.TryGetValue("enabled", out object on) && on is bool b && b);
                    return Mods();
                case "openFolder":
                    OpenFolder(Text(args, "which"));
                    return true;
                case "openUrl":
                    {
                        string url = Text(args, "url");
                        // links of the page only: GitHub and Microsoft
                        if (url.StartsWith("https://github.com/") || url.StartsWith("https://developer.microsoft.com/"))
                            Shell.Open(url);
                        return true;
                    }
                case "restart":
                    Process.Start(Application.ExecutablePath);
                    m_form.Close();
                    return true;
                case "minimize":
                    m_form.WindowState = FormWindowState.Minimized;
                    return true;
                case "close":
                    m_form.Close();
                    return true;
                case "drag":
                    m_form.BeginDrag();
                    return true;
            }
            throw new BridgeError("unknown", cmd);
        }

        private void Progress(string task, string stage, double value)
        {
            m_form.Send(new Dictionary<string, object>
            {
                ["event"] = "progress", ["task"] = task, ["stage"] = stage, ["value"] = value,
            });
        }

        private static string Text(Dictionary<string, object> args, string name)
        {
            return args != null && args.TryGetValue(name, out object value) && value != null ? Convert.ToString(value) : "";
        }

        private object PickFolder()
        {
            using (var dialog = new FolderBrowserDialog
            {
                Description = "The Hitman: Blood Money folder (where HitmanBloodMoney.exe is)",
                ShowNewFolderButton = false,
            })
            {
                if (dialog.ShowDialog(m_form) != DialogResult.OK)
                    return Game.State();
                if (!Game.Choose(dialog.SelectedPath))
                    throw new BridgeError("no_exe_here");
                return Game.State();
            }
        }

        // ---------------------------------------------------------------- requiem.ini

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetPrivateProfileString(string section, string key, string def, StringBuilder value, int size, string file);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool WritePrivateProfileString(string section, string key, string value, string file);

        private static object ReadSettings()
        {
            var values = new Dictionary<string, object>();
            if (Game.Ini == null || !File.Exists(Game.Ini))
                return values; // Requiem has not run yet: the page shows its defaults
            var buffer = new StringBuilder(512);
            foreach (string name in SETTINGS)
            {
                string[] parts = name.Split('.');
                buffer.Clear();
                if (GetPrivateProfileString(parts[0], parts[1], "\u0001", buffer, buffer.Capacity, Game.Ini) >= 0 &&
                    buffer.ToString() != "\u0001")
                    values[name] = buffer.ToString();
            }
            return values;
        }

        private static void SetSetting(string key, string value)
        {
            if (!SETTINGS.Contains(key))
                throw new BridgeError("invalid_value", key);
            if (Game.Folder == null)
                throw new BridgeError("game_not_found");
            // The game writes the whole file when it quits: a change made now would be lost.
            if (Game.Running())
                throw new BridgeError("settings_game_running");
            if (value.IndexOfAny(new[] { '\r', '\n' }) >= 0 || value.Length > 400)
                throw new BridgeError("invalid_value");
            Directory.CreateDirectory(Game.RequiemFolder);
            string[] parts = key.Split('.');
            if (!WritePrivateProfileString(parts[0], parts[1], value, Game.Ini))
                throw new BridgeError("ini_write");
        }

        // ---------------------------------------------------------------- mods
        // A mod is a DLL in Requiem\mods; a switched-off one is renamed "<name>.dll.off".

        private static string ModsFolder => Path.Combine(Game.RequiemFolder, "mods");

        private static object Mods()
        {
            var list = new List<object>();
            if (Game.Folder == null || !Directory.Exists(ModsFolder))
                return list;
            foreach (string file in Directory.EnumerateFiles(ModsFolder).OrderBy(f => f, StringComparer.OrdinalIgnoreCase))
            {
                string name = Path.GetFileName(file);
                bool on = name.EndsWith(".dll", StringComparison.OrdinalIgnoreCase);
                bool off = name.EndsWith(".dll.off", StringComparison.OrdinalIgnoreCase);
                if (!on && !off)
                    continue;
                string bare = off ? name.Substring(0, name.Length - 4) : name;
                FileVersionInfo info = FileVersionInfo.GetVersionInfo(file);
                list.Add(new Dictionary<string, object>
                {
                    ["name"] = Path.GetFileNameWithoutExtension(bare),
                    ["file"] = bare,
                    ["enabled"] = on,
                    ["description"] = info.FileDescription ?? "",
                    ["version"] = info.ProductVersion ?? "",
                    ["size"] = new FileInfo(file).Length,
                });
            }
            return list;
        }

        private static void SetMod(string file, bool enabled)
        {
            if (Game.Running())
                throw new BridgeError("mods_game_running");
            if (file != Path.GetFileName(file) || !file.EndsWith(".dll", StringComparison.OrdinalIgnoreCase))
                throw new BridgeError("invalid_value");
            string on = Path.Combine(ModsFolder, file), off = on + ".off";
            if (enabled && File.Exists(off))
                File.Move(off, on);
            else if (!enabled && File.Exists(on))
                File.Move(on, off);
        }

        private static void OpenFolder(string which)
        {
            if (Game.Folder == null)
                return;
            string folder;
            switch (which)
            {
                case "game": folder = Game.Folder; break;
                case "mods": folder = ModsFolder; break;
                case "textures": folder = Path.Combine(Game.RequiemFolder, "textures"); break;
                case "screenshots": folder = Path.Combine(Game.RequiemFolder, "screenshots"); break;
                default: folder = Game.RequiemFolder; break;
            }
            Directory.CreateDirectory(folder);
            Shell.Open(folder);
        }
    }

    // An error the page shows: Message is its code, Detail what goes with it (a file, an HTTP status).
    internal sealed class BridgeError : Exception
    {
        public readonly string Detail;

        public BridgeError(string code, string detail = null) : base(code)
        {
            Detail = detail;
        }
    }
}
