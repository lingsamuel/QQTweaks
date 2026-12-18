Add-Type -AssemblyName PresentationCore

# 两份 16×16 纯色测试数据由 FFmpeg 的 color 输入编码，不使用 QQ 缓存。
$samples = [ordered]@{
    jpg = '/9j/4AAQSkZJRgABAgAAAQABAAD//gAQTGF2YzYzLjI0LjEwMAD/2wBDAAgEBAQEBAUFBQUFBQYGBgYGBgYGBgYGBgYHBwcICAgHBwcGBgcHCAgICAkJCQgICAgJCQoKCgwMCwsODg4RERT/xABMAAEBAAAAAAAAAAAAAAAAAAAABAEBAQAAAAAAAAAAAAAAAAAABQYQAQAAAAAAAAAAAAAAAAAAAAARAQAAAAAAAAAAAAAAAAAAAAD/wAARCAAQABADASIAAhEAAxEA/9oADAMBAAIRAxEAPwCEA+kX/9k='
    webp = 'UklGRjYAAABXRUJQVlA4ICoAAACQAQCdASoQABAAAgA0JaACdLoAA5gA/uLgv7gzPq6pn/ylfuy9JOjwAAA='
}

# 用系统解码器读取同一份 WebP，再通过 PNG 检查 QQ 的兼容路径。
$stream = [IO.MemoryStream]::new([Convert]::FromBase64String($samples.webp), $false)
$target = [IO.MemoryStream]::new()
try {
    $decoder = [Windows.Media.Imaging.BitmapDecoder]::Create($stream, 'PreservePixelFormat', 'OnLoad')
    $encoder = [Windows.Media.Imaging.PngBitmapEncoder]::new()
    $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create([Windows.Media.Imaging.BitmapSource]$decoder.Frames[0]))
    $encoder.Save($target)
    $samples.png = [Convert]::ToBase64String($target.ToArray())
    # 群聊中观察到扩展名为 .jpg 的 PNG 缩略图，复用同一份字节做对照。
    $samples['png-as-jpg'] = $samples.png
} finally {
    $stream.Dispose()
    $target.Dispose()
}

return $samples
