using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;

namespace Requiem.Launcher
{
    // The HD texture pack: a GitHub release of its own, tagged "textures-<n>" and marked as a
    // pre-release so that it is never the "latest" Requiem release. Its files are ZIP parts,
    // "requiem-textures-<k>of<n>.zip", each holding "<hash>.dds" files and nothing else; their
    // SHA-256 are in the notes, as for Requiem's own files (tools/publish_textures.py).
    //
    // Parts are installed one by one and remembered in Requiem\textures\pack.ini, so that an
    // interrupted download resumes where it stopped.
    internal static class TexturePack
    {
        private static readonly Regex PART = new Regex(@"^requiem-textures-(\d+)of(\d+)\.zip$");
        private static readonly Regex TEXTURE = new Regex(@"^[0-9a-f]{16}\.dds$");

        private sealed class Part
        {
            public string Name, Url, Sum;
            public long Size;
        }

        private static string s_tag;
        private static List<Part> s_parts;
        private static CancellationTokenSource s_cancel;

        private static string Folder => Path.Combine(Game.RequiemFolder, "textures", "replace");
        private static string Record => Path.Combine(Game.RequiemFolder, "textures", "pack.ini");

        public static async Task<Dictionary<string, object>> Latest()
        {
            var answer = new Dictionary<string, object>();
            object[] releases;
            try
            {
                releases = await Net.Json(Net.API + "/releases?per_page=50") as object[];
            }
            catch (BridgeError e)
            {
                answer["error"] = e.Message;
                return answer;
            }
            Dictionary<string, object> release = (releases ?? new object[0]).OfType<Dictionary<string, object>>()
                .Where(r => (r["tag_name"] as string ?? "").StartsWith("textures-") && !(r["draft"] is bool d && d))
                .OrderByDescending(r => r["published_at"] as string ?? "").FirstOrDefault();
            if (release == null)
            {
                answer["error"] = "no_pack";
                return answer;
            }
            string notes = release["body"] as string ?? "";
            var parts = new List<Part>();
            foreach (var asset in Net.Assets(release))
                if (PART.IsMatch(asset.Key))
                    parts.Add(new Part { Name = asset.Key, Url = asset.Value.url, Size = asset.Value.size, Sum = Net.Checksum(notes, asset.Key) });
            parts = parts.OrderBy(p => int.Parse(PART.Match(p.Name).Groups[1].Value)).ToList();
            int expected = parts.Count == 0 ? 0 : int.Parse(PART.Match(parts[0].Name).Groups[2].Value);
            if (parts.Count == 0 || parts.Count != expected || parts.Any(p => p.Sum == null))
            {
                answer["error"] = "no_pack";
                return answer;
            }
            s_tag = release["tag_name"] as string;
            s_parts = parts;
            answer["tag"] = s_tag;
            answer["size"] = parts.Sum(p => p.Size);
            answer["parts"] = parts.Count;
            answer["date"] = release["published_at"] as string ?? "";
            return answer;
        }

        // The pack in place: its tag and the parts already installed.
        public static (string tag, HashSet<string> done) Installed()
        {
            var done = new HashSet<string>();
            string tag = null;
            try
            {
                if (Game.Folder != null && File.Exists(Record))
                    foreach (string line in File.ReadAllLines(Record))
                    {
                        if (line.StartsWith("tag="))
                            tag = line.Substring(4).Trim();
                        else if (line.StartsWith("part="))
                            done.Add(line.Substring(5).Trim());
                    }
            }
            catch (Exception)
            {
            }
            return (tag, done);
        }

        // For the page: which pack is in place and how many of its parts.
        public static Dictionary<string, object> State()
        {
            var (tag, done) = Installed();
            return new Dictionary<string, object> { ["tag"] = tag ?? "", ["parts"] = done.Count, ["busy"] = s_cancel != null };
        }

        public static void Cancel()
        {
            s_cancel?.Cancel();
        }

        public static async Task Install(Action<string, double> progress)
        {
            if (s_parts == null)
            {
                var latest = await Latest();
                if (latest.ContainsKey("error"))
                    throw new BridgeError((string)latest["error"]);
            }
            if (Game.Folder == null)
                throw new BridgeError("game_not_found");
            if (Game.Running())
                throw new BridgeError("close_game");
            if (s_cancel != null)
                throw new BridgeError("busy");

            var (tag, done) = Installed();
            if (tag != s_tag)
                done.Clear(); // another pack: every part again (identical files are overwritten)
            Directory.CreateDirectory(Folder);
            WriteRecord(s_tag, done);

            long total = Math.Max(1, s_parts.Sum(p => p.Size));
            long received = s_parts.Where(p => done.Contains(p.Name)).Sum(p => p.Size);
            s_cancel = new CancellationTokenSource();
            try
            {
                foreach (Part part in s_parts)
                {
                    if (done.Contains(part.Name))
                        continue;
                    string temp = Net.TempFile(".zip");
                    try
                    {
                        await Net.Download(part.Url, temp, part.Sum,
                                           n => progress("downloading", 0.97 * (received += n) / total), s_cancel.Token);
                        progress("unpacking", 0.97 * received / total);
                        await Task.Run(() => Unpack(temp), s_cancel.Token);
                    }
                    finally
                    {
                        Net.Delete(temp);
                    }
                    done.Add(part.Name);
                    WriteRecord(s_tag, done);
                }
                progress("installed", 1);
            }
            catch (OperationCanceledException)
            {
                throw new BridgeError("cancelled");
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
                s_cancel.Dispose();
                s_cancel = null;
            }
        }

        // Only "<16 hex digits>.dds" at the root of the archive, written to textures\replace.
        private static void Unpack(string zipPath)
        {
            using (ZipArchive zip = ZipFile.OpenRead(zipPath))
                foreach (ZipArchiveEntry entry in zip.Entries)
                    if (entry.FullName == entry.Name && TEXTURE.IsMatch(entry.Name))
                        entry.ExtractToFile(Path.Combine(Folder, entry.Name), true);
        }

        private static void WriteRecord(string tag, HashSet<string> done)
        {
            File.WriteAllLines(Record, new[] { "tag=" + tag }.Concat(done.OrderBy(n => n).Select(n => "part=" + n)));
        }
    }
}
