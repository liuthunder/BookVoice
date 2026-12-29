# BookVoice 界面自动化回归测试
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File test\ui_tests.ps1 [-Exe <path>] [-Quick]
#   默认测试 build\RelWithDebInfo\BookVoice.exe；-Quick 跳过真实大 PDF 用例。
param(
    [string]$Exe = '',
    [switch]$Quick
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'ui_lib.ps1')

$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build\RelWithDebInfo\BookVoice.exe' }
if (-not (Test-Path -LiteralPath $Exe)) {
    Write-Host "找不到可执行文件：$Exe（请先构建）" -ForegroundColor Red
    exit 2
}
$samples = Join-Path $root 'samples'
$cfgRoot = Join-Path $root 'build\ui_test_cfg'
$shotDir = Join-Path $root 'build\shots'

# 清理上一次的测试配置目录：走 D:\00del 暂存（两层保护，不做永久删除）
if (Test-Path -LiteralPath $cfgRoot) {
    $del = Join-Path 'D:\00del' ('BookVoice_ui_test_{0:yyyyMMdd_HHmmss}' -f (Get-Date))
    New-Item -ItemType Directory -Path (Split-Path -Parent $del) -Force | Out-Null
    Move-Item -LiteralPath $cfgRoot -Destination $del -Force
}
New-Item -ItemType Directory -Path $cfgRoot -Force | Out-Null

$script:passed = 0
$script:failed = 0

function Check {
    param([bool]$Cond, [string]$Name, [string]$Detail = '')
    if ($Cond) {
        $script:passed++
        Write-Host "  [PASS] $Name"
    } else {
        $script:failed++
        Write-Host "  [FAIL] $Name  $Detail" -ForegroundColor Red
    }
}

function Close-Bv {
    param($Inst)
    if ($null -eq $Inst) { return }
    if ($Inst.Hwnd -ne [IntPtr]::Zero) {
        Stop-BvInstance -Hwnd $Inst.Hwnd -Proc $Inst.Proc
    } elseif ($Inst.Proc -and -not $Inst.Proc.HasExited) {
        try { $Inst.Proc.Kill() } catch {}
    }
}

function Wait-State {
    param([IntPtr]$Hwnd, [scriptblock]$Pred, [int]$TimeoutMs = 3000)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($true) {
        $st = Get-BvState $Hwnd
        if (& $Pred $st) { return $st }
        if ($sw.ElapsedMilliseconds -ge $TimeoutMs) { return $st }
        Start-Sleep -Milliseconds 100
    }
}

function Read-Cfg {
    param([string]$Dir, [string]$Key)
    $p = Join-Path $Dir 'config.ini'
    if (-not (Test-Path -LiteralPath $p)) { return $null }
    $line = Get-Content -LiteralPath $p -Encoding UTF8 | Where-Object { $_ -like "$Key=*" } | Select-Object -First 1
    if ($null -eq $line) { return $null }
    return $line.Substring($Key.Length + 1)
}

function Open-File {
    param([string]$CfgDir, [string]$File, [int]$TimeoutMs = 20000)
    $inst = Start-BvInstance -Exe $Exe -ConfigDir $CfgDir -File $File
    if ($inst.Hwnd -eq [IntPtr]::Zero) { return $inst }
    [void](Wait-BvLoaded -Hwnd $inst.Hwnd -TimeoutMs $TimeoutMs)
    return $inst
}

$WM_COMMAND = 0x0111
$VK_SPACE = 0x20
$VK_RIGHT = 0x27
$VK_LEFT = 0x25
$VK_HOME = 0x24
$VK_END = 0x23
$VK_NEXT = 0x22
$VK_PRIOR = 0x21
$VK_TAB = 0x09

# ---------------------------------------------------------------------------
Write-Host "[1] 启动与欢迎页"
$cfgA = Join-Path $cfgRoot 'A'
$inst = Start-BvInstance -Exe $Exe -ConfigDir $cfgA
try {
    $st = Get-BvState $inst.Hwnd
    Check ($null -ne $inst.Proc -and -not $inst.Proc.HasExited) '进程启动后保持运行'
    Check ($st.HotkeyOk -eq 3) '两个全局热键都注册成功（HotkeyOk=3）' "HotkeyOk=$($st.HotkeyOk)"
    Check ($st.Loaded -eq 0) '未打开文件时显示欢迎页（Loaded=0）' "Loaded=$($st.Loaded)"
    Check ($st.FontSize -eq 20) '默认字号 20' "FontSize=$($st.FontSize)"
    Check ($st.Sidebar -eq 1) '默认显示目录侧栏' "Sidebar=$($st.Sidebar)"
    Check ($st.MarginX -eq 72) '默认左右留白 72' "MarginX=$($st.MarginX)"
} finally {
    Close-Bv $inst
}
Check ($inst.Proc.HasExited) '关闭窗口后进程退出' "exit=$($inst.Proc.HasExited)"

