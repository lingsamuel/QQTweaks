#include "images.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <cstring>
#include <string>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

struct Locked {
    HGLOBAL handle;
    BYTE *bytes;
    explicit Locked(HGLOBAL h) : handle(h), bytes(static_cast<BYTE *>(GlobalLock(h))) {}
    ~Locked() {
        if (bytes)
            GlobalUnlock(handle);
    }
};

// GlobalSize 可能包含分配器补齐的尾部。按块长度找到完整 IEND，避免写入无关字节，
// 也不把解码器尚能读出像素的截断文件交给 QQ。
DWORD pngLength(const BYTE *bytes, DWORD size) {
    if (size < 8 || memcmp(bytes, "\x89PNG\r\n\x1a\n", 8))
        return 0;
    DWORD offset = 8;
    while (size - offset >= 12) {
        DWORD length;
        memcpy(&length, bytes + offset, 4);
        length = _byteswap_ulong(length);
        if (length > size - offset - 12)
            return 0;
        if (!memcmp(bytes + offset + 4, "IEND", 4)) {
            // 空 IEND 块的 CRC 固定，分配器的尾部补零不能替代缺失的内容。
            if (length || memcmp(bytes + offset + 8, "\xae\x42\x60\x82", 4))
                return 0;
            return offset + 12;
        }
        offset += length + 12;
    }
    return 0;
}

// CF_BITMAP 由 WIC 读取。只有 CF_DIB 时，识别无色表的普通 24/32 位 RGB，
// 保留原行序，按位图头的方向与 PNG 对照。
ComPtr<IWICBitmap> readBitmap(IWICImagingFactory *factory, const STGMEDIUM &medium,
                             UINT width, UINT height, bool &bottomUp) {
    ComPtr<IWICBitmap> bitmap;
    if (medium.tymed == TYMED_GDI) {
        BITMAP info{};
        if (!GetObjectW(medium.hBitmap, sizeof(info), &info) ||
            info.bmWidth != static_cast<LONG>(width) || info.bmHeight != static_cast<LONG>(height) ||
            FAILED(factory->CreateBitmapFromHBITMAP(medium.hBitmap, nullptr, WICBitmapIgnoreAlpha, &bitmap)))
            return nullptr;
        return bitmap;
    }

    Locked dib(medium.hGlobal);
    DWORD size = GlobalSize(medium.hGlobal);
    if (!dib.bytes || size < sizeof(BITMAPINFOHEADER))
        return nullptr;
    auto &info = *reinterpret_cast<const BITMAPINFOHEADER *>(dib.bytes);
    if (info.biSize < sizeof(info) || info.biSize > size || info.biWidth != static_cast<LONG>(width) ||
        (info.biHeight != static_cast<LONG>(height) && info.biHeight != -static_cast<LONG>(height)) ||
        info.biPlanes != 1 || info.biCompression != BI_RGB || info.biClrUsed ||
        (info.biBitCount != 24 && info.biBitCount != 32))
        return nullptr;
    bottomUp = info.biHeight > 0;
    UINT stride = (width * (info.biBitCount / 8) + 3) & ~3u;
    auto &format = info.biBitCount == 24 ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGR;
    if (height > (size - info.biSize) / stride ||
        FAILED(factory->CreateBitmapFromMemory(width, height, format, stride, stride * height,
                                               dib.bytes + info.biSize, &bitmap)))
        return nullptr;
    return bitmap;
}

// 原色和预乘色都是常见剪贴板编码。整张图必须符合其中一种，不能逐像素混用。
// 位图的第 4 字节可能是保留位，只用 PNG 判断真实透明度。
bool matchesTransparentPng(IWICImagingFactory *factory, IWICBitmapFrameDecode *frame,
                           const STGMEDIUM &medium) {
    UINT width, height;
    if (FAILED(frame->GetSize(&width, &height)) || !width || !height ||
        width > UINT_MAX / 4 || height > INT_MAX)
        return false;
    bool bottomUp = false;
    auto bitmap = readBitmap(factory, medium, width, height, bottomUp);
    ComPtr<IWICBitmapSource> png, preview;
    if (!bitmap || FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame, &png)) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGR, bitmap.Get(), &preview)))
        return false;
    const UINT stride = width * 4;
    std::vector<BYTE> colors(stride), pixels(stride);
    bool transparent = false, straight = true, premultiplied = true;
    WICRect row{0, 0, static_cast<INT>(width), 1};
    for (int y = 0; y < static_cast<int>(height); ++y) {
        row.Y = y;
        if (FAILED(png->CopyPixels(&row, stride, stride, colors.data())))
            return false;
        row.Y = bottomUp ? height - 1 - y : y;
        if (FAILED(preview->CopyPixels(&row, stride, stride, pixels.data())))
            return false;
        for (UINT x = 0; x < stride; x += 4) {
            BYTE alpha = colors[x + 3];
            transparent |= alpha != 255;
            for (UINT i = x; i < x + 3; ++i) {
                straight &= pixels[i] == colors[i];
                premultiplied &= pixels[i] == (colors[i] * alpha + 127) / 255;
            }
            if (!straight && !premultiplied)
                return false;
        }
    }
    return transparent;
}
} // namespace

bool saveTransparentPng(HGLOBAL png, const STGMEDIUM &bitmap, const wchar_t *path) {
    Locked source(png);
    DWORD size = source.bytes ? pngLength(source.bytes, GlobalSize(png)) : 0;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (!size || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(source.bytes, size)) ||
        FAILED(factory->CreateDecoder(GUID_ContainerFormatPng, nullptr, &decoder)) ||
        FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrame(0, &frame)) || !matchesTransparentPng(factory.Get(), frame.Get(), bitmap))
        return false;

    // 只写入自己新建的文件。全部写完并关闭后，编辑器才能按路径读取。
    auto create = [path] {
        return CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    HANDLE file = create();
    if (file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PATH_NOT_FOUND) {
        // QQ 在第一次保存粘贴图片时才创建 RichOle。只补这一层目录。
        auto separator = wcsrchr(path, L'\\');
        if (!separator)
            return false;
        std::wstring folder(path, separator - path);
        if (CreateDirectoryW(folder.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS)
            file = create();
    }
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written;
    bool ok = WriteFile(file, source.bytes, size, &written, nullptr) && written == size;
    if (!CloseHandle(file) || !ok) {
        DeleteFileW(path);
        return false;
    }
    return true;
}
