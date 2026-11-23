#include "fl/camera.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <dshow.h>
#include <wrl/client.h>
#include <opencv2/imgproc.hpp>
#include <source_location>
#include <cstdio>
#include <mutex>
#include <atomic>
#include <chrono>
using Microsoft::WRL::ComPtr;
namespace fl
{
namespace
{
// Scoped so a Media Foundation stage that throws still reports its elapsed time
// if DirectShow can open the same device.
class OpenTimer
{
    using Clock = std::chrono::steady_clock;
    std::optional<double> *result_;
    Clock::time_point start_;

  public:
    explicit OpenTimer(std::optional<double> *result) noexcept
        : result_(result), start_(result ? Clock::now() : Clock::time_point{}) {}
    ~OpenTimer() { Finish(); }
    void Finish() noexcept
    {
        if (result_)
        {
            *result_ = std::chrono::duration<double, std::milli>(Clock::now() - start_).count();
            result_ = nullptr;
        }
    }
};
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
struct __declspec(uuid("0579154A-2B53-4994-B0D0-E773148EFF85")) BufferCallback : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample *) = 0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double, BYTE *, long) = 0;
};
class LatestSample final : public BufferCallback
{
    std::atomic<ULONG> refs_{1};

  public:
    std::mutex mutex;
    std::vector<BYTE> bytes;
    uint64_t id = 0, captured = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(BufferCallback))
            return E_NOINTERFACE;
        *out = static_cast<BufferCallback *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        auto n = --refs_;
        if (!n)
            delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample *) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE BufferCB(double, BYTE *data, long size) override
    {
        if (!data || size <= 0 || size > 8192ll * 8192 * 4)
            return E_INVALIDARG;
        try
        {
            std::lock_guard lock(mutex);
            bytes.assign(data, data + size);
            captured = GetTickCount64();
            ++id;
            return S_OK;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }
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
    bool dsBottomUp = true, previewProfile = false;
    ComPtr<LatestSample> callback;
    uint64_t delivered = 0, captured = 0;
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
        if (previewProfile)
        {
            callback.Attach(new LatestSample);
            Hr(grabber->SetCallback(callback.Get(), 1));
            Hr(grabber->SetBufferSamples(FALSE));
        }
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
uint64_t Camera::CapturedAt() const
{
    return impl_->captured;
}
void Camera::Open(const std::string &id, bool previewProfile, CameraOpenTiming *timing)
{
    if (timing)
        *timing = {};
    impl_->previewProfile = previewProfile;
    try
    {
        OpenTimer attempt(timing ? &timing->mfAttempt : nullptr);
        OpenTimer enumerate(timing ? &timing->mfEnumerate : nullptr);
        ActivationList list;
        enumerate.Finish();
        OpenTimer select(timing ? &timing->mfSelect : nullptr);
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
        select.Finish();
        {
            OpenTimer activate(timing ? &timing->mfActivate : nullptr);
            Hr(selected->ActivateObject(IID_PPV_ARGS(&impl_->source)));
        }
        {
            OpenTimer reader(timing ? &timing->mfReader : nullptr);
            ComPtr<IMFAttributes> a;
            Hr(MFCreateAttributes(&a, 2));
            Hr(a->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE));
            Hr(a->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, FALSE));
            Hr(MFCreateSourceReaderFromMediaSource(impl_->source.Get(), a.Get(), &impl_->reader));
        }
        OpenTimer format(timing ? &timing->mfFormat : nullptr);
        // Prefer a supported 720p/30 mode for preview; retain the original mode as fallback.
        ComPtr<IMFMediaType> original, best;
        impl_->reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                           &original);
        double bestScore = 1e30;
        if (previewProfile)
            for (DWORD index = 0; index < 256; ++index)
            {
                ComPtr<IMFMediaType> candidate;
                if (FAILED(impl_->reader->GetNativeMediaType(
                        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), index, &candidate)))
                    break;
                UINT32 width = 0, height = 0, numerator = 0, denominator = 0;
                if (FAILED(MFGetAttributeSize(candidate.Get(), MF_MT_FRAME_SIZE, &width, &height)) ||
                    width < 320 || height < 240 || width > 1920 || height > 1080)
                    continue;
                MFGetAttributeRatio(candidate.Get(), MF_MT_FRAME_RATE, &numerator, &denominator);
                double fps = denominator ? double(numerator) / denominator : 0;
                double score = std::abs(std::log2(double(width) * height / (1280.0 * 720))) +
                               std::abs(fps - 30) * .03 + (fps < 15 ? 5 : 0);
                if (score < bestScore)
                {
                    bestScore = score;
                    best = candidate;
                }
            }
        bool changed =
            best && SUCCEEDED(impl_->reader->SetCurrentMediaType(
                        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, best.Get()));
        ComPtr<IMFMediaType> type;
        Hr(MFCreateMediaType(&type));
        Hr(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        Hr(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32));
        auto configured = impl_->reader->SetCurrentMediaType(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get());
        if (FAILED(configured) && changed && original)
        {
            impl_->reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                               nullptr, original.Get());
            configured = impl_->reader->SetCurrentMediaType(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get());
        }
        Hr(configured);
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
        {
            OpenTimer cleanup(timing ? &timing->mfCleanup : nullptr);
            impl_->reader.Reset();
            if (impl_->source)
                impl_->source->Shutdown();
            impl_->source.Reset();
        }
        try
        {
            OpenTimer fallback(timing ? &timing->directShow : nullptr);
            impl_->DirectShow(id);
            if (timing)
                timing->backend = CameraOpenTiming::DirectShow;
        }
        catch (const std::exception &dsError)
        {
            throw std::runtime_error("camera.failure:mf=" + primary + ";dshow=" + dsError.what());
        }
    }
}
cv::Mat Camera::Frame()
{
    if (impl_->callback)
    {
        std::vector<BYTE> bytes;
        {
            std::lock_guard lock(impl_->callback->mutex);
            if (impl_->callback->id == impl_->delivered)
                return {};
            bytes = impl_->callback->bytes;
            impl_->delivered = impl_->callback->id;
            impl_->captured = impl_->callback->captured;
        }
        size_t stride = (size_t(impl_->dsWidth) * 3 + 3) & ~size_t(3);
        if (bytes.size() < stride * impl_->dsHeight)
            throw std::runtime_error("camera.buffer");
        cv::Mat input(impl_->dsHeight, impl_->dsWidth, CV_8UC3, bytes.data(), stride), out;
        if (impl_->dsBottomUp)
            cv::flip(input, out, 0);
        else
            out = input.clone();
        return out;
    }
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
        impl_->captured = GetTickCount64();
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
    impl_->captured = GetTickCount64();
    return out;
}
} // namespace fl
