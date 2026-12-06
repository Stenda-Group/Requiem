using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using Requiem.Launcher.Hd;

namespace Requiem.Launcher
{
    // The HD textures, as the page sees them. Two ways to get them:
    //  - downloaded (the usual way, since 06/12/2026): a GitHub release of its own, tagged
    //    "textures-<n>" and marked as a pre-release so that it is never Requiem's "latest". Its
    //    files are zips, "requiem-hd-textures-<k>.zip", laid out as the Requiem folder
    //    (textures/replace/<hash>.dds), generated.txt in the last one; their SHA-256 are in the
    //    notes (tools/publish_textures.py). Parts are installed one by one and remembered in
    //    Requiem\textures\pack.ini: a stopped download resumes at the part it stopped in;
    //  - made on this computer (Hd\Generator.cs), when there is no pack to download or the
    //    player prefers it. A run can be stopped at any time (or the launcher closed): the next
    //    one resumes where it stopped, and after an update of Requiem only the textures whose
    //    recipe changed are made again.
    internal static class HdTextures
    {
        private static CancellationTokenSource s_cancel;

        private static readonly Regex PART = new Regex(@"^requiem-hd-textures-(\d+)\.zip$");
        private static readonly Regex TEXTURE = new Regex(@"^textures/replace/([0-9a-f]{16}\.dds)$");

        private sealed class Part
        {
            public string Name, Url, Sum;
            public long Size;
        }

        private sealed class Pack
        {
            public string Tag;
            public List<Part> Parts;
            public long Size => Parts.Sum(p => p.Size);
        }

        private static Pack s_pack;
        private static DateTime s_packRead;

        private static string Record(string game) => Path.Combine(Generator.Root(game), "pack.ini");

        // The latest texture pack on GitHub, or null (none published, GitHub unreachable): read
        // again after ten minutes.
        private static async Task<Pack> LatestPack()
        {
            if (s_pack != null && DateTime.Now - s_packRead < TimeSpan.FromMinutes(10))
                return s_pack;
            object[] releases;
            try
            {
                releases = await Net.Json(Net.API + "/releases?per_page=50") as object[];
            }
            catch (BridgeError)
            {
                return s_pack;
            }
            Dictionary<string, object> release = (releases ?? new object[0]).OfType<Dictionary<string, object>>()
                .Where(r => (r["tag_name"] as string ?? "").StartsWith("textures-") && !(r["draft"] is bool d && d))
                .OrderByDescending(r => r["published_at"] as string ?? "").FirstOrDefault();
            s_packRead = DateTime.Now;
            s_pack = null;
            if (release == null)
                return null;
            string notes = release["body"] as string ?? "";
            var parts = new List<Part>();
            foreach (var asset in Net.Assets(release))
                if (PART.IsMatch(asset.Key))
                    parts.Add(new Part { Name = asset.Key, Url = asset.Value.url, Size = asset.Value.size, Sum = Net.Checksum(notes, asset.Key) });
            parts = parts.OrderBy(p => int.Parse(PART.Match(p.Name).Groups[1].Value)).ToList();
            // a pack still being uploaded, or a part without its checksum: not offered
            if (parts.Count == 0 || parts.Any(p => p.Sum == null) ||
                parts.Select(p => int.Parse(PART.Match(p.Name).Groups[1].Value)).Max() != parts.Count)
                return null;
            s_pack = new Pack { Tag = release["tag_name"] as string, Parts = parts };
            return s_pack;
        }