# ---------------------------------------------------------------------------
Write-Host "[2] 打开四种格式"
$formats = @(
    @{ File = 'sample.txt';  Ch = 4; Utt = 9;  Name = 'TXT' },
    @{ File = 'sample.md';   Ch = 1; Utt = 18; Name = 'Markdown' },
    @{ File = 'sample.epub'; Ch = 3; Utt = 16; Name = 'EPUB' },
    @{ File = 'sample.pdf';  Ch = 2; Utt = 12; Name = 'PDF' }
)
foreach ($f in $formats) {
    $cfg = Join-Path $cfgRoot ('B_' + $f.Name)
    $inst = Open-File -CfgDir $cfg -File (Join-Path $samples $f.File)
    try {
        $st = Get-BvState $inst.Hwnd
        Check ($st.Loaded -eq 1) "$($f.Name) 打开成功" "Loaded=$($st.Loaded)"
        Check ($st.ChapterCount -eq $f.Ch) "$($f.Name) 章节数 = $($f.Ch)" "ChapterCount=$($st.ChapterCount)"
        Check ($st.UtteranceCount -eq $f.Utt) "$($f.Name) 朗读句数 = $($f.Utt)" "UtteranceCount=$($st.UtteranceCount)"
        Check ($st.TtsState -eq 0) "$($f.Name) 打开后处于空闲状态" "TtsState=$($st.TtsState)"
    } finally {
        Close-Bv $inst
    }
}

# ---------------------------------------------------------------------------
Write-Host "[3] 浏览、滚动、字号、目录侧栏"
$cfgC = Join-Path $cfgRoot 'C'
$inst = Open-File -CfgDir $cfgC -File (Join-Path $samples 'sample.md')
$h = $inst.Hwnd
try {
    Send-BvKey -Hwnd $h -Vk $VK_NEXT
    Start-Sleep -Milliseconds 150
    $s1 = Get-BvState $h
    Check ($s1.Scroll -gt 0) 'PgDn 向下滚动' "Scroll=$($s1.Scroll)"
    Send-BvKey -Hwnd $h -Vk $VK_PRIOR
    Start-Sleep -Milliseconds 150
    $s2 = Get-BvState $h
    Check ($s2.Scroll -lt $s1.Scroll) 'PgUp 向上滚动' "Scroll=$($s2.Scroll) -> $($s1.Scroll)"
    Send-BvKey -Hwnd $h -Vk $VK_END
    Start-Sleep -Milliseconds 150
    $s3 = Get-BvState $h
    Check ($s3.Percent -eq 100) 'End 跳到文末（Percent=100）' "Percent=$($s3.Percent)"
    Send-BvKey -Hwnd $h -Vk $VK_HOME
    Start-Sleep -Milliseconds 150
    $s4 = Get-BvState $h
    Check ($s4.Scroll -eq 0) 'Home 回到顶部' "Scroll=$($s4.Scroll)"

    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 1004)
    $s5 = Get-BvState $h
    Check ($s5.FontSize -eq 22) 'A+ 按钮命令放大字号到 22' "FontSize=$($s5.FontSize)"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 1003)
    $s6 = Get-BvState $h
    Check ($s6.FontSize -eq 20) 'A- 按钮命令缩小字号回 20' "FontSize=$($s6.FontSize)"

    Check ($s6.MarginX -eq 72 -and $s6.ContentLeft -eq 72) '默认左右留白 72（正文列左边缘=72）' "MarginX=$($s6.MarginX) Left=$($s6.ContentLeft)"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2303)  # 边距：宽（112）
    $s9 = Get-BvState $h
    Check ($s9.MarginX -eq 112 -and $s9.ContentLeft -eq 112) '边距命令设置左右留白 112 且正文列左边缘=112' "MarginX=$($s9.MarginX) Left=$($s9.ContentLeft)"
    Check ((Read-Cfg $cfgC 'marginX') -eq '112') '左右留白写入配置 marginX=112' "marginX=$(Read-Cfg $cfgC 'marginX')"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2302)  # 边距：标准（72）
    $s10 = Get-BvState $h
    Check ($s10.MarginX -eq 72 -and $s10.ContentLeft -eq 72) '边距恢复标准 72' "MarginX=$($s10.MarginX) Left=$($s10.ContentLeft)"

    Send-BvKey -Hwnd $h -Vk $VK_TAB
    $s7 = Get-BvState $h
    Check ($s7.Sidebar -eq 0) 'Tab 隐藏目录侧栏' "Sidebar=$($s7.Sidebar)"
    Send-BvKey -Hwnd $h -Vk $VK_TAB
    $s8 = Get-BvState $h
    Check ($s8.Sidebar -eq 1) 'Tab 再次显示目录侧栏' "Sidebar=$($s8.Sidebar)"
} finally {
    Close-Bv $inst
}

