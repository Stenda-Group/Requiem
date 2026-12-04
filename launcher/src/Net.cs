using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;

namespace Requiem.Launcher
{
    // GitHub, downloads and checksums, shared by Requiem's releases and the HD texture pack.
    internal static class Net
    {
        public const string REPO = "Stenda-Group/Requiem";
        public const string API = "https://api.github.com/repos/" + REPO;
        public const string FILES = "https://github.com/" + REPO + "/";

        private static readonly HttpClient Http = MakeClient();

        private static HttpClient MakeClient()
        {
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            var client = new HttpClient { Timeout = Timeout.InfiniteTimeSpan };
            client.DefaultRequestHeaders.UserAgent.ParseAdd("Requiem-Launcher/" + Releases.LauncherVersion);
            return client;
        }

        // A JSON document from GitHub's API, or a BridgeError.
        public static async Task<object> Json(string url)
        {
            using (var cts = new CancellationTokenSource(TimeSpan.FromSeconds(20)))
            {
                HttpResponseMessage response;
                try
                {
                    response = await Http.GetAsync(url, cts.Token);
                }
                catch (Exception)
                {
                    throw new BridgeError("github_unreachable");
                }
                if (response.StatusCode == HttpStatusCode.NotFound)
                    throw new BridgeError("no_release");
                if (!response.IsSuccessStatusCode)
                    throw new BridgeError("github_unreachable");
                return new JavaScriptSerializer { MaxJsonLength = int.MaxValue }
                    .DeserializeObject(await response.Content.ReadAsStringAsync());
            }
        }

        // The SHA-256 written next to a file's name in release notes, as tools/publish.py writes it.
        public static string Checksum(string notes, string file)
        {
            int at = (notes ?? "").IndexOf("`" + file + "`", StringComparison.Ordinal);
            if (at < 0)
                return null;
            Match m = Regex.Match(notes.Substring(at, Math.Min(200, notes.Length - at)), "SHA-256 `([0-9a-f]{64})`");
            return m.Success ? m.Groups[1].Value : null;
        }

        // The release's assets published by the repository itself: name -> (url, size).
        public static Dictionary<string, (string url, long size)> Assets(Dictionary<string, object> release)
        {
            var assets = new Dictionary<string, (string, long)>();
            if (release != null && release.TryGetValue("assets", out object list) && list is object[] items)
                foreach (Dictionary<string, object> asset in items.OfType<Dictionary<string, object>>())
                {
                    string url = asset["browser_download_url"] as string ?? "";
                    if (url.StartsWith(FILES))
                        assets[asset["name"] as string ?? ""] = (url, Convert.ToInt64(asset["size"]));
                }
            return assets;
        }

        // Downloads to a file, reporting the bytes received; the checksum is checked at the end.
        public static async Task Download(string url, string path, string sha256, Action<long> received, CancellationToken cancel)
        {
            HttpResponseMessage response;
            try
            {
                response = await Http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, cancel);
            }
            catch (OperationCanceledException)
            {
                throw;
            }
            catch (Exception)
            {
                throw new BridgeError("download_failed");
            }
            using (response)
            {
                if (!response.IsSuccessStatusCode)
                    throw new BridgeError("download_failed", ((int)response.StatusCode).ToString());
                using (SHA256 sha = SHA256.Create())
                using (Stream source = await response.Content.ReadAsStreamAsync())
                using (FileStream target = File.Create(path))
                {
                    var buffer = new byte[1 << 17];
                    int read;
                    try
                    {
                        while ((read = await source.ReadAsync(buffer, 0, buffer.Length, cancel)) > 0)
                        {
                            sha.TransformBlock(buffer, 0, read, null, 0);
                            await target.WriteAsync(buffer, 0, read, cancel);
                            received(read);
                        }
                    }
                    catch (OperationCanceledException)
                    {
                        throw;
                    }
                    catch (IOException)
                    {
                        throw new BridgeError("download_failed");
                    }
                    sha.TransformFinalBlock(buffer, 0, 0);
                    if (string.Concat(sha.Hash.Select(b => b.ToString("x2"))) != sha256)
                        throw new BridgeError("checksum");
                }
            }
        }

        public static string TempFile(string extension)
        {
            return Path.Combine(Path.GetTempPath(), "requiem-" + Guid.NewGuid().ToString("N") + extension);
        }

        public static void Delete(string path)
        {
            try
            {
                if (File.Exists(path))
                    File.Delete(path);
            }
            catch (Exception)
            {
            }
        }
    }
}