        // The pack in place: its tag and the parts already installed.
        private static (string tag, HashSet<string> done) Installed(string game)
        {
            var done = new HashSet<string>();
            string tag = null;
            try
            {
                if (File.Exists(Record(game)))
                    foreach (string line in File.ReadAllLines(Record(game)))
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

        private static void WriteRecord(string game, string tag, HashSet<string> done)
        {
            File.WriteAllLines(Record(game), new[] { "tag=" + tag }.Concat(done.OrderBy(n => n).Select(n => "part=" + n)));
        }

        public static bool Busy => s_cancel != null;

        // For the page, without reading the game's archives: how many replacements are in place,
        // and whether a run is going on.
        public static Dictionary<string, object> State()
        {
            var state = new Dictionary<string, object> { ["busy"] = Busy, ["upscaler"] = Esrgan.Installed };
            if (Game.Folder != null)
                state["made"] = Game.CountFiles(Generator.Replace(Game.Folder), "*.dds");
            return state;
        }

        // How many textures the game has that are worth enlarging, and how many of them are still
        // to be made (missing, or made with an older recipe): a few seconds of reading.
        public static async Task<Dictionary<string, object>> Check()
        {
            if (Game.Folder == null)
                throw new BridgeError("game_not_found");
            string game = Game.Folder;
            Task<Pack> pack = LatestPack();
            var (all, todo) = await Task.Run(() =>
                Generator.Plan(game, new Generator.Options(), Manifest.Load(Generator.ManifestPath(game))));
            var answer = new Dictionary<string, object> { ["total"] = all.Count, ["todo"] = todo.Count };
            Pack p = await pack;
            if (p != null)
            {
                var (tag, done) = Installed(game);
                answer["pack"] = new Dictionary<string, object>
                {
                    ["tag"] = p.Tag, ["size"] = p.Size, ["parts"] = p.Parts.Count,
                    // what is left to download when a download stopped half-way
                    ["left"] = tag == p.Tag ? p.Parts.Where(x => !done.Contains(x.Name)).Sum(x => x.Size) : p.Size,
                };
            }
            return answer;
        }

        public static void Cancel()
        {
            try
            {
                s_cancel?.Cancel();
            }
            catch (ObjectDisposedException)
            {
            }
        }

        // Makes what is missing. "progress" receives the stage ("upscaler" while Real-ESRGAN is
        // fetched, "scanning", "generating", "paused" while the game runs, "done"), the share done
        // and the counts.
        public static async Task<Dictionary<string, object>> Generate(Action<Dictionary<string, object>> progress)
        {
            if (Game.Folder == null)
                throw new BridgeError("game_not_found");
            if (s_cancel != null)
                throw new BridgeError("busy");
            string game = Game.Folder;
            s_cancel = new CancellationTokenSource();
            try
            {
                if (!Esrgan.Installed)
                    await Esrgan.Install(received => progress(Event("upscaler", Math.Min(1, received / (double)Esrgan.SIZE))),
                                         s_cancel.Token);
                DateTime said = DateTime.MinValue;
                Generator.Status end = await Generator.Run(game, new Generator.Options(), s =>
                {
                    // a few events a second at most: the page does not need more
                    lock (progress)
                    {
                        bool last = s.Stage == "done" || s.Stage == "paused" || s.Done == s.Total;
                        if (!last && (DateTime.Now - said).TotalMilliseconds < 400)
                            return;
                        said = DateTime.Now;
                    }
                    var e = Event(s.Stage, s.Total == 0 ? 1 : s.Done / (double)s.Total);
                    e["done"] = s.Done;
                    e["total"] = s.Total;
                    e["remaining"] = Math.Round(s.Remaining);
                    progress(e);
                }, s_cancel.Token);
                return new Dictionary<string, object>
                {
                    ["made"] = end.Done, ["total"] = end.Total, ["failed"] = end.Failed, ["seconds"] = Math.Round(end.Seconds),
                };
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

        // Downloads the pack and puts it in place, part by part. "progress" receives the stage
        // ("downloading", "unpacking", "done") and the share done.
        // "folder": another game folder than the one found (the command line's checks).
        public static async Task<Dictionary<string, object>> Download(Action<Dictionary<string, object>> progress,
                                                                      string folder = null)
        {
            string game = folder ?? Game.Folder;
            if (game == null)
                throw new BridgeError("game_not_found");
            if (s_cancel != null)
                throw new BridgeError("busy");
            if (Game.Running())
                throw new BridgeError("close_game");
            Pack pack = await LatestPack() ?? throw new BridgeError("no_pack");
            var (tag, done) = Installed(game);
            if (tag != pack.Tag)
                done.Clear(); // another pack: every part again (identical files are overwritten)
            string replace = Generator.Replace(game);
            s_cancel = new CancellationTokenSource();
            try
            {
                Directory.CreateDirectory(replace);
                WriteRecord(game, pack.Tag, done);
                long total = Math.Max(1, pack.Size);
                long received = pack.Parts.Where(p => done.Contains(p.Name)).Sum(p => p.Size);
                DateTime said = DateTime.MinValue;
                int unpacked = 0;
                foreach (Part part in pack.Parts)
                {
                    if (done.Contains(part.Name))
                        continue;
                    string temp = Net.TempFile(".zip");
                    try
                    {
                        await Net.Download(part.Url, temp, part.Sum, n =>
                        {
                            received += n;
                            if ((DateTime.Now - said).TotalMilliseconds < 250)
                                return;
                            said = DateTime.Now;
                            var e = Event("downloading", 0.97 * received / total);
                            e["received"] = received;
                            e["size"] = total;
                            progress(e);
                        }, s_cancel.Token);
                        progress(Event("unpacking", 0.97 * received / total));
                        if (Game.Running())
                            throw new BridgeError("close_game");
                        unpacked += await Task.Run(() => Unpack(game, temp), s_cancel.Token);
                    }
                    finally
                    {
                        Net.Delete(temp);
                    }
                    done.Add(part.Name);
                    WriteRecord(game, pack.Tag, done);
                }
                progress(Event("done", 1));
                return new Dictionary<string, object> { ["unpacked"] = unpacked, ["tag"] = pack.Tag };
            }
            catch (OperationCanceledException)
            {
                throw new BridgeError("cancelled");
            }
            catch (UnauthorizedAccessException)
            {
                throw new BridgeError("write_denied");
            }
            catch (InvalidDataException)
            {
                throw new BridgeError("download_failed");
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

        // Only "textures/replace/<16 hex digits>.dds" and "textures/generated.txt": nothing else
        // of the archive is written, whatever its paths say.
        private static int Unpack(string game, string zipPath)
        {
            int count = 0;
            string replace = Generator.Replace(game);
            using (ZipArchive zip = ZipFile.OpenRead(zipPath))
                foreach (ZipArchiveEntry entry in zip.Entries)
                {
                    Match m = TEXTURE.Match(entry.FullName);
                    if (m.Success)
                    {
                        entry.ExtractToFile(Path.Combine(replace, m.Groups[1].Value), true);
                        ++count;
                    }
                    else if (entry.FullName == "textures/generated.txt")
                    {
                        // written last, through a temporary file: the manifest says what is in place
                        string manifest = Generator.ManifestPath(game);
                        entry.ExtractToFile(manifest + ".part", true);
                        File.Copy(manifest + ".part", manifest, true);
                        File.Delete(manifest + ".part");
                    }
                }
            return count;
        }

        private static Dictionary<string, object> Event(string stage, double value)
        {
            return new Dictionary<string, object> { ["event"] = "progress", ["task"] = "hd", ["stage"] = stage, ["value"] = value };
        }
    }
}
