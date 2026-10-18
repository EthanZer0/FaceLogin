#include "fl/camera.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <dshow.h>
#include <wrl/client.h>
#include <opencv2/imgproc.hpp>
#include <source_location>
#include <cstdio>
using Microsoft::WRL::ComPtr;
namespace fl
{
namespace
{
void Hr(HRESULT h, const std::source_location &where = std::source_location::current())
{
    if (FAILED(h))
    {
        char code[11];
        std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(h));
        throw std::runtime_error(std::string("camera.failure:") + code +
                                 ";line=" + std::to_string(where.line()));
    }
}
struct ActivationList
{
    IMFActivate **items = nullptr;
    UINT32 count = 0;
    ActivationList()
    {
        ComPtr<IMFAttributes> a;
        Hr(MFCreateAttributes(&a, 1));
        Hr(a->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));
        Hr(MFEnumDeviceSources(a.Get(), &items, &count));
    }
    ~ActivationList()
    {
        for (UINT32 k = 0; k < count; k++)
            items[k]->Release();
        CoTaskMemFree(items);
    }
};
std::string Attribute(IMFAttributes *a, REFGUID key)
{
    wchar_t *s = nullptr;
    UINT32 n = 0;
    Hr(a->GetAllocatedString(key, &s, &n));
    auto r = Utf8(std::wstring_view(s, n));
    CoTaskMemFree(s);
    return r;
}
// SampleGrabber's public COM ABI (qedit.h is no longer in the Windows SDK).
struct __declspec(uuid("6B652FFF-11FE-4fce-92AD-0266B5D7C78F")) Grabber : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long *, long *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample **) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(IUnknown *, long) = 0;
};
const GUID GrabberClass{0xc1f400a0, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
const GUID NullRenderer{0xc1f400a4, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
void FreeMedia(AM_MEDIA_TYPE &t)
{
    if (t.cbFormat)
        CoTaskMemFree(t.pbFormat);
    if (t.pUnk)
        t.pUnk->Release();
}
} // namespace
struct Camera::Impl
{
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFSourceReader> reader;
    UINT32 width = 0, height = 0;
    LONG stride = 0;
    ComPtr<IGraphBuilder> graph;
    ComPtr<IMediaControl> control;
    ComPtr<Grabber> grabber;
    LONG dsWidth = 0, dsHeight = 0;
    bool dsBottomUp = true;
    ~Impl()
    {
        if (control)
            control->Stop();
        if (source)
            source->Shutdown();
        MFShutdown();
        CoUninitialize();
    }
    void DirectShow(const std::string &id)
    {
        ComPtr<ICreateDevEnum> devices;
        Hr(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices)));
        ComPtr<IEnumMoniker> enumerator;
        if (devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &enumerator, 0) != S_OK)
            throw std::runtime_error("camera.unavailable");
        ComPtr<IMoniker> moniker;
        ComPtr<IBaseFilter> capture;
        while (enumerator->Next(1, &moniker, nullptr) == S_OK)
        {
            ComPtr<IPropertyBag> properties;
            Hr(moniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&properties)));
            VARIANT value;
            VariantInit(&value);
            auto hr = properties->Read(L"DevicePath", &value, nullptr);
            bool selected = id.empty() || (SUCCEEDED(hr) && value.vt == VT_BSTR &&
                                           _wcsicmp(value.bstrVal, Wide(id).c_str()) == 0);
            VariantClear(&value);
            if (selected)
            {
                Hr(moniker->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&capture)));
                break;
            }
            moniker.Reset();
        }
        if (!capture)
            throw std::runtime_error("camera.notFound");
        Hr(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)));
        ComPtr<ICaptureGraphBuilder2> builder;
        Hr(CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                            IID_PPV_ARGS(&builder)));
        Hr(builder->SetFiltergraph(graph.Get()));
        Hr(graph->AddFilter(capture.Get(), L"Camera"));
        ComPtr<IBaseFilter> filter, renderer;
        Hr(CoCreateInstance(GrabberClass, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&filter)));
        Hr(filter.As(&grabber));
        AM_MEDIA_TYPE type{};
        type.majortype = MEDIATYPE_Video;
        type.subtype = MEDIASUBTYPE_RGB24;
        type.formattype = FORMAT_VideoInfo;
        Hr(grabber->SetMediaType(&type));
        Hr(grabber->SetBufferSamples(TRUE));
        Hr(graph->AddFilter(filter.Get(), L"Capture"));
        Hr(CoCreateInstance(NullRenderer, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&renderer)));
        Hr(graph->AddFilter(renderer.Get(), L"Sink"));
        Hr(builder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, capture.Get(), filter.Get(),
                                 renderer.Get()));
        Hr(grabber->GetConnectedMediaType(&type));
        if (type.formattype != FORMAT_VideoInfo || type.cbFormat < sizeof(VIDEOINFOHEADER))
        {
            FreeMedia(type);
            throw std::runtime_error("camera.format");
        }
        auto *info = reinterpret_cast<VIDEOINFOHEADER *>(type.pbFormat);
        dsWidth = info->bmiHeader.biWidth;
        dsHeight = abs(info->bmiHeader.biHeight);
        dsBottomUp = info->bmiHeader.biHeight > 0;
        FreeMedia(type);
        if (dsWidth <= 0 || dsHeight <= 0 || dsWidth > 8192 || dsHeight > 8192)
            throw std::runtime_error("camera.dimensions");
        Hr(graph.As(&control));
        Hr(control->Run());
    }
};
Camera::Camera() : impl_(std::make_unique<Impl>())
{
    Hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    Hr(MFStartup(MF_VERSION));
}
Camera::~Camera() = default;
std::vector<CameraDevice> Camera::Devices()
{
    Hr(MFStartup(MF_VERSION));
    std::vector<CameraDevice> result;
    try
    {
        ActivationList list;
        for (UINT32 k = 0; k < list.count; k++)
            result.push_back(
                {Attribute(list.items[k], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK),
                 Attribute(list.items[k], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME)});
    }
    catch (...)
    {
        MFShutdown();
        throw;
    }
    MFShutdown();
    return result;
}
void Camera::Open(const std::string &id)
{
    try
    {
        ActivationList list;
        IMFActivate *selected = nullptr;
        for (UINT32 k = 0; k < list.count; k++)
        {
            if (id.empty() ||
                Attribute(list.items[k], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK) == id)
            {
                selected = list.items[k];
                break;
            }
        }
        if (!selected)
            throw std::runtime_error("camera.notFound");
        Hr(selected->ActivateObject(IID_PPV_ARGS(&impl_->source)));
        ComPtr<IMFAttributes> a;
        Hr(MFCreateAttributes(&a, 2));
        Hr(a->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE));
        Hr(a->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, FALSE));
        Hr(MFCreateSourceReaderFromMediaSource(impl_->source.Get(), a.Get(), &impl_->reader));
        ComPtr<IMFMediaType> type;
        Hr(MFCreateMediaType(&type));
        Hr(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        Hr(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32));
        Hr(impl_->reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                              nullptr, type.Get()));
        Hr(impl_->reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                              &type));
        Hr(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &impl_->width, &impl_->height));
        if (!impl_->width || !impl_->height || impl_->width > 8192 || impl_->height > 8192)
            throw std::runtime_error("camera.dimensions");
        UINT32 raw = 0;
        if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &raw)))
            impl_->stride = static_cast<LONG>(raw);
        else
            impl_->stride = static_cast<LONG>(impl_->width * 4);
    }
    catch (const std::exception &mfError)
    {
        const std::string primary = mfError.what();
        impl_->reader.Reset();
        if (impl_->source)
            impl_->source->Shutdown();
        impl_->source.Reset();
        try
        {
            impl_->DirectShow(id);
        }
        catch (const std::exception &dsError)
        {
            throw std::runtime_error("camera.failure:mf=" + primary + ";dshow=" + dsError.what());
        }
    }
}
cv::Mat Camera::Frame()
{
    if (impl_->grabber)
    {
        long bytes = 0;
        if (FAILED(impl_->grabber->GetCurrentBuffer(&bytes, nullptr)) || bytes <= 0)
            return {};
        std::vector<BYTE> b(bytes);
        Hr(impl_->grabber->GetCurrentBuffer(&bytes, reinterpret_cast<long *>(b.data())));
        size_t stride = (static_cast<size_t>(impl_->dsWidth) * 3 + 3) & ~size_t(3);
        if (b.size() < stride * impl_->dsHeight)
            throw std::runtime_error("camera.buffer");
        cv::Mat frame(impl_->dsHeight, impl_->dsWidth, CV_8UC3, b.data(), stride), out;
        if (impl_->dsBottomUp)
            cv::flip(frame, out, 0);
        else
            out = frame.clone();
        return out;
    }
    if (!impl_->reader)
        throw std::runtime_error("camera.closed");
    DWORD flags = 0;
    ComPtr<IMFSample> sample;
    Hr(impl_->reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags,
                                 nullptr, &sample));
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
        throw std::runtime_error("camera.disconnected");
    if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
        throw std::runtime_error("camera.formatChanged");
    if (!sample)
        return {};
    ComPtr<IMFMediaBuffer> buffer;
    Hr(sample->ConvertToContiguousBuffer(&buffer));
    BYTE *data = nullptr;
    DWORD length = 0;
    Hr(buffer->Lock(&data, nullptr, &length));
    const auto row = static_cast<size_t>(abs(impl_->stride));
    if (row < impl_->width * 4 || length < row * impl_->height)
    {
        buffer->Unlock();
        throw std::runtime_error("camera.buffer");
    }
    cv::Mat bgra(impl_->height, impl_->width, CV_8UC4, data, row), copy = bgra.clone();
    buffer->Unlock();
    if (impl_->stride < 0)
        cv::flip(copy, copy, 0);
    cv::Mat out;
    cv::cvtColor(copy, out, cv::COLOR_BGRA2BGR);
    return out;
}
} // namespace fl
