# Automated Requiem test: starts the game, waits for the screenshot of frame N (or for
# the last key of -Keys), closes the game, prints the log and converts the screenshot to PNG.
#
#   powershell -File tools\test.ps1 [-Frame 300] [-Timeout 60] [-Fullscreen] [-Menu] [-Resolution 3440x1440]
#                                   [-Keys "12:DOWN 1:SPACE 3:NUM7 1:W*2.5 3:F12"]  (W*2.5: W held 2.5 s) (SCREEN: the whole screen) (DIK32: a key by the game's own code, here M whatever the layout) (~B: B to the window in front, the game not brought back first) [-Scene M00\M00_main.gms] [-Set "Display.ui_scale=2"] [-Output <folder>]
#
# requiem.ini and HitmanBloodMoney.ini are put back as they were before the test.
param(
    [int]$Frame = 300,
    [int]$Timeout = 60,
    [switch]$Fullscreen,
    [switch]$Menu,
    [switch]$Close,        # after the screenshot, asks the game to quit (WM_CLOSE, no key) and checks it exits cleanly
    [string]$Resolution,   # "3440x1440": replaces Resolution in HitmanBloodMoney.ini
    [string]$Keys,         # "8:DOWN 0.4:SPACE 1:CLICK@290,290 1:MOVE@300,0 1:RDOWN 1:RUP 1:X2DOWN 1:X2UP 1:WHEELUP …": seconds to wait, then a key, a click or a relative mouse move
                           # (coordinates in the game image); F12 takes the screenshot
    [string]$Scene,        # "M00\M00_main.gms": starts straight on this scene
    [string]$Set,          # "Display.ui_scale=2 Display.ui_probe=1": other requiem.ini values for the test
    [switch]$Vanilla,      # the game without Requiem (nvCPL.dll set aside meanwhile); "F12" then grabs the screen
    [string]$Output = "$PSScriptRoot\..\tests",
    [string]$Game = "C:\Program Files (x86)\Steam\steamapps\common\Hitman Blood Money"
)
$ErrorActionPreference = 'Stop'
$requiem = Join-Path $Game 'Requiem'
$ini = Join-Path $requiem 'requiem.ini'
$log = Join-Path $requiem 'requiem.log'
$screenshots = Join-Path $requiem 'screenshots'

if (Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue) { throw 'The game is already running: close it before the test.' }

New-Item -ItemType Directory -Force $requiem, $Output | Out-Null
# .NET (Image.Save) does not follow PowerShell's current folder: a full path.
$Output = (Resolve-Path $Output).Path
$iniBefore = if (Test-Path $ini) { [IO.File]::ReadAllBytes($ini) } else { $null }
$existing = @(Get-ChildItem $screenshots -Filter *.bmp -ErrorAction SilentlyContinue | ForEach-Object FullName)