# 章节导航（EPUB，3 章）
$inst = Open-File -CfgDir $cfgC -File (Join-Path $samples 'sample.epub')
$h = $inst.Hwnd
try {
    $st = Get-BvState $h
    Check ($st.Chapter -eq 0) 'EPUB 打开停在第 1 章' "Chapter=$($st.Chapter)"
    Send-BvKey -Hwnd $h -Vk $VK_RIGHT
    $st = Wait-State $h { param($s) $s.Chapter -eq 1 }
    Check ($st.Chapter -eq 1) 'RIGHT 切到下一章' "Chapter=$($st.Chapter)"
    Send-BvKey -Hwnd $h -Vk $VK_RIGHT
    $st = Wait-State $h { param($s) $s.Chapter -eq 2 }
    Check ($st.Chapter -eq 2) 'RIGHT 再切一章' "Chapter=$($st.Chapter)"
    Send-BvKey -Hwnd $h -Vk $VK_LEFT
    $st = Wait-State $h { param($s) $s.Chapter -eq 1 }
    Check ($st.Chapter -eq 1) 'LEFT 返回上一章' "Chapter=$($st.Chapter)"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 1008)  # 工具栏“上一章”
    $st = Wait-State $h { param($s) $s.Chapter -eq 0 }
    Check ($st.Chapter -eq 0) '工具栏“上一章”按钮命令切回上一章' "Chapter=$($st.Chapter)"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 1009)  # 工具栏“下一章”
    $st = Wait-State $h { param($s) $s.Chapter -eq 1 }
    Check ($st.Chapter -eq 1) '工具栏“下一章”按钮命令切到下一章' "Chapter=$($st.Chapter)"
} finally {
    Close-Bv $inst
}

# 全文连续滚动：滚动到底部不截断，自动接下一章；End/Home 覆盖整本书
Write-Host "[3b] 全文连续滚动"
$longSrc = Get-Content -LiteralPath (Join-Path $samples 'sample.txt') -Raw -Encoding UTF8
$longFile = Join-Path $cfgRoot 'continuous_long.txt'
[IO.File]::WriteAllText($longFile, ($longSrc + "`r`n" + $longSrc + "`r`n" + $longSrc + "`r`n" + $longSrc + "`r`n" + $longSrc), (New-Object System.Text.UTF8Encoding $false))
$cfgLong = Join-Path $cfgRoot 'C_long'
$inst = Open-File -CfgDir $cfgLong -File $longFile
$h = $inst.Hwnd
try {
    $st0 = Get-BvState $h
    Check ($st0.Chapter -eq 0 -and $st0.Scroll -eq 0) '长文本打开在第 1 章顶部' "Ch=$($st0.Chapter) Scroll=$($st0.Scroll)"
    for ($i = 0; $i -lt 5; $i++) {
        Send-BvKey -Hwnd $h -Vk $VK_NEXT
        Start-Sleep -Milliseconds 120
    }
    $st1 = Get-BvState $h
    Check ($st1.Scroll -gt 0 -and $st1.Chapter -gt 0) '持续向下翻页会自动跨章（不必点下一章）' "Ch=$($st1.Chapter) Scroll=$($st1.Scroll)"
    Check ($st1.ChapterCount -eq 20) '连续滚动测试文本章节数 = 20' "Ch=$($st1.ChapterCount)"
    Send-BvKey -Hwnd $h -Vk $VK_END
    Start-Sleep -Milliseconds 150
    $st2 = Get-BvState $h
    Check ($st2.Percent -eq 100) 'End 滚到整本书末尾（Percent=100）' "Ch=$($st2.Chapter) Pct=$($st2.Percent)"
    Send-BvKey -Hwnd $h -Vk $VK_HOME
    Start-Sleep -Milliseconds 150
    $st3 = Get-BvState $h
    Check ($st3.Scroll -eq 0 -and $st3.Chapter -eq 0) 'Home 回到整本书开头' "Ch=$($st3.Chapter) Scroll=$($st3.Scroll)"
} finally {
    Close-Bv $inst
}

