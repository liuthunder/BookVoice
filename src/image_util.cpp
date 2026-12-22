#include "image_util.h"

#include <windows.h>

#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <mutex>

namespace bv {

namespace {

using Microsoft::WRL::ComPtr;

IWICImagingFactory* WicFactory() {
    // 每个线程使用独立的 WIC 工厂，避免多个线程共享 COM 对象。
    thread_local IWICImagingFactory* factory = nullptr;
    thread_local bool tried = false;
    if (!tried) {
        tried = true;
        // 控制台单元测试进程可能尚未初始化 COM；这里忽略失败（若已初始化会返回 RPC_E_CHANGED_MODE）。
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IWICImagingFactory* created = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&created)))) {
            factory = created;
        }
    }
    return factory;
}

}  // namespace

bool DecodeImageSize(const std::vector<uint8_t>& bytes, int& width, int& height) {
    width = 0;
    height = 0;
    if (bytes.empty() || bytes.size() > kMaxImageBytes) {
        return false;
    }
    IWICImagingFactory* wic = WicFactory();
    if (wic == nullptr) {
        return false;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) {
        return false;
    }
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size())))) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return false;
    }
    UINT w = 0;
    UINT h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
        return false;
    }
    width = static_cast<int>(w);
    height = static_cast<int>(h);
    return true;
}

bool EncodeBgraToPng(const uint8_t* bgra, int width, int height, int stride, std::vector<uint8_t>& out) {
    out.clear();
    if (bgra == nullptr || width <= 0 || height <= 0 || stride < width * 4) {
        return false;
    }
    IWICImagingFactory* wic = WicFactory();
    if (wic == nullptr) {
        return false;
    }
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(wic->CreateBitmapFromMemory(static_cast<UINT>(width), static_cast<UINT>(height),
                                           GUID_WICPixelFormat32bppBGRA, static_cast<UINT>(stride),
                                           static_cast<UINT>(stride) * static_cast<UINT>(height),
                                           const_cast<BYTE*>(bgra), &bitmap))) {
        return false;
    }

    HGLOBAL hglobal = nullptr;
    ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memStream))) {
        return false;
    }
    ComPtr<IWICStream> wicStream;
    if (FAILED(wic->CreateStream(&wicStream)) || FAILED(wicStream->InitializeFromIStream(memStream.Get()))) {
        return false;
    }
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(wicStream.Get(), WICBitmapEncoderNoCache))) {
        return false;
    }
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&frame, &props)) || FAILED(frame->Initialize(props.Get())) ||
        FAILED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)))) {
        return false;
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&format)) || FAILED(frame->WriteSource(bitmap.Get(), nullptr)) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit())) {
        return false;
    }

    STATSTG stat{};
    if (FAILED(memStream->Stat(&stat, STATFLAG_NONAME))) {
        return false;
    }
    const size_t size = static_cast<size_t>(stat.cbSize.QuadPart);
    if (size == 0) {
        return false;
    }
    if (FAILED(GetHGlobalFromStream(memStream.Get(), &hglobal)) || hglobal == nullptr) {
        return false;
    }
    const void* data = GlobalLock(hglobal);
    if (data == nullptr) {
        return false;
    }
    const uint8_t* p = static_cast<const uint8_t*>(data);
    out.assign(p, p + size);
    GlobalUnlock(hglobal);
    return !out.empty();
}

}  // namespace bv