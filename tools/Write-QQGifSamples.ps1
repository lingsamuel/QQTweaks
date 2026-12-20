# 两个原生控件回放共用的群图片缓存。缩略图和完整图都保留 GIF 字节。
param([string]$Directory)

$root = Split-Path -Parent $PSScriptRoot
$dir = [IO.Directory]::CreateDirectory((Join-Path $Directory 'Group2')).FullName
$source = Join-Path $root 'tests\animated.gif'
$gif = [Drawing.Image]::FromFile($source)
try {
    $first = [Drawing.Bitmap]::new($gif)
    try { $first.Save((Join-Path $dir 'pair_tmb.jpg'), [Drawing.Imaging.ImageFormat]::Gif) }
    finally { $first.Dispose() }
} finally { $gif.Dispose() }

foreach ($name in 'pair.gif', 'different.gif', 'animated_tmb.jpg', 'animated.gif') {
    Copy-Item -LiteralPath $source -Destination (Join-Path $dir $name)
}
foreach ($name in 'absent_tmb.jpg', 'still_tmb.jpg', 'still.gif', 'partial_tmb.jpg') {
    Copy-Item -LiteralPath (Join-Path $dir 'pair_tmb.jpg') -Destination (Join-Path $dir $name)
}
Copy-Item -LiteralPath (Join-Path $Directory 'sample.gif') -Destination (Join-Path $dir 'different_tmb.jpg')
# 保留完整首帧和部分后续帧，模拟仍在写入的原图。
$bytes = [IO.File]::ReadAllBytes($source)
[IO.File]::WriteAllBytes((Join-Path $dir 'partial.gif'), $bytes[0..($bytes.Length - 12)])
