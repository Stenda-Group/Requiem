using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Runtime.InteropServices;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

namespace Requiem.Launcher
{
    // A frameless window filled by the page (ui/). The page is served from the embedded
    // resources on https://requiem.local/, a name that exists nowhere else: the page cannot
    // load anything from the web, and nothing from the web is served as the launcher.
    internal sealed class MainForm : Form
    {
        private const string ORIGIN = "https://requiem.local/";
        private readonly WebView2 m_view = new WebView2();
        private readonly JavaScriptSerializer m_json = new JavaScriptSerializer { MaxJsonLength = int.MaxValue };
        private readonly Bridge m_bridge;

        public MainForm()
        {
            m_bridge = new Bridge(this);
            Text = "Requiem";
            FormBorderStyle = FormBorderStyle.None;
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = Color.FromArgb(10, 10, 11);
            ClientSize = Scale(new Size(1180, 720));
            MinimumSize = Scale(new Size(980, 620));
            using (Stream icon = Program.Resource("requiem.ico"))
                Icon = new Icon(icon);
            m_view.Dock = DockStyle.Fill;
            m_view.DefaultBackgroundColor = BackColor;
            Controls.Add(m_view);
            Load += async (s, e) => await Start();
        }

        private Size Scale(Size size)
        {
            using (Graphics g = CreateGraphics())
                return new Size((int)(size.Width * g.DpiX / 96f), (int)(size.Height * g.DpiY / 96f));
        }

        protected override CreateParams CreateParams
        {
            get
            {
                const int CS_DROPSHADOW = 0x20000, WS_MINIMIZEBOX = 0x20000;
                CreateParams p = base.CreateParams;
                p.ClassStyle |= CS_DROPSHADOW;
                p.Style |= WS_MINIMIZEBOX; // minimised from the taskbar too
                return p;
            }
        }

        // A generation of HD textures stops with the window (Real-ESRGAN with it): the next one
        // resumes where it stopped.
        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            HdTextures.Cancel();
            base.OnFormClosing(e);
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            int round = 2; // DWMWCP_ROUND: rounded corners on Windows 11, ignored before
            DwmSetWindowAttribute(Handle, 33, ref round, sizeof(int));
            int dark = 1; // DWMWA_USE_IMMERSIVE_DARK_MODE
            DwmSetWindowAttribute(Handle, 20, ref dark, sizeof(int));
        }

        private async System.Threading.Tasks.Task Start()
        {
            Releases.CleanUp();
            Game.Locate();
            CoreWebView2Environment environment =
                await CoreWebView2Environment.CreateAsync(null, Path.Combine(Paths.Data, "WebView2"));
            await m_view.EnsureCoreWebView2Async(environment);
            CoreWebView2 web = m_view.CoreWebView2;
            CoreWebView2Settings settings = web.Settings;
            settings.AreDevToolsEnabled = Environment.GetEnvironmentVariable("REQUIEM_LAUNCHER_DEVTOOLS") == "1";
            settings.AreDefaultContextMenusEnabled = false;
            settings.IsStatusBarEnabled = false;
            settings.IsZoomControlEnabled = false;
            settings.AreBrowserAcceleratorKeysEnabled = false;
            settings.IsPasswordAutosaveEnabled = false;
            settings.IsGeneralAutofillEnabled = false;
            settings.IsNonClientRegionSupportEnabled = true; // "app-region: drag" moves the window

            web.AddWebResourceRequestedFilter(ORIGIN + "*", CoreWebView2WebResourceContext.All);
            web.WebResourceRequested += (s, e) => Serve(environment, e);
            web.NavigationStarting += (s, e) =>
            {
                if (!e.Uri.StartsWith(ORIGIN))
                    e.Cancel = true;
            };
            web.NewWindowRequested += (s, e) =>
            {
                e.Handled = true;
                m_bridge.Handle("openUrl", new Dictionary<string, object> { ["url"] = e.Uri }).ContinueWith(t => { });
            };
            web.WebMessageReceived += OnMessage;
            string[] args = Environment.GetCommandLineArgs();
            int at = Array.IndexOf(args, "--page");
            string page = at > 0 && at + 1 < args.Length ? System.Text.RegularExpressions.Regex.Replace(args[at + 1], "[^a-z]", "") : "";
            web.Navigate(ORIGIN + "index.html" + (page.Length > 0 ? "#" + page : ""));
        }

        private static readonly Dictionary<string, string> TYPES = new Dictionary<string, string>
        {
            [".html"] = "text/html; charset=utf-8",
            [".css"] = "text/css; charset=utf-8",
            [".js"] = "text/javascript; charset=utf-8",
            [".svg"] = "image/svg+xml",
            [".png"] = "image/png",
            [".woff2"] = "font/woff2",
        };

        private static void Serve(CoreWebView2Environment environment, CoreWebView2WebResourceRequestedEventArgs e)
        {
            string path = new Uri(e.Request.Uri).AbsolutePath.TrimStart('/');
            Stream stream = Program.Resource("ui/" + path);
            if (stream == null)
            {
                e.Response = environment.CreateWebResourceResponse(null, 404, "Not Found", "");
                return;
            }
            TYPES.TryGetValue(Path.GetExtension(path), out string type);
            e.Response = environment.CreateWebResourceResponse(stream, 200, "OK",
                "Content-Type: " + (type ?? "application/octet-stream") + "\r\nCache-Control: no-store\r\n" +
                "Content-Security-Policy: default-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:");
        }

        private async void OnMessage(object sender, CoreWebView2WebMessageReceivedEventArgs e)
        {
            var reply = new Dictionary<string, object>();
            try
            {
                var message = m_json.DeserializeObject(e.WebMessageAsJson) as Dictionary<string, object>;
                if (message == null)
                    return;
                reply["id"] = message.TryGetValue("id", out object id) ? id : null;
                message.TryGetValue("args", out object args);
                reply["result"] = await m_bridge.Handle(message["cmd"] as string ?? "", args as Dictionary<string, object>);
                reply["ok"] = true;
            }
            catch (BridgeError error)
            {
                reply["ok"] = false;
                reply["error"] = error.Message;
                reply["detail"] = error.Detail;
            }
            catch (Exception error)
            {
                reply["ok"] = false;
                reply["error"] = "unexpected";
                reply["detail"] = error.Message;
            }
            Send(reply);
        }

        // From any thread.
        public void Send(Dictionary<string, object> message)
        {
            if (IsDisposed)
                return;
            string json = m_json.Serialize(message);
            Action post = () =>
            {
                try
                {
                    if (!IsDisposed)
                        m_view.CoreWebView2?.PostWebMessageAsJson(json);
                }
                catch (Exception)
                {
                    // the window closed meanwhile
                }
            };
            if (InvokeRequired)
                BeginInvoke(post);
            else
                post();
        }

        // The page's fallback when "app-region: drag" is not supported by the installed runtime.
        public void BeginDrag()
        {
            ReleaseCapture();
            SendMessage(Handle, 0xA1 /* WM_NCLBUTTONDOWN */, (IntPtr)2 /* HTCAPTION */, IntPtr.Zero);
        }

        [DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);

        [DllImport("user32.dll")]
        private static extern bool ReleaseCapture();

        [DllImport("user32.dll")]
        private static extern IntPtr SendMessage(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam);
    }
}
