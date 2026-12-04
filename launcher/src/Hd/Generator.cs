using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;

namespace Requiem.Launcher.Hd
{
    // Makes the HD replacements on the player's own computer: every texture of the game is read
    // from its scene archives (GameTextures), enlarged by Real-ESRGAN on the graphics card
    // (Esrgan), finished and compressed on the processor (Finish, Bc), and written to
    // Requiem\textures\replace\<hash>.dds, where Requiem picks it up at the next start.
    //
    // While Real-ESRGAN works on one batch, the next is prepared and the previous one finished:
    // the graphics card is never waiting. The processor is used by a few threads only, below
    // normal priority, so that the computer stays usable.
    //
    // What has been made is written in Requiem\textures\generated.txt, one line per texture:
    // its hash, its kind and the recipe it was made with (Recipe.Of). A texture is made again
    // only when its file is missing or its recipe has changed: an update that touches the normal
    // maps redoes the normal maps and nothing else, and an interrupted run resumes where it
    // stopped.
    internal static class Generator
    {
        // Version of Finish.Classify: raising it sorts every texture again (and redoes those
        // whose kind changes).
        public const int CLASSIFY = 1;
        public const int MAX = 2048;
        private const int BATCH = 48;
        private const int MIN_SIDE = 16, MIN_SIZE = 32;

        public sealed class Options
        {
            public int Max = MAX;
            public bool PauseWhileGameRuns = true;
            public HashSet<ulong> Only;  // these textures only (development)
            public bool Force;            // even those up to date (development)
            public int Limit;             // the first ones only (development)
        }

        public sealed class Status
        {
            public string Stage = "";  // scanning, esrgan, generating, paused, done
            public int Done, Total, Upscaled, Plain, Failed;
            public int Kept; // Real-ESRGAN's picture did not follow the original: plain enlargement, for good
            public readonly List<string> Lost = new List<string>(); // no picture from Real-ESRGAN: made again next time
            public double Seconds, Remaining = -1;
            public string Current = "";
        }

        private sealed class Item
        {
            public GameTexture Texture;
            public Picture Rgba;
            public Kind Kind;
            public string Recipe;
            public int Margin;
        }

        private sealed class Batch
        {
            public string In, Out;
            public List<Item> Items = new List<Item>();
            public List<Item> Upscaled => Items.Where(i => Recipe.UsesEsrgan(i.Kind)).ToList();
        }

        public static string Root(string game) => Path.Combine(game, "Requiem", "textures");
        public static string Replace(string game) => Path.Combine(Root(game), "replace");
        public static string ManifestPath(string game) => Path.Combine(Root(game), "generated.txt");
        private static string Work => Path.Combine(Paths.Data, "hd-work");

        // ------------------------------------------------------------ what is to be done

        // The textures worth enlarging, and among them those whose replacement is missing or
        // out of date.
        public static (List<GameTexture> all, List<GameTexture> todo) Plan(string game, Options options, Manifest manifest)
        {
            List<GameTexture> all = GameTextures.Scan(game)
                .Where(t => Math.Max(t.Width, t.Height) >= MIN_SIZE && Math.Min(t.Width, t.Height) >= MIN_SIDE)
                .Where(t => options.Only == null || options.Only.Contains(t.Hash))
                .ToList();
            string replace = Replace(game);
            List<GameTexture> todo = all.Where(t => options.Force || !manifest.UpToDate(t.Hash, options.Max, replace)).ToList();
            if (options.Limit > 0)
                todo = todo.Take(options.Limit).ToList();
            return (all, todo);
        }

        // ------------------------------------------------------------ the run