# ---------------------------------------------------------------------------
Write-Host "[4] 朗读状态机与全局热键"
$cfgD = Join-Path $cfgRoot 'D'
$inst = Open-File -CfgDir $cfgD -File (Join-Path $samples 'sample.txt')
$h = $inst.Hwnd
try {
    $st = Get-BvState $h
    Check ($st.TtsState -eq 0 -and $st.Utterance -eq -1) '初始空闲、无当前句' "tts=$($st.TtsState) utt=$($st.Utterance)"

    Send-BvHotkey -Hwnd $h -Id 1
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 }
    Check ($st.TtsState -eq 1) '全局热键 1（Ctrl+Alt+Z）：开始朗读' "tts=$($st.TtsState)"
    Check ($st.Utterance -ge 0) '朗读中当前句索引 >= 0' "utt=$($st.Utterance)"

    Send-BvHotkey -Hwnd $h -Id 1
    $st = Wait-State $h { param($s) $s.TtsState -eq 2 }
    Check ($st.TtsState -eq 2) '再按一次：暂停朗读' "tts=$($st.TtsState)"
    $uttPaused = $st.Utterance
    Start-Sleep -Milliseconds 600
    $st2 = Get-BvState $h
    Check ($st2.TtsState -eq 2 -and $st2.Utterance -eq $uttPaused) '暂停期间保持暂停、当前句不前进' "tts=$($st2.TtsState) utt=$($st2.Utterance) paused@$uttPaused"

    Send-BvHotkey -Hwnd $h -Id 1
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 }
    Check ($st.TtsState -eq 1) '再按一次：继续朗读' "tts=$($st.TtsState)"
    # 回归：暂停后继续，当前句读完后应自动接着读下一句，而不是停住
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 -and $s.Utterance -gt $uttPaused } -TimeoutMs 12000
    Check ($st.TtsState -eq 1 -and $st.Utterance -gt $uttPaused) '暂停后继续：当前句读完后自动接下一句' "tts=$($st.TtsState) utt=$($st.Utterance) paused@$uttPaused"

    Send-BvHotkey -Hwnd $h -Id 2
    $st = Wait-State $h { param($s) $s.TtsState -eq 0 -and $s.Utterance -eq -1 }
    Check ($st.TtsState -eq 0 -and $st.Utterance -eq -1) '全局热键 2（Ctrl+Alt+S）：停止朗读' "tts=$($st.TtsState) utt=$($st.Utterance)"

    # 窗口内快捷键：空格开始 / 暂停 / 继续，停止走热键 2
    Send-BvKey -Hwnd $h -Vk $VK_SPACE
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 }
    Check ($st.TtsState -eq 1) '空格键：开始朗读' "tts=$($st.TtsState)"
    Send-BvKey -Hwnd $h -Vk $VK_SPACE
    $st = Wait-State $h { param($s) $s.TtsState -eq 2 }
    Check ($st.TtsState -eq 2) '空格键：暂停朗读' "tts=$($st.TtsState)"
    Send-BvKey -Hwnd $h -Vk $VK_SPACE
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 }
    Check ($st.TtsState -eq 1) '空格键：继续朗读' "tts=$($st.TtsState)"
    Send-BvHotkey -Hwnd $h -Id 2
    $st = Wait-State $h { param($s) $s.TtsState -eq 0 }
    Check ($st.TtsState -eq 0) '停止后回到空闲' "tts=$($st.TtsState)"

    # 媒体播放/暂停键（全局低级键盘钩子）：开始 -> 暂停 -> 继续
    Check ((Get-BvQuery -Hwnd $h -Name 'MediaKeyOk') -eq 1) '媒体播放/暂停键全局钩子已安装' "MediaKeyOk=$(Get-BvQuery -Hwnd $h -Name 'MediaKeyOk')"
    Start-Sleep -Milliseconds 300
    Send-BvMediaPlayPause -Hwnd $h
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 }
    Check ($st.TtsState -eq 1) '媒体键：开始朗读' "tts=$($st.TtsState)"
    Start-Sleep -Milliseconds 300
    Send-BvMediaPlayPause -Hwnd $h
    $st = Wait-State $h { param($s) $s.TtsState -eq 2 }
    Check ($st.TtsState -eq 2) '媒体键：暂停朗读' "tts=$($st.TtsState)"
    Start-Sleep -Milliseconds 300
    Send-BvMediaPlayPause -Hwnd $h
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 }
    Check ($st.TtsState -eq 1) '媒体键：继续朗读' "tts=$($st.TtsState)"
    Send-BvHotkey -Hwnd $h -Id 2
    [void](Wait-State $h { param($s) $s.TtsState -eq 0 })
} finally {
    Close-Bv $inst
}

