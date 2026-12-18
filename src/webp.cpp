#include "images.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <memory>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<BYTE>;

// WIC 可在已有 STA 或 MTA 上使用。只平衡本次成功的初始化。
struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Apartment() {
        if (SUCCEEDED(result))
            CoUninitialize();
    }
};

bool encodePng(Bytes &source, Bytes &output) {
    Apartment com;
    if (FAILED(com.result) && com.result != RPC_E_CHANGED_MODE)
        return false;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> input;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> png;
    UINT frames, width, height;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&input)) ||
        FAILED(input->InitializeFromMemory(source.data(), source.size())) ||
        FAILED(factory->CreateDecoderFromStream(input.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                &decoder)) ||
        FAILED(decoder->GetFrameCount(&frames)) || frames != 1 || FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(frame->GetSize(&width, &height)))
        return false;

    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&png, nullptr)) || FAILED(png->Initialize(nullptr)) ||
        FAILED(png->SetSize(width, height)) || FAILED(png->SetPixelFormat(&format)) ||
        FAILED(png->WriteSource(frame.Get(), nullptr)) || FAILED(png->Commit()) ||
        FAILED(encoder->Commit()))
        return false;
    STATSTG stat{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > LONG_MAX ||
        FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr)))
        return false;
    output.resize(stat.cbSize.LowPart);
    ULONG count;
    return SUCCEEDED(stream->Read(output.data(), output.size(), &count)) && count &&
           count == output.size();
}

// arkIOStub 按字节读，CxFile 采用 fread 式接口。两者的 seek 返回值语义不同。
struct Stub {
    unsigned (*read)(void *, void *, unsigned);
    void *write;
    long (*tell)(void *);
    int (*seek)(void *, long, int);
    int (*eof)(void *);
    void *flush;
    void *context;

    unsigned take(void *buffer, unsigned n) {
        return read(context, buffer, n);
    }
    long position() {
        return tell(context);
    }
    void rewind(long n) {
        seek(context, n, SEEK_SET);
    }
};

struct CxFile {
    void **methods;
    unsigned take(void *buffer, unsigned n) {
        using Read = unsigned(__thiscall *)(CxFile *, void *, unsigned, unsigned);
        return reinterpret_cast<Read>(methods[2])(this, buffer, 1, n);
    }
    long position() {
        return reinterpret_cast<long(__thiscall *)(CxFile *)>(methods[5])(this);
    }
    void rewind(long n) {
        reinterpret_cast<bool(__thiscall *)(CxFile *, long, int)>(methods[4])(this, n, SEEK_SET);
    }
};

// 两个原生探测器在无法识别时都退回探测起点。失败时也恢复调用者的流位置。
// 逐块读取，不能用未经核实的 RIFF 声明长度直接分配 x86 地址空间。
template <class File> bool convert(File &file, Bytes &png) {
    const long start = file.position();
    if (start < 0)
        return false;
    struct Restore {
        File &file;
        long offset;
        ~Restore() {
            file.rewind(offset);
        }
    } restore{file, start};
    BYTE header[21];
    if (file.take(header, sizeof(header)) != sizeof(header) || memcmp(header, "RIFF", 4) ||
        memcmp(header + 8, "WEBP", 4))
        return false;
    // VP8X 的动画标记必须单独判断，部分系统解码器只报告第一帧。
    if (!memcmp(header + 12, "VP8X", 4)) {
        if (header[20] & 2)
            return false;
    } else if (memcmp(header + 12, "VP8 ", 4) && memcmp(header + 12, "VP8L", 4))
        return false;
    DWORD size;
    memcpy(&size, header + 4, 4);
    if (size < sizeof(header) - 8 || size > LONG_MAX - 8)
        return false;
    size += 8;
    Bytes data(header, header + sizeof(header));
    while (data.size() < size) {
        unsigned offset = data.size();
        unsigned n = std::min<unsigned>(size - offset, 65536);
        data.resize(offset + n);
        if (file.take(data.data() + offset, n) != n)
            return false;
    }
    return encodePng(data, png);
}

struct Decoder {
    BYTE options[0x44];
    DWORD type;
    Stub *input;
    void *codec;
    int state;
};
static_assert(sizeof(Decoder) == 0x54);
int (*readInfo)(Decoder *);
void (*destroy)(Decoder *);
bool(__thiscall *decodeFile)(void *, CxFile *, DWORD);
bool(__thiscall *decodeBytes)(void *, BYTE *, DWORD, DWORD);