Add-Type -Namespace Requiem -Name Input -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, System.UIntPtr extra);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr window);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
// Windows only lets another program take the foreground after a key press: Alt.
public static void Front(System.IntPtr window) {
    if (GetForegroundWindow() == window) return;
    keybd_event(0x12, 0, 0, System.UIntPtr.Zero);
    keybd_event(0x12, 0, 2, System.UIntPtr.Zero);
    SetForegroundWindow(window);
}
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
public struct Point { public int X; public int Y; }
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool ClientToScreen(System.IntPtr window, ref Point p);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern void mouse_event(uint flags, int x, int y, uint data, System.UIntPtr extra);
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
public struct Rect { public int Left; public int Top; public int Right; public int Bottom; }
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool GetClientRect(System.IntPtr window, out Rect r);
// Left click at (x, y) of the game window's client area.
public static void Click(System.IntPtr window, int x, int y) {
    Point p; p.X = x; p.Y = y;
    ClientToScreen(window, ref p);
    SetCursorPos(p.X, p.Y);
    // The game's cursor follows DirectInput's relative moves, not the Windows cursor:
    // pushed into the top-left corner, then brought to (x, y) in small steps (the game accelerates large moves).
    for (int i = 0; i < 20; ++i) { mouse_event(0x0001, -400, -400, 0, System.UIntPtr.Zero); System.Threading.Thread.Sleep(10); }
    int dx = x, dy = y;
    while (dx != 0 || dy != 0) {
        int sx = System.Math.Max(-8, System.Math.Min(8, dx)), sy = System.Math.Max(-8, System.Math.Min(8, dy));
        mouse_event(0x0001, sx, sy, 0, System.UIntPtr.Zero);
        dx -= sx; dy -= sy;
        System.Threading.Thread.Sleep(10);
    }
    System.Threading.Thread.Sleep(300);
    mouse_event(0x0002, 0, 0, 0, System.UIntPtr.Zero);
    System.Threading.Thread.Sleep(80);
    mouse_event(0x0004, 0, 0, 0, System.UIntPtr.Zero);
}
// A relative mouse move (what DirectInput reads), in steps of 10 counts.
public static void Move(int dx, int dy) {
    while (dx != 0 || dy != 0) {
        int sx = System.Math.Max(-10, System.Math.Min(10, dx)), sy = System.Math.Max(-10, System.Math.Min(10, dy));
        mouse_event(0x0001, sx, sy, 0, System.UIntPtr.Zero);
        dx -= sx; dy -= sy;
        System.Threading.Thread.Sleep(10);
    }
}
// DirectInput reads the scan code: both are sent.
public static void Key(byte vk) { Hold(vk, 60); }
// The key held down for "ms" milliseconds.
public static void Hold(byte vk, int ms) { HoldScan(vk, (byte)MapVirtualKey(vk, 0), ms); }
// The game reads DirectInput's codes, which name a key's place on a QWERTY keyboard: "DIK32"
// (the game's M, the map) is the key right of N whatever the layout (a comma on AZERTY).
public static void HoldDik(byte scan, int ms) { HoldScan((byte)MapVirtualKey(scan, 1), scan, ms); }
static void HoldScan(byte vk, byte scan, int ms) {
    uint extended = (vk == 0x25 || vk == 0x26 || vk == 0x27 || vk == 0x28 || vk == 0x21 || vk == 0x22) ? 1u : 0u;
    keybd_event(vk, scan, extended, System.UIntPtr.Zero);
    System.Threading.Thread.Sleep(ms);
    keybd_event(vk, scan, extended | 2u, System.UIntPtr.Zero);
}
'@
Add-Type -Namespace Requiem -Name Ini -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
public static extern bool WritePrivateProfileString(string section, string key, string value, string file);
'@
# With -Keys, the last key (F12) takes the screenshot, not a frame number.
[Requiem.Ini]::WritePrivateProfileString('Screenshot', 'auto_frame', $(if ($Keys) { '0' } else { "$Frame" }), $ini) | Out-Null
# No key takes the test's screenshot: F12 is also Steam's, and any other may belong to a
# capture tool (Lightshot…). The "F12" of -Keys sets Requiem's "RequiemScreenshot" event
# instead, and Requiem's own screenshot key is off during the test.
[Requiem.Ini]::WritePrivateProfileString('Screenshot', 'key', '0', $ini) | Out-Null
# The engine pauses without focus: during the test it keeps running.
[Requiem.Ini]::WritePrivateProfileString('Game', 'run_in_background', '1', $ini) | Out-Null
# Videos do not go through Flip: they are skipped to reach the menu.
[Requiem.Ini]::WritePrivateProfileString('Videos', 'skip', '*', $ini) | Out-Null
# -Menu: Requiem's menu is open on the screenshot.
[Requiem.Ini]::WritePrivateProfileString('Overlay', 'open', $(if ($Menu) { '1' } else { '0' }), $ini) | Out-Null

# The first-start switch to the screen's resolution would undo -Resolution.
[Requiem.Ini]::WritePrivateProfileString('Display', 'native_resolution_set', '1', $ini) | Out-Null
foreach ($pair in ($Set -split '\s+' | Where-Object { $_ })) {
    $key, $value = $pair -split '=', 2
    $section, $name = $key -split '\.', 2
    [Requiem.Ini]::WritePrivateProfileString($section, $name, $value, $ini) | Out-Null
}

# Windowed test unless -Fullscreen (Window 0: fullscreen); HitmanBloodMoney.ini is put
# back as it was afterwards.
$gameIni = Join-Path $Game 'HitmanBloodMoney.ini'
$gameIniBefore = [IO.File]::ReadAllBytes($gameIni)
$text = [Text.Encoding]::Default.GetString($gameIniBefore)
$text = $text -replace '(?m)^Window\s+\d+', $(if ($Fullscreen) { 'Window 0' } else { 'Window 1' })
if ($Resolution) { $text = $text -replace '(?m)^Resolution\s+\S+', "Resolution $Resolution" }
if ($Scene) { $text = $text -replace '(?m)^DefaultScene=.*$', "DefaultScene=$Scene" }
[IO.File]::WriteAllBytes($gameIni, [Text.Encoding]::Default.GetBytes($text))