# ---------------------------------------------------------------------------
Write-Host "[5] 语音 / 语速 / 字体命令，双击正文起读"
$cfgE = Join-Path $cfgRoot 'E'
$inst = Open-File -CfgDir $cfgE -File (Join-Path $samples 'sample.md')
$h = $inst.Hwnd
try {
    $voiceCount = Get-BvQuery -Hwnd $h -Name 'VoiceCount'
    Check ($voiceCount -ge 2) '可用语音数量 >= 2（含中文语音）' "voiceCount=$voiceCount"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2101)  # 语速：稍慢（-1）
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2201)  # 字体：宋体
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2001)  # 语音：列表第 1 个
    Start-Sleep -Milliseconds 150
    Check ((Get-BvQuery -Hwnd $h -Name 'VoiceIndex') -eq 0) '语音命令选中列表第 1 个（中文男声）' "voiceIndex=$(Get-BvQuery -Hwnd $h -Name 'VoiceIndex')"

    Send-BvClickDip -Hwnd $h -X 600 -Y 190 -DoubleClick
    $st = Wait-State $h { param($s) $s.TtsState -eq 1 }
    Check ($st.TtsState -eq 1) '双击正文段落开始朗读' "tts=$($st.TtsState)"
    Check ($st.Utterance -ge 1) '从被双击的段落开始（不是从头）' "utt=$($st.Utterance)"
    Send-BvHotkey -Hwnd $h -Id 2
    $st = Wait-State $h { param($s) $s.TtsState -eq 0 }
    Check ($st.TtsState -eq 0) '热键 2 停止' "tts=$($st.TtsState)"
    Check ((Read-Cfg $cfgE 'rate') -eq '-1') '语速命令写入配置 rate=-1' "rate=$(Read-Cfg $cfgE 'rate')"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2107)  # 语速：极速（10）
    Start-Sleep -Milliseconds 150
    Check ((Read-Cfg $cfgE 'rate') -eq '10') '更快速率命令写入配置 rate=10' "rate=$(Read-Cfg $cfgE 'rate')"
} finally {
    Close-Bv $inst
}
Check ((Read-Cfg $cfgE 'fontFamily') -eq 'SimSun') '字体命令写入配置 fontFamily=SimSun' "fontFamily=$(Read-Cfg $cfgE 'fontFamily')"
$vid = Read-Cfg $cfgE 'voiceTokenId'
Check (-not [string]::IsNullOrEmpty($vid)) '语音命令写入配置 voiceTokenId' "voiceTokenId=$vid"
Check ([int](Read-Cfg $cfgE 'count') -ge 1) '最近阅读列表已记录' "count=$(Read-Cfg $cfgE 'count')"

# ---------------------------------------------------------------------------
Write-Host "[6] 阅读位置记忆与最近阅读"
$cfgF = Join-Path $cfgRoot 'F'
$txt = Join-Path $samples 'sample.txt'
$inst = Open-File -CfgDir $cfgF -File $txt
$h = $inst.Hwnd
try {
    Send-BvKey -Hwnd $h -Vk $VK_RIGHT
    $st = Wait-State $h { param($s) $s.Chapter -eq 1 }
    Check ($st.Chapter -eq 1) '切到第 2 章' "Chapter=$($st.Chapter)"
} finally {
    Close-Bv $inst
}
$inst = Open-File -CfgDir $cfgF -File $txt
$h = $inst.Hwnd
try {
    $st = Get-BvState $h
    Check ($st.Chapter -eq 1) '重新打开同一文件恢复到第 2 章' "Chapter=$($st.Chapter)"
    Check ($st.ChapterCount -eq 4) '章节数正常' "ChapterCount=$($st.ChapterCount)"
} finally {
    Close-Bv $inst
}

# 不带文件启动：默认自动打开上一次阅读的文件（cfgF 最近阅读第一条为 sample.txt），并恢复上次位置
$inst = Start-BvInstance -Exe $Exe -ConfigDir $cfgF
$h = $inst.Hwnd
try {
    if ($h -ne [IntPtr]::Zero) { [void](Wait-BvLoaded -Hwnd $h -TimeoutMs 8000) }
    Start-Sleep -Milliseconds 300
    $st = Get-BvState $h
    Check ($st.Loaded -eq 1 -and $st.ChapterCount -eq 4) '不带文件启动自动打开上一次文件 sample.txt' "Loaded=$($st.Loaded) ChapterCount=$($st.ChapterCount)"
    Check ($st.Chapter -eq 1) '自动打开后恢复上次阅读位置（第 2 章）' "Chapter=$($st.Chapter)"
} finally {
    Close-Bv $inst
}

# 上一次文件已不存在时回退欢迎页；点击欢迎页“最近阅读”第二项（sample.txt）重新打开
$cfgH = Join-Path $cfgRoot 'H'
New-Item -ItemType Directory -Path $cfgH -Force | Out-Null
$missing = Join-Path $samples 'no_such_book.epub'
$recentTxt = Join-Path $samples 'sample.txt'
$seedIni = @"
[general]
fontSize=20
fontFamily=Microsoft YaHei
rate=0
sidebar=1
marginX=72
winX=60
winY=40
winW=1180
winH=820

[recent]
count=2
0.path=$missing
0.title=no_such_book
0.percent=0
1.path=$recentTxt
1.title=sample
1.percent=25

