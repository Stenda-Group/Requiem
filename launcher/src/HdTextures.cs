using System;
using System.Collections.Generic;
using System.IO;
using System.Threading;
using System.Threading.Tasks;
using Requiem.Launcher.Hd;

namespace Requiem.Launcher
{
    // The HD textures, as the page sees them: they are made on this computer (Hd\Generator.cs),
    // never downloaded. The game's textures belong to their publisher; an enlarged copy of them
    // is not ours to hand out, so each player makes their own from the game they own.
    //
    // A run can be stopped at any time (or the launcher closed): the next one resumes where it
    // stopped, and after an update of Requiem only the textures whose recipe changed are made
    // again.
    internal static class HdTextures
    {
        private static CancellationTokenSource s_cancel;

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
            var (all, todo) = await Task.Run(() =>
                Generator.Plan(game, new Generator.Options(), Manifest.Load(Generator.ManifestPath(game))));
            return new Dictionary<string, object> { ["total"] = all.Count, ["todo"] = todo.Count };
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

        private static Dictionary<string, object> Event(string stage, double value)
        {
            return new Dictionary<string, object> { ["event"] = "progress", ["task"] = "hd", ["stage"] = stage, ["value"] = value };
        }
    }
}