# The executable carries Steam's old DRM: started directly, it shows "Failed to find
# Steam" and exits (code -1). It is therefore started through Steam, and followed by name.
# SteamAppId/SteamGameId do not satisfy it. Steam offers two launch options (Play,
# Configuration): in the window it opens, choose "Play" and tick "Always use this option"
# once and for all, otherwise the test waits in front of that window.
# nvCPL.dll is what loads Requiem: set aside, the game starts as it was (Requiem.dll absent would ask why).
$dll = Join-Path $Game 'nvCPL.dll'
$dllAside = "$dll.vanilla"
if ($Vanilla) { Move-Item -Force $dll $dllAside }
$grabbed = $false
$start = Get-Date
Start-Process 'steam://rungameid/6860'
try {
    $deadline = $start.AddSeconds($Timeout)
    $seen = $false
    if ($Keys) {
        $codes = @{ UP = 0x26; DOWN = 0x28; LEFT = 0x25; RIGHT = 0x27; RETURN = 0x0D; ESCAPE = 0x1B; SPACE = 0x20;
                    PGUP = 0x21; PGDN = 0x22; F9 = 0x78; SHIFT = 0x10; CONTROL = 0x11 }
        foreach ($n in 0..9) { $codes["NUM$n"] = 0x60 + $n }
        foreach ($c in [char[]]'ABCDEFGHIJKLMNOPQRSTUVWXYZ') { $codes["$c"] = [int]$c }
        while (-not (Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 300 }
        $seen = $true
        foreach ($step in ($Keys -split '\s+' | Where-Object { $_ })) {
            $wait, $name = $step -split ':'
            Start-Sleep -Milliseconds ([int]([double]$wait * 1000))
            # "~B": the key goes to the window in front (a mod's window over the game), the game not brought back first.
            $keepFront = $name.StartsWith('~')
            if ($keepFront) { $name = $name.Substring(1) }
            # The game window, as Requiem logged it ("CreateDevice: … window 071B0342").
            $line = if (Test-Path $log) { Select-String -Path $log -Pattern 'CreateDevice: .*window ([0-9A-F]+)' -Encoding UTF8 | Select-Object -Last 1 }
            $window = [IntPtr]::Zero
            if ($Vanilla) { $line = $null; $window = (Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue | Select-Object -First 1).MainWindowHandle; if ($window) { [Requiem.Input]::Front($window); Start-Sleep -Milliseconds 150 } }
            if ($line) {
                $window = [IntPtr][Convert]::ToInt64($line.Matches[0].Groups[1].Value, 16)
                if (-not $keepFront) {
                    [Requiem.Input]::Front($window)
                    Start-Sleep -Milliseconds 150
                }
            }
            if ($name -eq 'F12' -and $Vanilla) {
                # No Requiem: the game window's client area, grabbed from the screen.
                Add-Type -AssemblyName System.Drawing
                $r = New-Object Requiem.Input+Rect
                [void][Requiem.Input]::GetClientRect($window, [ref]$r)
                $p = New-Object Requiem.Input+Point
                [void][Requiem.Input]::ClientToScreen($window, [ref]$p)
                $bmp = New-Object Drawing.Bitmap ($r.Right - $r.Left), ($r.Bottom - $r.Top)
                $g = [Drawing.Graphics]::FromImage($bmp)
                $g.CopyFromScreen($p.X, $p.Y, 0, 0, $bmp.Size)
                $png = Join-Path $Output ('vanilla_' + (Get-Date -Format 'yyyyMMdd_HHmmss') + '.png')
                $bmp.Save($png, [Drawing.Imaging.ImageFormat]::Png)
                $g.Dispose(); $bmp.Dispose()
                "Screenshot: $png"
                $grabbed = $true
            }
            elseif ($name -eq 'SCREEN') {
                # The whole screen the game is on, other windows included (a mod's window over the game).
                Add-Type -AssemblyName System.Drawing
                Add-Type -AssemblyName System.Windows.Forms
                $area = [Windows.Forms.Screen]::FromHandle($window).Bounds
                $bmp = New-Object Drawing.Bitmap $area.Width, $area.Height
                $g = [Drawing.Graphics]::FromImage($bmp)
                $g.CopyFromScreen($area.X, $area.Y, 0, 0, $bmp.Size)
                $png = Join-Path $Output ('screen_' + (Get-Date -Format 'yyyyMMdd_HHmmss') + '.png')
                $bmp.Save($png, [Drawing.Imaging.ImageFormat]::Png)
                $g.Dispose(); $bmp.Dispose()
                "Screen: $png"
            }
            elseif ($name -eq 'F12') {
                $event = $null
                if ([Threading.EventWaitHandle]::TryOpenExisting('Local\RequiemScreenshot', [ref]$event)) { [void]$event.Set(); $event.Dispose() }
                else { 'Screenshot event not found (Requiem not loaded?)' }
            }
            elseif ($name -match '^CLICK@(\d+),(\d+)$') { [Requiem.Input]::Click($window, [int]$Matches[1], [int]$Matches[2]) }
            elseif ($name -match '^MOVE@(-?\d+),(-?\d+)$') { [Requiem.Input]::Move([int]$Matches[1], [int]$Matches[2]) }
            elseif ($name -eq 'RDOWN') { [Requiem.Input]::mouse_event(0x0008, 0, 0, 0, [UIntPtr]::Zero) }   # right button held (the inventory)…
            elseif ($name -eq 'RUP') { [Requiem.Input]::mouse_event(0x0010, 0, 0, 0, [UIntPtr]::Zero) }     # …and let go
            elseif ($name -eq 'X2DOWN') { [Requiem.Input]::mouse_event(0x0080, 0, 0, 2, [UIntPtr]::Zero) }  # upper side button held (Instinct)…
            elseif ($name -eq 'X2UP') { [Requiem.Input]::mouse_event(0x0100, 0, 0, 2, [UIntPtr]::Zero) }    # …and let go
            elseif ($name -match '^WHEEL(UP|DOWN)$') { [Requiem.Input]::mouse_event(0x0800, 0, 0, [uint32]$(if ($Matches[1] -eq 'UP') { 120 } else { -120 -band 0xFFFFFFFF }), [UIntPtr]::Zero) }
            elseif ($name -match '^DIK([0-9A-Fa-f]{2})(?:\*([\d.]+))?$') { [Requiem.Input]::HoldDik([Convert]::ToByte($Matches[1], 16), [int]([double]$(if ($Matches[2]) { $Matches[2] } else { 0.06 }) * 1000)) }
            elseif ($name -match '^(\w+)\*([\d.]+)$') { [Requiem.Input]::Hold([byte]$codes[$Matches[1].ToUpper()], [int]([double]$Matches[2] * 1000)) }
            else { [Requiem.Input]::Key([byte]$codes[$name.ToUpper()]) }
        }
    }
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 500
        $running = @(Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue)
        if ($running.Count) { $seen = $true }
        elseif ($seen -and ((Get-Date) - $start).TotalSeconds -gt 15) { 'The game stopped by itself.'; break }
        if ($grabbed) { break }
        if ((Test-Path $log) -and (Get-Item $log).LastWriteTime -gt $start -and
            (Select-String -Path $log -Pattern 'Screenshot \d' -Quiet)) { Start-Sleep -Milliseconds 500; break }
    }
    if (-not $seen) { 'The game did not start (did Steam open a window?).' }
    if ($Close) {
        foreach ($p in @(Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue)) {
            [void]$p.CloseMainWindow()
            if ($p.WaitForExit(20000)) { "Closed: exit code $($p.ExitCode)" } else { "Closed: still running after 20 s" }
        }
    }
} finally {
    Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 300
    [IO.File]::WriteAllBytes($gameIni, $gameIniBefore)
    if ($Vanilla -and (Test-Path $dllAside)) { Move-Item -Force $dllAside $dll }
    if ($iniBefore) { [IO.File]::WriteAllBytes($ini, $iniBefore) } else { [Requiem.Ini]::WritePrivateProfileString('Screenshot', 'auto_frame', '0', $ini) | Out-Null }
}

'---- log'
if (Test-Path $log) { Get-Content $log -Encoding UTF8 } else { '(no log: Requiem was not loaded)' }

Add-Type -AssemblyName System.Drawing
Get-ChildItem $screenshots -Filter *.bmp -ErrorAction SilentlyContinue | Where-Object { $existing -notcontains $_.FullName } | ForEach-Object {
    $png = Join-Path $Output ($_.BaseName + '.png')
    $img = [Drawing.Image]::FromFile($_.FullName)
    $img.Save($png, [Drawing.Imaging.ImageFormat]::Png)
    $img.Dispose()
    "Screenshot: $png"
}
