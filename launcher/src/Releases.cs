using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;

namespace Requiem.Launcher
{
    // Requiem's releases on GitHub: the latest one, and its installation in the game folder.
    // The same rules as the in-game update (src/requiem/Update.cpp): only files published by
    // the repository, and only when their SHA-256 matches the one written in the notes.
    internal static class Releases
    {
        public static readonly string LauncherVersion =
            Assembly.GetExecutingAssembly().GetName().Version.ToString(3);

        private static (string url, string sum, long size) s_archive;

        public static async Task<Dictionary<string, object>> Latest()
        {
            var answer = new Dictionary<string, object>();
            Dictionary<string, object> release;
            try
            {
                release = await Net.Json(Net.API + "/releases/latest") as Dictionary<string, object>;
            }
            catch (BridgeError e)
            {
                answer["error"] = e.Message;
                return answer;
            }
            string tag = release?["tag_name"] as string ?? "";
            string version = tag.StartsWith("v") ? tag.Substring(1) : tag;
            string notes = release?["body"] as string ?? "";
            string zip = "requiem-v" + version + ".zip";
            Net.Assets(release).TryGetValue(zip, out var asset);
            string sum = Net.Checksum(notes, zip);
            s_archive = (asset.url, sum, asset.size);
            answer["version"] = version;
            answer["date"] = release?["published_at"] as string ?? "";
            answer["page"] = release?["html_url"] as string ?? Net.FILES + "releases";
            // the notes without their checksums: they are for the update, not for reading
            answer["notes"] = Regex.Split(notes, @"^## Checksums", RegexOptions.Multiline)[0].Trim();
            answer["installable"] = asset.url != null && sum != null;
            answer["size"] = asset.size;
            return answer;
        }

        // Downloads the latest release's archive and unpacks it in the game folder. requiem.ini,
        // the textures and the mods the player added are never in the archive, so they stay.
        public static async Task Install(Action<string, double> progress)
        {
            if (s_archive.url == null)
                await Latest();
            if (s_archive.url == null || s_archive.sum == null)
                throw new BridgeError("no_archive");
            if (Game.Folder == null)
                throw new BridgeError("game_not_found");
            if (Game.Running())
                throw new BridgeError("close_game");

            string temp = Net.TempFile(".zip");
            try
            {
                long done = 0, total = Math.Max(1, s_archive.size);
                progress("downloading", 0);
                await Net.Download(s_archive.url, temp, s_archive.sum,
                                   n => progress("downloading", 0.85 * (done += n) / total), CancellationToken.None);
                progress("installing", 0.86);
                string root = Path.GetFullPath(Game.Folder).TrimEnd('\\') + "\\";
                string self = Path.GetFullPath(Assembly.GetExecutingAssembly().Location);
                using (ZipArchive zip = ZipFile.OpenRead(temp))
                {
                    var entries = zip.Entries.Where(e => !string.IsNullOrEmpty(e.Name)).ToList();
                    for (int i = 0; i < entries.Count; ++i)
                    {
                        string target = Path.GetFullPath(Path.Combine(root, entries[i].FullName));
                        if (!target.StartsWith(root, StringComparison.OrdinalIgnoreCase))
                            continue; // never outside the game folder
                        Directory.CreateDirectory(Path.GetDirectoryName(target));
                        // A running program cannot be overwritten, but it can be renamed.
                        if (string.Equals(target, self, StringComparison.OrdinalIgnoreCase) && File.Exists(target))
                        {
                            Net.Delete(target + ".old");
                            File.Move(target, target + ".old");
                        }
                        entries[i].ExtractToFile(target, true);
                        progress("installing", 0.86 + 0.14 * (i + 1) / entries.Count);
                    }
                }
                progress("installed", 1);
            }
            catch (UnauthorizedAccessException)
            {
                throw new BridgeError("write_denied");
            }
            catch (IOException e)
            {
                throw new BridgeError("write_failed", e.Message);
            }
            finally
            {
                Net.Delete(temp);
            }
        }

        // What an earlier self-update left behind.
        public static void CleanUp()
        {
            Net.Delete(Assembly.GetExecutingAssembly().Location + ".old");
        }
    }
}
