# 隔离回放原生聊天图片控件，依赖 WIC WebP 解码器和已构建的测试程序。
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$BinDir,
    [switch]$WithFix
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$probe = Join-Path $root 'build\image-probe.exe'
$bin = (Get-Item -LiteralPath $BinDir).FullName
# 测试需要直接调用非导出入口，先匹配原生模块。
$manifest = Join-Path $root 'docs\research\2026-12-19\modules.sha256'
$expected = (Get-Content -LiteralPath $manifest | Where-Object { $_ -match '  AFCtrl\.dll$' }) -split ' '
if ((Get-FileHash -LiteralPath (Join-Path $bin 'AFCtrl.dll')).Hash -ne $expected[0]) {
    throw 'AFCtrl.dll 与测试布局不匹配。'
}

# 磁盘上创建的是 PNG，文件名与群图片样本一致。通过颜色区分图片。
Add-Type -AssemblyName System.Drawing
function Write-Picture([string]$Name, [int]$Index, [int]$Width, [int]$Height) {
    $image = [Drawing.Bitmap]::new($Width, $Height)
    try {
        $canvas = [Drawing.Graphics]::FromImage($image)
        try { $canvas.Clear([Drawing.Color]::FromArgb(10, $Index, 85)) }
        finally { $canvas.Dispose() }
        $image.Save((Join-Path $work $Name), [Drawing.Imaging.ImageFormat]::Png)
    } finally { $image.Dispose() }
}

$work = [IO.Directory]::CreateDirectory((Join-Path $root ('.tmp\' + [guid]::NewGuid().ToString('N')))).FullName
$oldTemp, $oldTmp = $env:TEMP, $env:TMP
try {
    $env:TEMP = $env:TMP = $work
    $samples = & (Join-Path $PSScriptRoot 'Get-QQImageSamples.ps1')
    foreach ($format in $samples.Keys) {
        $name = if ($format -eq 'png-as-jpg') { 'png.jpg' } else { "sample.$format" }
        [IO.File]::WriteAllBytes((Join-Path $work $name), [Convert]::FromBase64String($samples[$format]))
    }
    # Pillow 生成的单帧 GIF、透明 VP8L 和双帧 WebP。
    $extra = @{
        'sample.gif' = 'R0lGODdhEAAQAIEAAK0O0QAAAAAAAAAAACwAAAAAEAAQAEAIHQABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFgQEBADs='
        'alpha.jpg' = 'UklGRh4AAABXRUJQVlA4TBEAAAAvD8ADEAdQh7Y2un+BiOh/AAA='
        'anim.webp' = 'UklGRoYAAABXRUJQVlA4WAoAAAACAAAADwAADwAAQU5JTQYAAAAAAAAAAABBTk1GKgAAAAAAAAAAAA8AAA8AACwBAAJWUDhMEQAAAC8PwAMAB1CHtja6/4GI6H8AAEFOTUYoAAAAAAAAAAAADwAADwAALAEAAFZQOEwPAAAALw/AAwAH0P+I/gciov8BAA=='
    }
    foreach ($name in $extra.Keys) {
        [IO.File]::WriteAllBytes((Join-Path $work $name), [Convert]::FromBase64String($extra[$name]))
    }
    $broken = [Convert]::FromBase64String($samples.webp)[0..31]
    [IO.File]::WriteAllBytes((Join-Path $work 'broken.webp'), $broken)
    foreach ($i in 0..5) { Write-Picture "${i}_tmb.jpg" $i 1280 720 }
    Write-Picture '0.jpg' 0 3840 2160
    Write-Picture 'errorBmp.png' 255 16 16
    [IO.File]::WriteAllBytes((Join-Path $work 'bad.jpg'), [byte[]](137,80,78,71,13,10,26,10))
    $arguments = @($bin, $work)
    if ($WithFix) { $arguments += (Join-Path $root 'build\QQTweaks.dll') }
    & (Join-Path $PSScriptRoot 'Write-QQGifSamples.ps1') $work
    $before = Get-ChildItem -File -Recurse $work | Get-FileHash
    & $probe @arguments
    if ($LASTEXITCODE -ne 0) { throw "原生控件检查失败，退出码 $LASTEXITCODE" }
    $after = Get-ChildItem -File -Recurse $work | Get-FileHash
    if (Compare-Object $before $after -Property Path,Hash) { throw '合成文件被改写。' }
} finally {
    $env:TEMP, $env:TMP = $oldTemp, $oldTmp
    [IO.Directory]::Delete($work, $true)
}