[positions]
count=1
0.path=$recentTxt
0.chapter=1
0.block=0
"@
[IO.File]::WriteAllText((Join-Path $cfgH 'config.ini'), $seedIni, (New-Object System.Text.UTF8Encoding $false))
$inst = Start-BvInstance -Exe $Exe -ConfigDir $cfgH
$h = $inst.Hwnd
try {
    Start-Sleep -Milliseconds 700
    $st = Get-BvState $h
    Check ($st.Loaded -eq 0) '上一次文件不存在时回退欢迎页（Loaded=0）' "Loaded=$($st.Loaded)"
    Send-BvClickDip -Hwnd $h -X 500 -Y 518
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt 5000) {
        $st = Get-BvState $h
        if ($st.Loaded -eq 1) { break }
        Start-Sleep -Milliseconds 120
    }
    Check ($st.Loaded -eq 1 -and $st.ChapterCount -eq 4) '点击最近阅读卡片重新打开 sample.txt' "Loaded=$($st.Loaded) ChapterCount=$($st.ChapterCount)"
    Check ($st.Chapter -eq 1) '经最近阅读打开后仍恢复第 2 章' "Chapter=$($st.Chapter)"
} finally {
    if ($script:failed -gt 0 -and (Test-Path -LiteralPath $shotDir)) {
        [void](Save-BvShot -Hwnd $h -Path (Join-Path $shotDir 'ui_fail_recent.png'))
    }
    Close-Bv $inst
}

# 连续滚动后关闭再打开：自动打开上一次文件并精确回到上次滚动位置
$cfgExact = Join-Path $cfgRoot 'F_exact'
$inst = Open-File -CfgDir $cfgExact -File $longFile
$h = $inst.Hwnd
$before = $null
try {
    for ($i = 0; $i -lt 4; $i++) {
        Send-BvKey -Hwnd $h -Vk $VK_NEXT
        Start-Sleep -Milliseconds 120
    }
    Send-BvKey -Hwnd $h -Vk 0x28
    Start-Sleep -Milliseconds 150
    $before = Get-BvState $h
} finally {
    Close-Bv $inst
}
$inst = Start-BvInstance -Exe $Exe -ConfigDir $cfgExact
$h = $inst.Hwnd
try {
    if ($h -ne [IntPtr]::Zero) { [void](Wait-BvLoaded -Hwnd $h -TimeoutMs 8000) }
    Start-Sleep -Milliseconds 300
    $after = Get-BvState $h
    Check ($after.Loaded -eq 1 -and $after.ChapterCount -eq 20) '不带文件启动会自动打开上一次的长文本文件' "Loaded=$($after.Loaded) Ch=$($after.ChapterCount)"
    Check ([Math]::Abs($after.Scroll - $before.Scroll) -le 1) '重新打开后精确恢复上次滚动位置（±1 DIP）' "before=$($before.Scroll) after=$($after.Scroll)"
    Check ($after.Chapter -eq $before.Chapter) '重新打开后恢复到上次所在章节' "before=$($before.Chapter) after=$($after.Chapter)"
} finally {
    Close-Bv $inst
}

# ---------------------------------------------------------------------------
Write-Host "[7] 单实例文件转发"
$other = [BvWin]::FindWindowW('BookVoiceMainWindow', [NullString]::Value)
if ($other -ne [IntPtr]::Zero) {
    Write-Host '  [SKIP] 已有 BookVoice 实例在运行，跳过单实例互斥测试' -ForegroundColor Yellow
} else {
    $cfgG = Join-Path $cfgRoot 'G'
    $env:BOOKVOICE_CONFIG_DIR = $cfgG
    $env:BOOKVOICE_NO_SINGLE_INSTANCE = $null
    $p1 = Start-Process -FilePath $Exe -ArgumentList ('"' + (Join-Path $samples 'sample.txt') + '"') -PassThru
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $h1 = [IntPtr]::Zero
    while ($sw.ElapsedMilliseconds -lt 10000) {
        $p1.Refresh()
        if ($p1.MainWindowHandle -ne [IntPtr]::Zero) { $h1 = $p1.MainWindowHandle; break }
        Start-Sleep -Milliseconds 100
    }
    [void](Wait-BvLoaded -Hwnd $h1 -TimeoutMs 8000)
    $st1 = Get-BvState $h1
    Check ($st1.ChapterCount -eq 4) '第一个实例打开 sample.txt' "ChapterCount=$($st1.ChapterCount)"
    $p2 = Start-Process -FilePath $Exe -ArgumentList ('"' + (Join-Path $samples 'sample.epub') + '"') -PassThru
    $sw.Restart()
    while (-not $p2.HasExited -and $sw.ElapsedMilliseconds -lt 6000) { Start-Sleep -Milliseconds 100 }
    Check $p2.HasExited '第二个实例自动退出（单实例）' "exited=$($p2.HasExited)"
    $sw.Restart()
    do {
        $st2 = Get-BvState $h1
        if ($st2.ChapterCount -eq 3) { break }
        Start-Sleep -Milliseconds 150
    } while ($sw.ElapsedMilliseconds -lt 6000)
    Check ($st2.ChapterCount -eq 3 -and $st2.UtteranceCount -eq 16) '文件路径转发给已有窗口并打开 sample.epub' "ChapterCount=$($st2.ChapterCount) Utt=$($st2.UtteranceCount)"
    $p1.Refresh()
    Check ($p1.MainWindowTitle -like 'BookVoice -*') '窗口标题随打开的书籍更新' "title=$($p1.MainWindowTitle)"
    Stop-BvInstance -Hwnd $h1 -Proc $p1
    $env:BOOKVOICE_NO_SINGLE_INSTANCE = $null
}

