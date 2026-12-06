using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;

namespace Requiem.Launcher.Hd
{
    // The generator from a command line, for development and checks:
    //
    //   Requiem.exe --hd scan [game folder]     every texture of the game, checked against the dump
    //   Requiem.exe --hd download [game folder] the published pack, downloaded and put in place
    //   Requiem.exe --hd check [game folder]    how many textures are still to make (exit code 3 if any)
    //
    // Requiem.exe is a window program: its output reaches a console only when it is redirected
    // (a pipe or a file), or through the console of the shell that started it.
    internal static class Cli
    {
        [DllImport("kernel32.dll")]
        private static extern bool AttachConsole(int process);

        public static int Run(string[] args)
        {
            AttachConsole(-1);
            string command = args.Length > 1 ? args[1] : "";
            var options = new Generator.Options();
            string folder = null;
            for (int i = 2; i < args.Length; ++i)
                switch (args[i])
                {
                    case "--esrgan": Esrgan.Folder = args[++i]; break;
                    case "--force": options.Force = true; break;
                    case "--no-pause": options.PauseWhileGameRuns = false; break;
                    case "--limit": options.Limit = int.Parse(args[++i]); break;
                    case "--max": options.Max = int.Parse(args[++i]); break;
                    case "--only":
                        options.Only = new HashSet<ulong>(args[++i].Split(',').Select(h => Convert.ToUInt64(h, 16)));
                        break;
                    default: folder = args[i]; break;
                }
            folder = folder ?? DefaultFolder();
            try
            {
                switch (command)
                {
                    case "scan":
                        return Scan(folder);
                    case "generate":
                        return Generate(folder, options);
                    case "check":
                        {
                            var (all, todo) = Generator.Plan(folder, options, Manifest.Load(Generator.ManifestPath(folder)));
                            Console.WriteLine("total {0} todo {1}", all.Count, todo.Count);
                            return todo.Count > 0 ? 3 : 0;
                        }
                    case "download":
                        {
                            var end = HdTextures.Download(e =>
                            {
                                if (e["stage"] as string != "downloading" || e.ContainsKey("received") &&
                                    Convert.ToInt64(e["received"]) % (64L << 20) < (1L << 20))
                                    Console.WriteLine("{0} {1:P0}", e["stage"], e["value"]);
                            }, folder).GetAwaiter().GetResult();
                            Console.WriteLine("unpacked {0} textures from {1}", end["unpacked"], end["tag"]);
                            return 0;
                        }
                    default:
                        Console.WriteLine("Requiem.exe --hd scan|generate|download|check [--esrgan <folder>] [--only <hash,...>] [--force] " +
                                          "[--max <px>] [--no-pause] [game folder]");
                        return 2;
                }
            }
            catch (Exception e)
            {
                Console.WriteLine("failed: " + e);
                return 1;
            }
        }

        private static string DefaultFolder()
        {
            Game.Locate();
            return Game.Folder;
        }

        private static int Generate(string folder, Generator.Options options)
        {
            if (!Esrgan.Installed)
            {
                Console.WriteLine("Real-ESRGAN: downloading " + Esrgan.URL);
                Esrgan.Install(null, System.Threading.CancellationToken.None).GetAwaiter().GetResult();
            }
            DateTime said = DateTime.MinValue;
            string lastStage = null;
            Generator.Status end = Generator.Run(folder, options, s =>
            {
                lock (Console.Out)
                {
                    if (s.Stage == lastStage && (DateTime.Now - said).TotalSeconds < 5 && s.Done < s.Total)
                        return;
                    said = DateTime.Now;
                    lastStage = s.Stage;
                    Console.WriteLine($"[{s.Seconds,6:0}s] {s.Stage} {s.Done}/{s.Total} (ESRGAN {s.Upscaled}, plain {s.Plain}, " +
                                      $"failed {s.Failed}) left {(s.Remaining < 0 ? "?" : s.Remaining.ToString("0") + "s")} {s.Current}");
                }
            }, System.Threading.CancellationToken.None).GetAwaiter().GetResult();
            Console.WriteLine($"done: {end.Done}/{end.Total} in {end.Seconds:0} s (ESRGAN {end.Upscaled}, plain {end.Plain}, kept plain {end.Kept}, failed {end.Failed})");
            foreach (string lost in end.Lost)
                Console.WriteLine("  Real-ESRGAN failed: " + lost);
            return 0;
        }

        private static int Scan(string folder)
        {
            var clock = System.Diagnostics.Stopwatch.StartNew();
            List<GameTexture> textures = GameTextures.Scan(folder);
            Console.WriteLine($"{textures.Count} textures in {clock.Elapsed.TotalSeconds:0.0} s");
            foreach (var group in textures.GroupBy(t => t.Format).OrderBy(g => g.Key.ToString()))
                Console.WriteLine($"  {group.Key}: {group.Count()}");
            string dump = Path.Combine(folder, "Requiem", "textures", "dump");
            if (Directory.Exists(dump))
            {
                var known = new HashSet<string>(textures.Select(t => t.FileName));
                string[] dumped = Directory.GetFiles(dump, "*.dds").Select(Path.GetFileName).ToArray();
                string[] missing = dumped.Where(f => !known.Contains(f)).ToArray();
                Console.WriteLine($"dump: {dumped.Length - missing.Length} of {dumped.Length} found");
                foreach (string file in missing)
                {
                    byte[] header = new byte[128];
                    using (var stream = File.OpenRead(Path.Combine(dump, file)))
                        stream.Read(header, 0, header.Length);
                    int height = BitConverter.ToInt32(header, 12), width = BitConverter.ToInt32(header, 16);
                    int bits = BitConverter.ToInt32(header, 88);
                    string four = (BitConverter.ToInt32(header, 80) & 4) != 0
                        ? System.Text.Encoding.ASCII.GetString(header, 84, 4) : bits + " bits";
                    Console.WriteLine($"  not found: {file} {width}x{height} {four}");
                }
            }
            return 0;
        }
    }
}