        public static async Task<Status> Run(string game, Options options, Action<Status> report, CancellationToken cancel)
        {
            var status = new Status { Stage = "scanning" };
            report(status);
            var clock = Stopwatch.StartNew();
            Directory.CreateDirectory(Replace(game));
            var manifest = Manifest.Load(ManifestPath(game));
            var (all, todo) = await Task.Run(() => Plan(game, options, manifest), cancel);
            status.Total = todo.Count;
            report(status);
            if (todo.Count == 0)
            {
                status.Stage = "done";
                report(status);
                return status;
            }

            Process self = Process.GetCurrentProcess();
            ProcessPriorityClass priority = self.PriorityClass;
            self.PriorityClass = ProcessPriorityClass.BelowNormal;
            int workers = Math.Max(1, Math.Min(4, Environment.ProcessorCount / 4));
            var slots = new SemaphoreSlim(workers);
            string run = Path.Combine(Work, DateTime.Now.ToString("yyyyMMdd-HHmmss"));
            Directory.CreateDirectory(run);
            int tile = 512;
            var finishing = new List<Task>();
            var reader = new TexReader();
            try
            {
                // batches of the same .TEX file, so that each one is read once
                List<List<GameTexture>> batches = todo
                    .GroupBy(t => t.Archive + "|" + t.Entry)
                    .SelectMany(g => g.OrderBy(t => t.Offset).Select((t, i) => (t, i)).GroupBy(x => x.i / BATCH)
                        .Select(b => b.Select(x => x.t).ToList()))
                    .ToList();
                int number = 0;
                Task<Batch> Prepared(List<GameTexture> list) =>
                    Task.Run(() => Prepare(reader, list, run, ++number, manifest, options, game), cancel);
                Task<Batch> next = Prepared(batches[0]);
                var pending = new Queue<Task>();
                for (int b = 0; b < batches.Count; ++b)
                {
                    Batch batch = await next;
                    next = b + 1 < batches.Count ? Prepared(batches[b + 1]) : null;
                    lock (status)
                        status.Done += batches[b].Count - batch.Items.Count; // found up to date once sorted
                    while (options.PauseWhileGameRuns && Game.Running())
                    {
                        status.Stage = "paused";
                        report(status);
                        await Task.Delay(2000, cancel);
                    }
                    status.Stage = "generating";
                    status.Current = batch.Items.FirstOrDefault()?.Texture.Name ?? "";
                    report(status);

                    List<Item> wanted = batch.Upscaled;
                    if (wanted.Count > 0)
                    {
                        int code = await Esrgan.Run(batch.In, batch.Out, tile, name => { }, cancel);
                        if (code != 0 && tile != 0 && !Directory.EnumerateFiles(batch.Out).Any())
                        {
                            tile = 0; // the card refused the tile size: let Real-ESRGAN choose
                            await Esrgan.Run(batch.In, batch.Out, tile, name => { }, cancel);
                        }
                    }

                    // The processor finishes this batch while the graphics card moves to the next
                    // one; never more than two batches behind, to bound the memory held.
                    int retryTile = tile;
                    pending.Enqueue(Task.Run(() => FinishBatch(game, batch, wanted, retryTile, options, manifest, slots,
                                                               status, clock, report, cancel), cancel));
                    while (pending.Count > 2)
                        await pending.Dequeue();
                    cancel.ThrowIfCancellationRequested();
                }
                while (pending.Count > 0)
                    await pending.Dequeue();
                manifest.Compact();
                status.Stage = "done";
                status.Seconds = clock.Elapsed.TotalSeconds;
                status.Remaining = 0;
                report(status);
                return status;
            }
            finally
            {
                try
                {
                    self.PriorityClass = priority;
                }
                catch (Exception)
                {
                }
                TryDelete(run);
            }
        }

        // ------------------------------------------------------------ steps

        // Every replacement of the batch written, a few at a time. Real-ESRGAN's pictures are read
        // only when their turn comes (a batch of 512-pixel textures held whole as floats took
        // gigabytes); those it failed on are tried once more at the end.
        private static async Task FinishBatch(string game, Batch batch, List<Item> wanted, int tile, Options options,
                                              Manifest manifest, SemaphoreSlim slots, Status status, Stopwatch clock,
                                              Action<Status> report, CancellationToken cancel)
        {
            try
            {
                var esrgan = new HashSet<Item>(wanted);
                var failed = new ConcurrentBag<Item>();
                await WriteAll(game, batch, batch.Items, esrgan, failed, options, manifest, slots, status, clock, report, cancel);
                if (failed.IsEmpty)
                    return;
                // Real-ESRGAN sometimes writes a black picture without an error
                var retried = new Batch { In = batch.In + "-retry", Out = batch.Out + "-retry", Items = failed.ToList() };
                Directory.CreateDirectory(retried.In);
                Directory.CreateDirectory(retried.Out);
                foreach (Item item in retried.Items)
                    foreach (string file in Inputs(batch, item))
                        File.Copy(file, Path.Combine(retried.In, Path.GetFileName(file)), true);
                await Esrgan.Run(retried.In, retried.Out, tile, name => { }, cancel);
                await WriteAll(game, retried, retried.Items, esrgan, null, options, manifest, slots, status, clock, report,
                               cancel);
            }
            finally
            {
                Clean(batch);
            }
        }