# ---------------------------------------------------------------------------
Write-Host "[8] 命令行参数"
$cfgK = Join-Path $cfgRoot 'K'
New-Item -ItemType Directory -Path $cfgK -Force | Out-Null
$spaceDir = Join-Path $cfgRoot 'dir with space'
New-Item -ItemType Directory -Path $spaceDir -Force | Out-Null
$spaceFile = Join-Path $spaceDir 'sample copy.md'
Copy-Item -LiteralPath (Join-Path $samples 'sample.md') -Destination $spaceFile
$env:BOOKVOICE_CONFIG_DIR = $cfgK
$env:BOOKVOICE_NO_SINGLE_INSTANCE = '1'
$p = Start-Process -FilePath $Exe -ArgumentList @('--open', ('"' + $spaceFile + '"')) -PassThru
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$h = [IntPtr]::Zero
while ($sw.ElapsedMilliseconds -lt 10000) {
    $p.Refresh()
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $h = $p.MainWindowHandle; break }
    Start-Sleep -Milliseconds 100
}
try {
    if ($h -ne [IntPtr]::Zero) { [void](Wait-BvLoaded -Hwnd $h -TimeoutMs 8000) }
    $st = Get-BvState $h
    Check ($st.Loaded -eq 1 -and $st.ChapterCount -eq 1 -and $st.UtteranceCount -eq 18) '命令行 --open 打开带空格路径的文件' "Loaded=$($st.Loaded) Ch=$($st.ChapterCount) Utt=$($st.UtteranceCount)"
} finally {
    if ($h -ne [IntPtr]::Zero) { Stop-BvInstance -Hwnd $h -Proc $p } elseif (-not $p.HasExited) { try { $p.Kill() } catch {} }
    $env:BOOKVOICE_NO_SINGLE_INSTANCE = $null
}

# ---------------------------------------------------------------------------
Write-Host "[9] 真实 PDF 大文件"
$bigPdf = 'D:\syn\share\大模型\大模型基础+完整版.pdf'
if ($Quick) {
    Write-Host '  [SKIP] -Quick 模式跳过真实 PDF 用例' -ForegroundColor Yellow
} elseif (-not (Test-Path -LiteralPath $bigPdf)) {
    Write-Host "  [SKIP] 找不到测试文件：$bigPdf" -ForegroundColor Yellow
} else {
    $cfgH = Join-Path $cfgRoot 'H'
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $inst = Open-File -CfgDir $cfgH -File $bigPdf -TimeoutMs 30000
    $h = $inst.Hwnd
    try {
        $st = Get-BvState $h
        Write-Host "  首屏打开耗时 $([int]$sw.ElapsedMilliseconds) ms（后台继续解析剩余页）"
        Check ($st.Loaded -eq 1) '大 PDF 打开成功' "Loaded=$($st.Loaded)"
        Check ($st.ChapterCount -eq 290) '大 PDF 章节数 = 290（按书签/页拆分）' "ChapterCount=$($st.ChapterCount)"
        $bgSw = [System.Diagnostics.Stopwatch]::StartNew()
        while ($bgSw.ElapsedMilliseconds -lt 30000) {
            $loading = Get-BvQuery -Hwnd $h -Name Loading
            if ($loading -eq 0) { break }
            Start-Sleep -Milliseconds 30
        }
        $st = Get-BvState $h
        Write-Host "  后台补全完成（总耗时 $([int]$sw.ElapsedMilliseconds) ms）"
        Check ($st.Loading -eq 0) '大 PDF 后台加载完成' "Loading=$($st.Loading)"
        Check ($st.UtteranceCount -gt 10000) '大 PDF 朗读句数 > 10000' "UtteranceCount=$($st.UtteranceCount)"
    } finally {
        Close-Bv $inst
    }
}

