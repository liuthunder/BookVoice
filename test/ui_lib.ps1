# BookVoice 界面自动化测试公共函数（供 ui_probe.ps1 使用）
Add-Type -AssemblyName System.Drawing

if (-not ('BvWin' -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class BvWin {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr ins, int x, int y, int cx, int cy, uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
}
"@
}

[void][BvWin]::SetProcessDPIAware()
$script:BvClass = 'BookVoiceMainWindow'
$script:WM_APP = 0x8000
$script:Queries = @{
    Loaded         = $script:WM_APP + 101
    TtsState       = $script:WM_APP + 102
    Chapter        = $script:WM_APP + 103
    ChapterCount   = $script:WM_APP + 104
    Percent        = $script:WM_APP + 105
    Utterance      = $script:WM_APP + 106
    UtteranceCount = $script:WM_APP + 107
    FontSize       = $script:WM_APP + 108
    Sidebar        = $script:WM_APP + 109
    Scroll         = $script:WM_APP + 110
    HotkeyOk       = $script:WM_APP + 111
    MarginX        = $script:WM_APP + 112
    ContentLeft    = $script:WM_APP + 113
    ImageCount     = $script:WM_APP + 114
    ImageLoaded    = $script:WM_APP + 115
    ImageCache     = $script:WM_APP + 116
    MediaKeyOk     = $script:WM_APP + 117
    Loading        = $script:WM_APP + 118
    VoiceCount     = $script:WM_APP + 119
    VoiceIndex     = $script:WM_APP + 120
}

function Get-BvWindow {
    param([int]$TimeoutMs = 15000)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $TimeoutMs) {
        $h = [BvWin]::FindWindowW($script:BvClass, [NullString]::Value)
        if ($h -ne [IntPtr]::Zero) { return $h }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

# 以独立实例方式启动（绕过单实例互斥体），返回 @{ Proc; Hwnd }。
function Start-BvInstance {
    param([string]$Exe, [string]$ConfigDir, [string]$File = '', [int]$TimeoutMs = 20000)
    $env:BOOKVOICE_CONFIG_DIR = $ConfigDir
    $env:BOOKVOICE_NO_SINGLE_INSTANCE = '1'
    $args = @()
    if ($File) { $args += ('"' + $File + '"') }
    if ($args.Count -gt 0) { $proc = Start-Process -FilePath $Exe -ArgumentList $args -PassThru }
    else { $proc = Start-Process -FilePath $Exe -PassThru }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $hwnd = [IntPtr]::Zero
    while ($sw.ElapsedMilliseconds -lt $TimeoutMs) {
        if ($proc.HasExited) { break }
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
        Start-Sleep -Milliseconds 100
    }
    return @{ Proc = $proc; Hwnd = $hwnd }
}

function Stop-BvInstance {
    param([IntPtr]$Hwnd, $Proc = $null, [int]$TimeoutMs = 5000)
    if ($Hwnd -ne [IntPtr]::Zero) { [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0010) }  # WM_CLOSE
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    if ($Proc -ne $null) {
        while (-not $Proc.HasExited -and $sw.ElapsedMilliseconds -lt $TimeoutMs) { Start-Sleep -Milliseconds 100 }
        if (-not $Proc.HasExited) { try { $Proc.Kill() } catch {} }
    }
}

function Get-BvQuery {
    param([IntPtr]$Hwnd, [string]$Name)
    $msg = [uint32]$script:Queries[$Name]
    return [int64][BvWin]::SendMessageW($Hwnd, $msg, [IntPtr]::Zero, [IntPtr]::Zero)
}

function Get-BvState {
    param([IntPtr]$Hwnd)
    $o = [ordered]@{}
    foreach ($k in @('Loaded','TtsState','Chapter','ChapterCount','Percent','Utterance','UtteranceCount','FontSize','Sidebar','Scroll','HotkeyOk','MarginX','ContentLeft','Loading','VoiceCount','VoiceIndex')) {
        $o[$k] = Get-BvQuery -Hwnd $Hwnd -Name $k
    }
    return $o
}

function Wait-BvLoaded {
    param([IntPtr]$Hwnd, [int]$TimeoutMs = 20000)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $TimeoutMs) {
        if ((Get-BvQuery -Hwnd $Hwnd -Name 'Loaded') -eq 1) { return $true }
        Start-Sleep -Milliseconds 120
    }
    return $false
}

function Get-BvClientScale {
    param([IntPtr]$Hwnd)
    $dpi = [BvWin]::GetDpiForWindow($Hwnd)
    if ($dpi -eq 0) { $dpi = 96 }
    return $dpi / 96.0
}

# 客户端坐标（DIP）-> lParam
function Get-BvLParamDip {
    param([IntPtr]$Hwnd, [double]$X, [double]$Y)
    $s = Get-BvClientScale -Hwnd $Hwnd
    $px = [int][Math]::Round($X * $s)
    $py = [int][Math]::Round($Y * $s)
    return [IntPtr](($py -shl 16) -bor ($px -band 0xFFFF))
}

function Send-BvMsg {
    param([IntPtr]$Hwnd, [uint32]$Msg, [int64]$W = 0, [int64]$L = 0)
    return [int64][BvWin]::SendMessageW($Hwnd, $Msg, [IntPtr]$W, [IntPtr]$L)
}

function Post-BvMsg {
    param([IntPtr]$Hwnd, [uint32]$Msg, [int64]$W = 0, [int64]$L = 0)
    return [BvWin]::PostMessageW($Hwnd, $Msg, [IntPtr]$W, [IntPtr]$L)
}

function Send-BvKey {
    param([IntPtr]$Hwnd, [int]$Vk)
    [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0100 -W $Vk)  # WM_KEYDOWN
    [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0101 -W $Vk)  # WM_KEYUP
}

function Send-BvClickDip {
    param([IntPtr]$Hwnd, [double]$X, [double]$Y, [switch]$DoubleClick)
    $lp = Get-BvLParamDip -Hwnd $Hwnd -X $X -Y $Y
    [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0201 -W 1 -L $lp)  # WM_LBUTTONDOWN
    [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0202 -W 0 -L $lp)  # WM_LBUTTONUP
    if ($DoubleClick) {
        [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0203 -W 1 -L $lp)  # WM_LBUTTONDBLCLK
        [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0202 -W 0 -L $lp)
    }
}

function Send-BvHotkey {
    param([IntPtr]$Hwnd, [int]$Id)
    [void](Send-BvMsg -Hwnd $Hwnd -Msg 0x0312 -W $Id)  # WM_HOTKEY
}

function Send-BvMediaPlayPause {
    param([IntPtr]$Hwnd)
    [void](Send-BvMsg -Hwnd $Hwnd -Msg ($script:WM_APP + 130))  # 媒体播放/暂停键
}

function Save-BvShot {
    param([IntPtr]$Hwnd, [string]$Path)
    $r = New-Object BvWin+RECT
    [void][BvWin]::GetWindowRect($Hwnd, [ref]$r)
    $w = $r.Right - $r.Left
    $h = $r.Bottom - $r.Top
    if ($w -le 0 -or $h -le 0) { return $false }
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    # 置顶后从屏幕抓取，避免被其他悬浮窗口遮挡。
    [void][BvWin]::SetWindowPos($Hwnd, [IntPtr](-1), 0, 0, 0, 0, 0x0003)  # HWND_TOPMOST, NOSIZE|NOMOVE
    Start-Sleep -Milliseconds 350
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)
    [void][BvWin]::SetWindowPos($Hwnd, [IntPtr](-2), 0, 0, 0, 0, 0x0003)  # HWND_NOTOPMOST
    $g.Dispose()
    $dir = Split-Path -Parent $Path
    if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
    $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return $true
}

function Get-BvClientSizeDip {
    param([IntPtr]$Hwnd)
    $r = New-Object BvWin+RECT
    [void][BvWin]::GetClientRect($Hwnd, [ref]$r)
    $s = Get-BvClientScale -Hwnd $Hwnd
    return @{ W = $r.Right / $s; H = $r.Bottom / $s }
}