        // Writes "items". Those whose Real-ESRGAN picture is missing or wrong go to "failed" when
        // it is given (to be tried again), else are written from a plain enlargement and counted.
        private static Task WriteAll(string game, Batch batch, List<Item> items, HashSet<Item> esrgan,
                                     ConcurrentBag<Item> failed, Options options, Manifest manifest, SemaphoreSlim slots,
                                     Status status, Stopwatch clock, Action<Status> report, CancellationToken cancel)
        {
            var jobs = new List<Task>();
            foreach (Item item in items)
                jobs.Add(Task.Run(async () =>
                {
                    await slots.WaitAsync(cancel);
                    bool kept = false;
                    try
                    {
                        Picture colour = null, alpha = null;
                        bool record = true;
                        if (esrgan.Contains(item))
                        {
                            string stem = item.Texture.Hash.ToString("x16");
                            colour = Load(Path.Combine(batch.Out, stem + ".png"), false, item, item.Rgba.Rgb(), out bool made);
                            if (Recipe.AlphaThroughEsrgan(item.Kind) && made)
                            {
                                alpha = Load(Path.Combine(batch.Out, stem + ".a.png"), true, item, item.Rgba.Channel(3), out made);
                                if (alpha == null)
                                    colour = null;
                            }
                            if (colour == null)
                            {
                                if (failed != null)
                                {
                                    failed.Add(item); // tried once more: a black picture can be a hiccup
                                    kept = true;
                                    return;
                                }
                                if (made)
                                {
                                    // Real-ESRGAN gave the same unfaithful picture twice (a fine weave, a
                                    // nearly black texture crushed to black, some normal maps): it would
                                    // give it again, so the plain enlargement is this recipe's answer
                                    lock (status)
                                        ++status.Kept;
                                }
                                else
                                {
                                    // no picture at all: made again next time
                                    record = false;
                                    lock (status)
                                    {
                                        ++status.Failed;
                                        status.Lost.Add(item.Texture.FileName + " " + item.Texture.Name);
                                    }
                                }
                            }
                        }
                        Write(game, item, colour, alpha, options.Max, record ? manifest : null);
                        lock (status)
                        {
                            ++status.Done;
                            if (colour != null)
                                ++status.Upscaled;
                            else
                                ++status.Plain;
                            status.Seconds = clock.Elapsed.TotalSeconds;
                            status.Remaining = status.Seconds / Math.Max(1, status.Done) * (status.Total - status.Done);
                        }
                        report(status);
                    }
                    finally
                    {
                        if (!kept)
                            item.Rgba = null;
                        slots.Release();
                    }
                }, cancel));
            return Task.WhenAll(jobs);
        }

        // Reads, sorts and writes for Real-ESRGAN one batch of textures of the same .TEX file.
        private static Batch Prepare(TexReader reader, List<GameTexture> textures, string run, int number,
                                     Manifest manifest, Options options, string game)
        {
            var batch = new Batch
            {
                In = Path.Combine(run, number.ToString("D4") + "-in"),
                Out = Path.Combine(run, number.ToString("D4") + "-out"),
            };
            Directory.CreateDirectory(batch.In);
            Directory.CreateDirectory(batch.Out);
            byte[] tex = reader.Get(textures[0].Archive, textures[0].Entry);
            string replace = Replace(game);
            foreach (GameTexture texture in textures)
            {
                GameTextures.Describe(tex, texture.Offset, out byte[] pixels);
                Picture rgba = Picture.Decode(texture.Format, texture.Width, texture.Height, pixels);
                Kind kind = Finish.Classify(texture.Format, rgba);
                string recipe = Recipe.Of(texture.Hash, kind, options.Max);
                if (!options.Force && manifest.Same(texture.Hash, kind, recipe) &&
                    File.Exists(Path.Combine(replace, texture.FileName)))
                {
                    manifest.Record(texture.Hash, kind, recipe); // sorted again, and unchanged
                    continue;
                }
                var item = new Item { Texture = texture, Rgba = rgba, Kind = kind, Recipe = recipe, Margin = Finish.Margin(rgba) };
                batch.Items.Add(item);
                if (!Recipe.UsesEsrgan(kind))
                    continue;
                string stem = texture.Hash.ToString("x16");
                rgba.Rgb().WrapPad(item.Margin).SavePng(Path.Combine(batch.In, stem + ".png"));
                if (Recipe.AlphaThroughEsrgan(kind))
                    rgba.Channel(3).WrapPad(item.Margin).SavePng(Path.Combine(batch.In, stem + ".a.png"));
            }
            return batch;
        }