# ---------------------------------------------------------------------------
Write-Host "[10] 图片显示"
$imgCases = @(
    @{ File = 'sample_images.md';   Ch = 1; Img = 4; Loaded = 2; Cache = 1; Name = 'Markdown' },
    @{ File = 'sample_images.epub'; Ch = 2; Img = 1; Loaded = 1; Cache = 1; Name = 'EPUB' },
    @{ File = 'sample_images.pdf';  Ch = 1; Img = 1; Loaded = 1; Cache = 1; Name = 'PDF嵌入图' },
    @{ File = 'sample_scan.pdf';    Ch = 1; Img = 1; Loaded = 1; Cache = 1; Name = 'PDF扫描页' }
)
foreach ($c in $imgCases) {
    if (-not (Test-Path -LiteralPath (Join-Path $samples $c.File))) {
        Write-Host "  [SKIP] 找不到样本：$($c.File)" -ForegroundColor Yellow
        continue
    }
    $cfg = Join-Path $cfgRoot ('J_' + $c.Name)
    $inst = Open-File -CfgDir $cfg -File (Join-Path $samples $c.File)
    try {
        Start-Sleep -Milliseconds 700
        $st = Get-BvState $inst.Hwnd
        $ic = Get-BvQuery -Hwnd $inst.Hwnd -Name ImageCount
        $il = Get-BvQuery -Hwnd $inst.Hwnd -Name ImageLoaded
        $ib = Get-BvQuery -Hwnd $inst.Hwnd -Name ImageCache
        Check ($st.Loaded -eq 1 -and $st.ChapterCount -eq $c.Ch) "$($c.Name)：打开成功且章节数正确" "Loaded=$($st.Loaded) Ch=$($st.ChapterCount)"
        Check ($ic -eq $c.Img) "$($c.Name)：当前章节图片块数 = $($c.Img)" "ImageCount=$ic"
        Check ($il -eq $c.Loaded) "$($c.Name)：可显示图片数 = $($c.Loaded)" "ImageLoaded=$il"
        Check ($ib -eq $c.Cache) "$($c.Name)：位图已实际解码并缓存（相同图片复用同一缓存）" "ImageCache=$ib"
    } finally {
        Close-Bv $inst
    }
}

# ---------------------------------------------------------------------------
Write-Host "[11] 工具栏最近菜单命令"
$cfgRecent = Join-Path $cfgRoot 'RecentMenu'
New-Item -ItemType Directory -Path $cfgRecent -Force | Out-Null
$recentMd = Join-Path $samples 'sample.md'
$recentEpub = Join-Path $samples 'sample.epub'
$recentSeed = @"
[general]
fontSize=20
fontFamily=Microsoft YaHei
rate=0
sidebar=1
marginX=72
winX=60
winY=40
winW=1180
winH=820

[recent]
count=2
0.path=$recentMd
0.title=sample
0.percent=10
1.path=$recentEpub
1.title=sample
1.percent=20

[positions]
count=0
"@
[IO.File]::WriteAllText((Join-Path $cfgRecent 'config.ini'), $recentSeed, (New-Object System.Text.UTF8Encoding $false))
$inst = Open-File -CfgDir $cfgRecent -File $recentMd
$h = $inst.Hwnd
try {
    $st = Get-BvState $h
    Check ($st.Loaded -eq 1 -and $st.ChapterCount -eq 1) '最近菜单用例：初始打开 sample.md' "Loaded=$($st.Loaded) Ch=$($st.ChapterCount)"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2401)  # 最近菜单第 2 项 sample.epub
    $st = Wait-State $h { param($s) $s.ChapterCount -eq 3 }
    Check ($st.Loaded -eq 1 -and $st.ChapterCount -eq 3) '最近菜单命令 2401 打开 sample.epub' "Loaded=$($st.Loaded) Ch=$($st.ChapterCount)"
    [void](Send-BvMsg -Hwnd $h -Msg $WM_COMMAND -W 2401)  # 打开后列表置顶更新，第 2 项变为 sample.md
    $st = Wait-State $h { param($s) $s.ChapterCount -eq 1 }
    Check ($st.Loaded -eq 1 -and $st.ChapterCount -eq 1) '最近菜单打开后列表更新，2401 可切回 sample.md' "Loaded=$($st.Loaded) Ch=$($st.ChapterCount)"
} finally {
    Close-Bv $inst
}

# ---------------------------------------------------------------------------
Write-Host ''
Write-Host ("界面自动化回归结果：通过 {0} 项，失败 {1} 项" -f $script:passed, $script:failed) -ForegroundColor $(if ($script:failed -eq 0) { 'Green' } else { 'Red' })
if ($script:failed -gt 0) { exit 1 }
exit 0