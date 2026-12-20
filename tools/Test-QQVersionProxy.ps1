# 隔离验证 version.dll 代理：导出表一致性、应用目录优先加载、非目标进程门控、
# 模拟 QQ 启动顺序的分阶段自动 Hook，以及完整 WebP 与多图替换回归。
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$BinDir
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$probeSrc = Join-Path $root 'build\image-probe.exe'
$proxySrc = Join-Path $root 'build\version.dll'
$bin = (Get-Item -LiteralPath $BinDir).FullName

$manifest = Join-Path $root 'docs\research\2026-12-19\modules.sha256'
$expected = (Get-Content -LiteralPath $manifest | Where-Object { $_ -match '  AFCtrl\.dll$' }) -split ' '
if ((Get-FileHash -LiteralPath (Join-Path $bin 'AFCtrl.dll')).Hash -ne $expected[0]) {
    throw 'AFCtrl.dll 与测试布局不匹配。'
}

Add-Type -AssemblyName System.Drawing
function Write-Picture([string]$Dir, [string]$Name, [int]$Index, [int]$Width, [int]$Height) {
    $image = [Drawing.Bitmap]::new($Width, $Height)
    try {
        $canvas = [Drawing.Graphics]::FromImage($image)
        try { $canvas.Clear([Drawing.Color]::FromArgb(10, $Index, 85)) }
        finally { $canvas.Dispose() }
        $image.Save((Join-Path $Dir $Name), [Drawing.Imaging.ImageFormat]::Png)
    } finally { $image.Dispose() }
}

$work = [IO.Directory]::CreateDirectory((Join-Path $root ('.tmp\' + [guid]::NewGuid().ToString('N')))).FullName
$appDir = [IO.Directory]::CreateDirectory((Join-Path $work 'app')).FullName
$samplesDir = [IO.Directory]::CreateDirectory((Join-Path $work 'samples')).FullName
$oldTemp, $oldTmp = $env:TEMP, $env:TMP
$oldProxyTest = $env:QQTWEAKS_PROXY_TEST
try {
    $env:TEMP = $env:TMP = $work
    Copy-Item -LiteralPath $probeSrc -Destination (Join-Path $appDir 'image-probe.exe')
    Copy-Item -LiteralPath $proxySrc -Destination (Join-Path $appDir 'version.dll')
    $probe = Join-Path $appDir 'image-probe.exe'

    $samples = & (Join-Path $PSScriptRoot 'Get-QQImageSamples.ps1')
    foreach ($format in $samples.Keys) {
        $name = if ($format -eq 'png-as-jpg') { 'png.jpg' } else { "sample.$format" }
        [IO.File]::WriteAllBytes((Join-Path $samplesDir $name), [Convert]::FromBase64String($samples[$format]))
    }
    $extra = @{
        'sample.gif' = 'R0lGODdhEAAQAIEAAK0O0QAAAAAAAAAAACwAAAAAEAAQAEAIHQABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFgQEBADs='
        'alpha.jpg' = 'UklGRh4AAABXRUJQVlA4TBEAAAAvD8ADEAdQh7Y2un+BiOh/AAA='
        'anim.webp' = 'UklGRoYAAABXRUJQVlA4WAoAAAACAAAADwAADwAAQU5JTQYAAAAAAAAAAABBTk1GKgAAAAAAAAAAAA8AAA8AACwBAAJWUDhMEQAAAC8PwAMAB1CHtja6/4GI6H8AAEFOTUYoAAAAAAAAAAAADwAADwAALAEAAFZQOEwPAAAALw/AAwAH0P+I/gciov8BAA=='
    }
    foreach ($name in $extra.Keys) {
        [IO.File]::WriteAllBytes((Join-Path $samplesDir $name), [Convert]::FromBase64String($extra[$name]))
    }
    $broken = [Convert]::FromBase64String($samples.webp)[0..31]
    [IO.File]::WriteAllBytes((Join-Path $samplesDir 'broken.webp'), $broken)
    foreach ($i in 0..5) { Write-Picture $samplesDir "${i}_tmb.jpg" $i 1280 720 }
    Write-Picture $samplesDir '0.jpg' 0 3840 2160
    Write-Picture $samplesDir 'errorBmp.png' 255 16 16
    [IO.File]::WriteAllBytes((Join-Path $samplesDir 'bad.jpg'), [byte[]](137,80,78,71,13,10,26,10))

    & (Join-Path $PSScriptRoot 'Write-QQGifSamples.ps1') $samplesDir
    $before = Get-ChildItem -File -Recurse $samplesDir | Get-FileHash

    # 1. 非目标进程门控：用短名 "version.dll" 触发应用目录优先加载，验证纯透传且不安装钩子。
    Remove-Item Env:QQTWEAKS_PROXY_TEST -ErrorAction SilentlyContinue
    Write-Host '=== Case 1: proxy-guard (non-QQ process passthrough) ==='
    & $probe $bin $samplesDir 'proxy-guard:version.dll'
    if ($LASTEXITCODE -ne 0) { throw "proxy-guard 失败，退出码 $LASTEXITCODE" }

    # 2. 模拟 QQ.exe 启动顺序：先加载应用目录 version.dll，再分阶段加载图片模块并自动生效。
    $env:QQTWEAKS_PROXY_TEST = '1'
    Write-Host '=== Case 2: proxy-early (staged load auto-hook) ==='
    & $probe $bin $samplesDir 'proxy-early:version.dll'
    if ($LASTEXITCODE -ne 0) { throw "proxy-early 失败，退出码 $LASTEXITCODE" }

    # 3. 晚加载顺序：目标图片模块（连同系统 version.dll）已在进程中，随后按路径加载代理 DLL 自动生效。
    Write-Host '=== Case 3: proxy-late (already-loaded modules auto-hook) ==='
    $proxyFull = Join-Path $appDir 'version.dll'
    & $probe $bin $samplesDir "proxy-late:$proxyFull"
    if ($LASTEXITCODE -ne 0) { throw "proxy-late 失败，退出码 $LASTEXITCODE" }

    $after = Get-ChildItem -File -Recurse $samplesDir | Get-FileHash
    if (Compare-Object $before $after -Property Path,Hash) { throw '合成文件被改写。' }
    Write-Host 'All version.dll proxy checks passed.'
} finally {
    if ($null -eq $oldProxyTest) {
        Remove-Item Env:QQTWEAKS_PROXY_TEST -ErrorAction SilentlyContinue
    } else {
        $env:QQTWEAKS_PROXY_TEST = $oldProxyTest
    }
    $env:TEMP, $env:TMP = $oldTemp, $oldTmp
    [IO.Directory]::Delete($work, $true)
}