        private static IEnumerable<string> Inputs(Batch batch, Item item)
        {
            string stem = item.Texture.Hash.ToString("x16");
            yield return Path.Combine(batch.In, stem + ".png");
            if (Recipe.AlphaThroughEsrgan(item.Kind))
                yield return Path.Combine(batch.In, stem + ".a.png");
        }

        // Real-ESRGAN's picture, padding removed, or null if it is missing, the wrong size, or does
        // not follow the original. "made": the picture was there, of the right size.
        private static Picture Load(string path, bool grey, Item item, Picture original, out bool made)
        {
            made = false;
            if (!File.Exists(path))
                return null;
            Picture enlarged;
            try
            {
                enlarged = Picture.LoadPng(path, grey);
            }
            catch (Exception)
            {
                return null;
            }
            int m = item.Margin * Finish.SCALE;
            int w = item.Rgba.Width * Finish.SCALE, h = item.Rgba.Height * Finish.SCALE;
            if (enlarged.Width != w + 2 * m || enlarged.Height != h + 2 * m)
            {
                if (Environment.GetEnvironmentVariable("REQUIEM_HD_DEBUG") != null)
                    Console.WriteLine($"  {Path.GetFileName(path)}: {enlarged.Width}x{enlarged.Height}, expected {w + 2 * m}x{h + 2 * m}");
                return null;
            }
            made = true;
            enlarged = enlarged.Crop(m, m, w, h);
            // Brought back to the original's size, it must draw the same shapes. Not the same
            // pixels: Real-ESRGAN wipes grain on purpose, and a salt-and-pepper metal came out
            // 30 levels darker while perfectly right (Finish puts the original's colours back).
            // What is refused is a black, empty or shifted picture: one that does not follow the
            // original once both are blurred.
            Picture small = enlarged.Shrink(original.Width, original.Height).Blur(1.5f);
            Picture reference = original.Blur(1.5f);
            for (int c = 0; c < original.Channels; ++c)
            {
                float[] a = reference.Planes[c], b = small.Planes[c];
                double ma = 0, mb = 0;
                for (int i = 0; i < a.Length; ++i)
                {
                    ma += a[i];
                    mb += b[i];
                }
                ma /= a.Length;
                mb /= a.Length;
                double va = 0, vb = 0, cov = 0;
                for (int i = 0; i < a.Length; ++i)
                {
                    double da = a[i] - ma, db = b[i] - mb;
                    va += da * da;
                    vb += db * db;
                    cov += da * db;
                }
                double sa = Math.Sqrt(va / a.Length), sb = Math.Sqrt(vb / a.Length);
                // a plain channel has no shape to follow: its level must be kept
                bool wrong = sa < 2 ? Math.Abs(ma - mb) >= 24 : cov / a.Length / (sa * sb + 1e-6) < 0.6;
                if (wrong)
                {
                    if (Environment.GetEnvironmentVariable("REQUIEM_HD_DEBUG") != null)
                        Console.WriteLine($"  {Path.GetFileName(path)}: channel {c}, means {ma:0} / {mb:0}, " +
                                          $"correlation {cov / a.Length / (sa * sb + 1e-6):0.00}");
                    return null;
                }
            }
            return enlarged;
        }

        private static void Write(string game, Item item, Picture colour, Picture alpha, int max, Manifest manifest)
        {
            byte[] dds = Finish.Make(item.Kind, item.Rgba, colour, alpha, max, 1, item.Texture.Hash);
            string path = Path.Combine(Replace(game), item.Texture.FileName);
            string temp = path + ".tmp";
            File.WriteAllBytes(temp, dds);
            if (File.Exists(path))
                File.Delete(path);
            File.Move(temp, path);
            manifest?.Record(item.Texture.Hash, item.Kind, item.Recipe);
        }

        private static void Clean(Batch batch)
        {
            TryDelete(batch.In);
            TryDelete(batch.Out);
            TryDelete(batch.In + "-retry");
            TryDelete(batch.Out + "-retry");
        }