// arkReadImageFrame 在读信息后才消费像素。每个解码器独占 PNG，
// 原始输入流由 QQ 自己持有，不能把临时字节或栈上对象交给后续读帧。
struct PngStream {
    Stub input{read, nullptr, tell, seek, eof, nullptr, this};
    Bytes bytes;
    long offset = 0;
    Decoder *owner = nullptr;
    PngStream *next = nullptr;

    static unsigned read(void *p, void *out, unsigned n) {
        auto &s = *static_cast<PngStream *>(p);
        n = std::min<unsigned>(n, s.bytes.size() - s.offset);
        memcpy(out, s.bytes.data() + s.offset, n);
        s.offset += n;
        return n;
    }
    static long tell(void *p) {
        return static_cast<PngStream *>(p)->offset;
    }
    static int seek(void *p, long delta, int whence) {
        auto &s = *static_cast<PngStream *>(p);
        long long pos = delta;
        if (whence == SEEK_CUR)
            pos += s.offset;
        else if (whence == SEEK_END)
            pos += s.bytes.size();
        else if (whence != SEEK_SET)
            return -1;
        if (pos < 0 || pos > static_cast<long>(s.bytes.size()))
            return -1;
        s.offset = static_cast<long>(pos);
        return 0;
    }
    static int eof(void *p) {
        auto &s = *static_cast<PngStream *>(p);
        return static_cast<unsigned>(s.offset) == s.bytes.size();
    }
};

// AFCtrl 有先释放原始 stub 再销毁解码器的路径，销毁时不能解引用外部 stub。
SRWLOCK lock = SRWLOCK_INIT;
PngStream *streams;

int compatibleInfo(Decoder *d) {
    const bool fresh = d && !d->state;
    int ok = readInfo(d);
    if (ok || !fresh || d->codec || !d->input || !d->input->tell)
        return ok;
    try {
        auto png = std::make_unique<PngStream>();
        if (!convert(*d->input, png->bytes))
            return 0;
        Decoder failed = *d;
        d->input = &png->input;
        d->state = 0;
        if (!readInfo(d)) {
            destroy(d);
            *d = failed;
            return 0;
        }
        png->owner = d;
        AcquireSRWLockExclusive(&lock);
        png->next = streams;
        streams = png.release();
        ReleaseSRWLockExclusive(&lock);
        return 1;
    } catch (...) {
        return 0;
    }
}

void compatibleDestroy(Decoder *d) {
    PngStream *png = nullptr;
    AcquireSRWLockExclusive(&lock);
    for (auto link = &streams; *link; link = &(*link)->next) {
        if ((*link)->owner == d) {
            png = *link;
            *link = png->next;
            break;
        }
    }
    ReleaseSRWLockExclusive(&lock);
    destroy(d);
    delete png;
}

bool __thiscall compatibleDecode(void *self, CxFile *file, DWORD type) {
    if (decodeFile(self, file, type))
        return true;
    if (type || !file)
        return false;
    try {
        Bytes png;
        return convert(*file, png) && decodeBytes(self, png.data(), png.size(), 0);
    } catch (...) {
        return false;
    }
}
} // namespace

bool prepareWebP(HMODULE ark, HMODULE ximage) {
    decodeBytes =
        reinterpret_cast<decltype(decodeBytes)>(GetProcAddress(ximage, "?Decode@CxImage@@QAE_NPAEKK@Z"));
    return decodeBytes &&
           MH_CreateHookApi(L"arkImage.dll", "arkDestroyDecoder",
                            reinterpret_cast<void *>(compatibleDestroy),
                            reinterpret_cast<void **>(&destroy)) == MH_OK &&
           MH_CreateHook(reinterpret_cast<void *>(GetProcAddress(ark, "arkReadImageInfo")),
                         reinterpret_cast<void *>(compatibleInfo),
                         reinterpret_cast<void **>(&readInfo)) == MH_OK &&
           MH_CreateHookApi(L"xImage.dll", "?Decode@CxImage@@QAE_NPAVCxFile@@K@Z",
                            reinterpret_cast<void *>(compatibleDecode),
                            reinterpret_cast<void **>(&decodeFile)) == MH_OK;
}