        private static void TryDelete(string folder)
        {
            if (Environment.GetEnvironmentVariable("REQUIEM_HD_DEBUG") != null)
                return; // kept to be looked at
            try
            {
                if (Directory.Exists(folder))
                    Directory.Delete(folder, true);
            }
            catch (Exception)
            {
            }
        }

        // The last .TEX file read, kept while its batches are prepared (they come in order).
        private sealed class TexReader
        {
            private string m_key;
            private byte[] m_tex;

            public byte[] Get(string archive, string entry)
            {
                string key = archive + "|" + entry;
                if (key != m_key)
                {
                    m_tex = null;
                    using (ZipArchive zip = ZipFile.OpenRead(archive))
                        m_tex = GameTextures.Read(zip.GetEntry(entry));
                    m_key = key;
                }
                return m_tex;
            }
        }
    }

    // Requiem\textures\generated.txt: "<hash> <kind> <recipe>" per line, the last line of a hash
    // winning. The first line names the version of the sorting (Generator.CLASSIFY); the kinds
    // found by an older one are kept, marked "?", until each texture has been sorted again.
    internal sealed class Manifest
    {
        private struct Entry
        {
            public Kind Kind;
            public string Recipe;
            public bool Sorted; // by the current Finish.Classify
        }

        private readonly string m_path;
        private readonly Dictionary<ulong, Entry> m_entries = new Dictionary<ulong, Entry>();
        private readonly object m_lock = new object();
        private bool m_written; // the file on disk has the current header

        private Manifest(string path)
        {
            m_path = path;
        }

        public int Count => m_entries.Count;

        private static string Header => "requiem-hd classify=" + Generator.CLASSIFY;

        public static Manifest Load(string path)
        {
            var manifest = new Manifest(path);
            if (!File.Exists(path))
                return manifest;
            string[] lines = File.ReadAllLines(path);
            bool current = lines.Length > 0 && lines[0] == Header;
            manifest.m_written = current;
            foreach (string line in lines.Skip(1))
            {
                string[] parts = line.Split(' ');
                if (parts.Length != 3 || !ulong.TryParse(parts[0], System.Globalization.NumberStyles.HexNumber, null, out ulong hash))
                    continue;
                bool sorted = current && !parts[1].StartsWith("?");
                if (Enum.TryParse(parts[1].TrimStart('?'), true, out Kind kind))
                    manifest.m_entries[hash] = new Entry { Kind = kind, Recipe = parts[2], Sorted = sorted };
            }
            return manifest;
        }

        // Up to date without looking at the picture: sorted by the current rules, same recipe,
        // file present.
        public bool UpToDate(ulong hash, int max, string replace)
        {
            lock (m_lock)
                return m_entries.TryGetValue(hash, out Entry entry) && entry.Sorted &&
                       entry.Recipe == Recipe.Of(hash, entry.Kind, max) &&
                       File.Exists(Path.Combine(replace, hash.ToString("x16") + ".dds"));
        }

        // Made with this kind and this recipe already (whatever sorted it).
        public bool Same(ulong hash, Kind kind, string recipe)
        {
            lock (m_lock)
                return m_entries.TryGetValue(hash, out Entry entry) && entry.Kind == kind && entry.Recipe == recipe;
        }

        public void Record(ulong hash, Kind kind, string recipe)
        {
            lock (m_lock)
            {
                m_entries[hash] = new Entry { Kind = kind, Recipe = recipe, Sorted = true };
                if (!m_written)
                    WriteAll();
                else
                    File.AppendAllText(m_path, Line(hash, m_entries[hash]) + "\n");
            }
        }

        public void Compact()
        {
            lock (m_lock)
                WriteAll();
        }

        private void WriteAll()
        {
            Directory.CreateDirectory(Path.GetDirectoryName(m_path));
            string temp = m_path + ".tmp";
            File.WriteAllLines(temp, new[] { Header }.Concat(m_entries.OrderBy(e => e.Key).Select(e => Line(e.Key, e.Value))));
            if (File.Exists(m_path))
                File.Delete(m_path);
            File.Move(temp, m_path);
            m_written = true;
        }

        private static string Line(ulong hash, Entry entry) =>
            hash.ToString("x16") + " " + (entry.Sorted ? "" : "?") + entry.Kind.ToString().ToLowerInvariant() + " " + entry.Recipe;
    }
}
