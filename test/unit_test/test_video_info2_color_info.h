#ifndef __TEST_VIDEO_INFO2_COLOR_INFO_H__
#define __TEST_VIDEO_INFO2_COLOR_INFO_H__

#include <gtest/gtest.h>
#include <algorithm>
#include <baseclasses/streams.h>
#include <dvdmedia.h>
#include "moreuuids.h"
#include "SubtitleInputPin.h"
#include "../../src/subpic/MemSubPic.h"
#include "../../src/filters/transform/BaseVideoFilter/BaseVideoFilter.h"

namespace {

class TestVideoSourcePin : public CBaseOutputPin
{
public:
    TestVideoSourcePin(CBaseFilter *filter, CCritSec *lock, HRESULT *result,
                       const CMediaType& media_type)
        : CBaseOutputPin(NAME("TestVideoSourcePin"), filter, lock, result, L"Output")
        , m_media_type(media_type)
    {
    }

    HRESULT CheckMediaType(const CMediaType *media_type)
    {
        // The source accepts the negotiated output formats so tests can
        // exercise metadata handling across subtype changes.
        return media_type && media_type->majortype == MEDIATYPE_Video
            ? S_OK : S_FALSE;
    }

    HRESULT GetMediaType(int position, CMediaType *media_type)
    {
        if(position < 0) return E_INVALIDARG;
        if(position > 3) return VFW_S_NO_MORE_ITEMS;
        *media_type = m_media_type;
        if(position != 1) {
            // Output priorities are restricted to formats advertised by the source.
            // Offer YUY2 before P010, then RGB32 and a second YUY2 entry.
            const bool rgb = position == 2;
            media_type->subtype = rgb ? MEDIASUBTYPE_RGB32 : MEDIASUBTYPE_YUY2;
            VIDEOINFOHEADER2 *video_info = (VIDEOINFOHEADER2 *)media_type->Format();
            video_info->bmiHeader.biPlanes = 1;
            video_info->bmiHeader.biBitCount = rgb ? 32 : 16;
            video_info->bmiHeader.biCompression = rgb ? BI_RGB : 0x32595559;
            video_info->bmiHeader.biSizeImage =
                video_info->bmiHeader.biWidth * video_info->bmiHeader.biHeight *
                video_info->bmiHeader.biBitCount / 8;
            media_type->SetSampleSize(video_info->bmiHeader.biSizeImage);
        }
        return S_OK;
    }

    HRESULT DecideBufferSize(IMemAllocator *, ALLOCATOR_PROPERTIES *)
    {
        return E_NOTIMPL;
    }

private:
    CMediaType m_media_type;
};

class TestVideoSinkPin : public CBaseInputPin
{
public:
    TestVideoSinkPin(CBaseFilter *filter, CCritSec *lock, HRESULT *result,
                     const CMediaType& preferred)
        : CBaseInputPin(NAME("TestVideoSinkPin"), filter, lock, result, L"Input")
        , m_preferred(preferred)
    {
    }

    HRESULT CheckMediaType(const CMediaType *mt)
    {
        if (mt->subtype == m_preferred.subtype) return S_OK;
        return accept_other_types ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
    }

    HRESULT GetMediaType(int position, CMediaType *mt)
    {
        if (position != 0) return VFW_S_NO_MORE_ITEMS;
        *mt = m_preferred;
        return S_OK;
    }

    STDMETHODIMP ReceiveConnection(IPin* peer, const AM_MEDIA_TYPE* type) override
    {
        if(!IsConnected()) return CBaseInputPin::ReceiveConnection(peer, type);
        CMediaType changed(*type);
        if(CheckMediaType(&changed) != S_OK) return VFW_E_TYPE_NOT_ACCEPTED;
        ++resize_count;
        allocator->SetMediaType(changed);
        return SetMediaType(&changed);
    }

    STDMETHODIMP GetAllocator(IMemAllocator** result) override
    {
        if(!allocator)
        {
            HRESULT hr = S_OK;
            allocator = new CBaseVideoInputAllocator(&hr);
            if(FAILED(hr)) return hr;
        }
        *result = allocator;
        (*result)->AddRef();
        return S_OK;
    }

    int resize_count = 0;
    CComPtr<CBaseVideoInputAllocator> allocator;
    bool accept_other_types = true;

private:
    CMediaType m_preferred;
};

template<class Pin>
class TestVideoPeer : public CBaseFilter
{
public:
    TestVideoPeer(const CMediaType& media_type, HRESULT *result)
        : CBaseFilter(NAME("TestVideoPeer"), NULL, &m_lock, CLSID_NULL)
        , m_pin(this, &m_lock, result, media_type)
    {
    }

    int GetPinCount() { return 1; }
    Pin *GetPin(int position) { return position == 0 ? &m_pin : NULL; }

private:
    CCritSec m_lock;
    Pin m_pin;
};

using TestVideoSourceFilter = TestVideoPeer<TestVideoSourcePin>;
using TestVideoSinkFilter = TestVideoPeer<TestVideoSinkPin>;

class TestBaseVideoFilter : public CBaseVideoFilter
{
public:
    explicit TestBaseVideoFilter(HRESULT *result)
        : CBaseVideoFilter(NAME("TestBaseVideoFilter"), NULL, result, CLSID_NULL)
    {
    }

    using CBaseVideoFilter::GetDeliveryBuffer;
    using CBaseVideoFilter::CopyBuffer;
    using CBaseVideoFilter::PrepareVideoFrame;

    SIZE outputSize = {};

    void UseReverseOrder() { m_followUpstreamOrder = false; }

protected:
    void GetOutputSize(int& w, int& h, int&, int&) override
    {
        if(outputSize.cx && outputSize.cy) {
            w = outputSize.cx;
            h = outputSize.cy;
        }
    }

    void GetOutputColorspaces(ColorSpaceId* order, UINT* count) override
    {
        CBaseVideoFilter::GetOutputColorspaces(order, count);
        if(!m_followUpstreamOrder) std::reverse(order, order + *count);
    }

    HRESULT Transform(IMediaSample *) { return E_NOTIMPL; }
};

CMediaType MakeP010VideoType(DWORD control_flags)
{
    static const GUID p010 = {
        0x30313050, 0x0000, 0x0010,
        {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}
    };

    CMediaType media_type;
    media_type.SetType(&MEDIATYPE_Video);
    media_type.SetSubtype(&p010);
    media_type.SetFormatType(&FORMAT_VideoInfo2);
    media_type.SetTemporalCompression(FALSE);

    VIDEOINFOHEADER2 *video_info =
        (VIDEOINFOHEADER2 *)media_type.AllocFormatBuffer(sizeof(VIDEOINFOHEADER2));
    ZeroMemory(video_info, sizeof(*video_info));
    video_info->AvgTimePerFrame = 416667;
    video_info->dwPictAspectRatioX = 16;
    video_info->dwPictAspectRatioY = 9;
    video_info->dwControlFlags = control_flags;
    video_info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    video_info->bmiHeader.biWidth = 1280;
    video_info->bmiHeader.biHeight = 720;
    video_info->bmiHeader.biPlanes = 2;
    video_info->bmiHeader.biBitCount = 24;
    video_info->bmiHeader.biCompression = 0x30313050;
    video_info->bmiHeader.biSizeImage = 1280 * 720 * 3;
    media_type.SetSampleSize(video_info->bmiHeader.biSizeImage);
    return media_type;
}

class BaseVideoFilterTest : public testing::Test
{
protected:
    void SetUp() override
    {
        com_result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        ASSERT_TRUE(SUCCEEDED(com_result));
        HRESULT result = S_OK;
        filter = new TestBaseVideoFilter(&result);
        ASSERT_TRUE(filter != NULL);
        ASSERT_EQ(S_OK, result);
        input = filter->GetPin(0);
        output = filter->GetPin(1);
        ASSERT_TRUE(input != NULL);
        ASSERT_TRUE(output != NULL);
    }

    void ConnectInput(const CMediaType& type)
    {
        HRESULT result = S_OK;
        source = new TestVideoSourceFilter(type, &result);
        ASSERT_TRUE(source != NULL);
        ASSERT_EQ(S_OK, result);
        ASSERT_EQ(S_OK, input->ReceiveConnection(source->GetPin(0), &type));
    }

    void TearDown() override
    {
        if(input && input->IsConnected()) EXPECT_EQ(S_OK, input->Disconnect());
        filter.Release();
        source.Release();
        if(SUCCEEDED(com_result)) CoUninitialize();
    }

    HRESULT com_result = E_FAIL;
    CComPtr<TestBaseVideoFilter> filter;
    CComPtr<TestVideoSourceFilter> source;
    CBasePin* input = nullptr;
    CBasePin* output = nullptr;
};

class VideoConnectionTest : public BaseVideoFilterTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(BaseVideoFilterTest::SetUp());
        ASSERT_NO_FATAL_FAILURE(ConnectInput(MakeP010VideoType(0)));
        CMediaType yuy2;
        ASSERT_EQ(S_OK, source->GetPin(0)->GetMediaType(0, &yuy2));
        HRESULT result = S_OK;
        sink = new TestVideoSinkFilter(yuy2, &result);
        ASSERT_EQ(S_OK, result);
    }

    void TearDown() override
    {
        if(output && output->IsConnected()) {
            output->Inactive();
            output->Disconnect();
            sink->GetPin(0)->Disconnect();
        }
        sink.Release();
        BaseVideoFilterTest::TearDown();
    }

    CComPtr<TestVideoSinkFilter> sink;
};

class TestSubtitlePin : public CSubtitleInputPin
{
public:
    TestSubtitlePin(CBaseFilter *filter, CCritSec *lock, HRESULT *result, const CMediaType&)
        : CSubtitleInputPin(filter, lock, lock, result) {}

    void AddSubStream(ISubStream*) override {}
    void RemoveSubStream(ISubStream*) override {}
    void InvalidateSubtitle(REFERENCE_TIME, ISubStream*) override {}
};

class SubtitleInputPinTest : public testing::Test
{
protected:
    void SetUp() override
    {
        com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ASSERT_TRUE(SUCCEEDED(com_result));
        HRESULT hr = S_OK;
        source = new TestVideoSourceFilter(MakeP010VideoType(0), &hr);
        ASSERT_EQ(S_OK, hr);
        sink = new TestVideoPeer<TestSubtitlePin>(mt, &hr);
        ASSERT_EQ(S_OK, hr);
        pin = sink->GetPin(0);
        mt.majortype = MEDIATYPE_Subtitle;
        mt.formattype = FORMAT_SubtitleInfo;
    }

    void TearDown() override
    {
        if (pin && pin->IsConnected()) EXPECT_EQ(S_OK, pin->Disconnect());
        sink.Release();
        source.Release();
        if (SUCCEEDED(com_result)) CoUninitialize();
    }

    SUBTITLEINFO* SetHeader(const char* text)
    {
        const DWORD size = static_cast<DWORD>(strlen(text));
        auto info = reinterpret_cast<SUBTITLEINFO*>(mt.AllocFormatBuffer(sizeof(SUBTITLEINFO) + size));
        *info = {};
        info->dwOffset = sizeof(SUBTITLEINFO);
        memcpy(mt.pbFormat + info->dwOffset, text, size);
        return info;
    }

    HRESULT com_result = E_FAIL;
    CMediaType mt;
    CComPtr<TestVideoSourceFilter> source;
    CComPtr<TestVideoPeer<TestSubtitlePin>> sink;
    TestSubtitlePin* pin = nullptr;
};

TEST_F(SubtitleInputPinTest, ReadsUtf8AssHeadersWithFullPartialAndMissingBom)
{
    mt.subtype = MEDIASUBTYPE_ASS;
    // A malformed byte in a comment must not switch an embedded UTF-8 track to ANSI.
    for (const char* prefix : {"\xef\xbb\xbf", "", "\xef\xbc\x81\n;\x80\n"}) {
        const std::string header = std::string(prefix) + "[Script Info]\nPlayResX: 640\nPlayResY: 360\n";
        SetHeader(header.c_str());
        ASSERT_EQ(S_OK, pin->ReceiveConnection(source->GetPin(0), &mt));
        auto subtitle = static_cast<CRenderedTextSubtitle*>(pin->GetSubStream());
        ASSERT_NE(nullptr, subtitle);
        EXPECT_EQ(CTextFile::UTF8, subtitle->m_encoding);
        EXPECT_EQ(640, subtitle->m_dstScreenSize.cx);
        ASSERT_EQ(S_OK, pin->Disconnect());
    }
}

TEST_F(BaseVideoFilterTest, PreservesVideoInfo2ControlFlagsForP010Output)
{
    static const DWORD control_flags = 0xABCDEF00 | AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT;
    const CMediaType input_type = MakeP010VideoType(control_flags);

    ASSERT_NO_FATAL_FAILURE(ConnectInput(input_type));

    CMediaType output_type;
    ASSERT_EQ(S_OK, filter->GetMediaType(0, &output_type));
    ASSERT_EQ(FORMAT_VideoInfo2, output_type.formattype);
    ASSERT_GE(output_type.FormatLength(), sizeof(VIDEOINFOHEADER2));
    EXPECT_EQ(control_flags, ((VIDEOINFOHEADER2 *)output_type.Format())->dwControlFlags);
}

TEST_F(BaseVideoFilterTest, IgnoresIncompleteVideoInfo2ColorFlags)
{
    const DWORD color_info = 0xABCDEF00 | AMCONTROL_COLORINFO_PRESENT;
    const CMediaType input_type = MakeP010VideoType(color_info);

    ASSERT_NO_FATAL_FAILURE(ConnectInput(input_type));

    CMediaType output_type;
    ASSERT_EQ(S_OK, filter->GetMediaType(0, &output_type));
    EXPECT_EQ(0u, ((VIDEOINFOHEADER2 *)output_type.Format())->dwControlFlags);
}

TEST_F(BaseVideoFilterTest, PrefersConnectedP010AndKeepsFirstUpstreamOrderForFallbacks)
{
    const DWORD control_flags = 0xABCDEF00 | AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT;
    const CMediaType input_type = MakeP010VideoType(control_flags);

    ASSERT_NO_FATAL_FAILURE(ConnectInput(input_type));

    CMediaType output_type;
    ASSERT_EQ(S_OK, filter->GetMediaType(0, &output_type));
    EXPECT_EQ(input_type.subtype, output_type.subtype);
    EXPECT_EQ(control_flags, ((VIDEOINFOHEADER2 *)output_type.Format())->dwControlFlags);
    ASSERT_EQ(S_OK, filter->GetMediaType(1, &output_type));
    EXPECT_EQ(MEDIASUBTYPE_YUY2, output_type.subtype);
}

TEST_F(BaseVideoFilterTest, ManualOrderOverridesUpstreamAndKeepsBothRgbLayouts)
{
    filter->UseReverseOrder();
    const CMediaType p010 = MakeP010VideoType(0);
    ASSERT_NO_FATAL_FAILURE(ConnectInput(p010));

    // Reverse table order puts both RGB32 layouts ahead of YUY2 and P010.
    CMediaType mt;
    for(int position : {0, 1}) {
        ASSERT_EQ(S_OK, filter->GetMediaType(position, &mt));
        EXPECT_EQ(MEDIASUBTYPE_RGB32, mt.subtype);
        EXPECT_EQ(position == 0 ? BI_BITFIELDS : BI_RGB,
            reinterpret_cast<VIDEOINFOHEADER2*>(mt.Format())->bmiHeader.biCompression);
    }
    ASSERT_EQ(S_OK, filter->GetMediaType(2, &mt));
    EXPECT_EQ(MEDIASUBTYPE_YUY2, mt.subtype);
    ASSERT_EQ(S_OK, filter->GetMediaType(3, &mt));
    EXPECT_EQ(p010.subtype, mt.subtype);
    EXPECT_EQ(VFW_S_NO_MORE_ITEMS, filter->GetMediaType(4, &mt));
}

TEST_F(BaseVideoFilterTest, CentersNv12AndCropsLumaAndChromaIndependently)
{
    CMediaType mt = MakeP010VideoType(0);
    mt.subtype = MEDIASUBTYPE_NV12;
    auto& bmi = reinterpret_cast<VIDEOINFOHEADER2*>(mt.Format())->bmiHeader;
    bmi.biWidth = 16;
    bmi.biHeight = 8;
    bmi.biBitCount = 12;
    bmi.biCompression = mt.subtype.Data1;
    bmi.biSizeImage = 16 * 12;
    mt.SetSampleSize(bmi.biSizeImage);
    filter->outputSize = {24, 4};
    ASSERT_NO_FATAL_FAILURE(ConnectInput(mt));

    HRESULT hr = S_OK;
    CBaseVideoInputAllocator allocator(&hr);
    ASSERT_EQ(S_OK, hr);
    BYTE rows[12][16];
    for(int y = 0; y < 12; ++y) memset(rows[y], y, 16);
    CMediaSample sample(NAME("NV12"), &allocator, &hr, rows[0], sizeof(rows));
    ASSERT_EQ(S_OK, hr);
    BYTE buffer[4 + 24 * 6 + 4];
    memset(buffer, 0xee, sizeof(buffer));
    BYTE* bits = nullptr;
    ASSERT_EQ(S_OK, filter->PrepareVideoFrame(&sample, bmi, buffer + 4, bits));
    ASSERT_EQ(buffer + 4, bits);

    // Crop two luma rows and one UV row from each end. Pad four pixels on either side.
    const int sourceRows[] = {2, 3, 4, 5, 9, 10};
    for(int y = 0; y < 6; ++y) {
        const BYTE black = y < 4 ? 0x10 : 0x80;
        for(int x = 0; x < 24; ++x)
            EXPECT_EQ(x < 4 || x >= 20 ? black : sourceRows[y], bits[y * 24 + x]);
    }
    for(int i = 0; i < 4; ++i) {
        EXPECT_EQ(0xee, buffer[i]);
        EXPECT_EQ(0xee, buffer[4 + 24 * 6 + i]);
    }
}

TEST_F(BaseVideoFilterTest, PadsTheEntireNv12FrameWithAsymmetricBorders)
{
    CMediaType mt = MakeP010VideoType(0);
    mt.subtype = MEDIASUBTYPE_NV12;
    auto& bmi = reinterpret_cast<VIDEOINFOHEADER2*>(mt.Format())->bmiHeader;
    bmi.biWidth = 16;
    bmi.biHeight = 4;
    bmi.biBitCount = 12;
    bmi.biCompression = mt.subtype.Data1;
    bmi.biSizeImage = 16 * 6;
    mt.SetSampleSize(bmi.biSizeImage);
    filter->outputSize = {22, 8};
    ASSERT_NO_FATAL_FAILURE(ConnectInput(mt));

    HRESULT hr = S_OK;
    CBaseVideoInputAllocator allocator(&hr);
    BYTE source[16 * 6];
    memset(source, 0x55, sizeof(source));
    CMediaSample sample(NAME("NV12"), &allocator, &hr, source, sizeof(source));
    ASSERT_EQ(S_OK, hr);
    BYTE scratch[22 * 12];
    memset(scratch, 0xcc, sizeof(scratch));
    BYTE* bits = nullptr;
    ASSERT_EQ(S_OK, filter->PrepareVideoFrame(&sample, bmi, scratch, bits));
    ASSERT_EQ(scratch, bits);
    for (int y = 0; y < 12; ++y) {
        const bool sourceRow = (y >= 2 && y < 6) || y == 9 || y == 10;
        for (int x = 0; x < 22; ++x) {
            const BYTE expected = sourceRow && x >= 2 && x < 18 ? 0x55 : y < 8 ? 0x10 : 0x80;
            EXPECT_EQ(expected, bits[y * 22 + x]) << x << ',' << y;
        }
    }
}

TEST_F(VideoConnectionTest, RejectsTruncatedP010BeforeBorrowingSample)
{
    const CMediaType mt = MakeP010VideoType(0);
    const auto& bmi = reinterpret_cast<const VIDEOINFOHEADER2*>(mt.Format())->bmiHeader;
    HRESULT hr = S_OK;
    CBaseVideoInputAllocator allocator(&hr);
    ASSERT_EQ(S_OK, hr);
    BYTE byte = 0;
    CMediaSample sample(NAME("short P010"), &allocator, &hr, &byte, 1);
    ASSERT_EQ(S_OK, hr);
    BYTE* bits = nullptr;
    EXPECT_EQ(VFW_E_BUFFER_UNDERFLOW, filter->PrepareVideoFrame(&sample, bmi, nullptr, bits));
    EXPECT_TRUE(bits == nullptr);
}

TEST_F(VideoConnectionTest, TriesHighDepthBeforeRendererPreferenceAndAllowsFallback)
{
    const CMediaType input_type = MakeP010VideoType(0);
    for (bool allow_p010 : {true, false}) {
        sink->GetPin(0)->accept_other_types = allow_p010;
        ASSERT_EQ(S_OK, output->Connect(sink->GetPin(0), NULL));
        CMediaType negotiated;
        ASSERT_EQ(S_OK, output->ConnectionMediaType(&negotiated));
        EXPECT_EQ(allow_p010 ? input_type.subtype : MEDIASUBTYPE_YUY2, negotiated.subtype);
        EXPECT_EQ(S_OK, output->Disconnect());
        EXPECT_EQ(S_OK, sink->GetPin(0)->Disconnect());
    }
}

TEST_F(VideoConnectionTest, DeliversColorChangesOnceWithoutResizing)
{
    const CMediaType input_type = MakeP010VideoType(0);
    ASSERT_EQ(S_OK, output->Connect(sink->GetPin(0), &input_type));
    ASSERT_EQ(S_OK, output->Active());

    const DWORD flags[] = {0x79021000 | AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT, 0};
    for (DWORD value : flags) {
        const CMediaType changed = MakeP010VideoType(value);
        ASSERT_EQ(S_OK, input->SetMediaType(&changed));
        for (int frame = 0; frame < 2; ++frame) {
            CComPtr<IMediaSample> sample;
            ASSERT_EQ(S_OK, filter->GetDeliveryBuffer(1280, 720, &sample));
            AM_MEDIA_TYPE *mt = NULL;
            EXPECT_EQ(frame == 0 ? S_OK : S_FALSE, sample->GetMediaType(&mt));
            if (mt) {
                EXPECT_EQ(value, reinterpret_cast<VIDEOINFOHEADER2*>(mt->pbFormat)->dwControlFlags);
                DeleteMediaType(mt);
            }
            CMediaType current;
            ASSERT_EQ(S_OK, output->ConnectionMediaType(&current));
            EXPECT_EQ(value, reinterpret_cast<VIDEOINFOHEADER2*>(current.Format())->dwControlFlags);
        }
    }
}

TEST_F(VideoConnectionTest, SendsNewColorFlagsInResizeConnection)
{
    const CMediaType initial = MakeP010VideoType(0);
    ASSERT_EQ(S_OK, output->Connect(sink->GetPin(0), &initial));
    ASSERT_EQ(S_OK, output->Active());
    CMediaType hdr = MakeP010VideoType(0x7a421581);
    auto& bmi = reinterpret_cast<VIDEOINFOHEADER2*>(hdr.Format())->bmiHeader;
    bmi.biWidth = 640;
    bmi.biHeight = 360;
    bmi.biSizeImage = 640 * 360 * 3;
    hdr.SetSampleSize(bmi.biSizeImage);
    ASSERT_EQ(S_OK, input->SetMediaType(&hdr));
    CComPtr<IMediaSample> sample;
    ASSERT_EQ(S_OK, filter->GetDeliveryBuffer(640, 360, &sample));
    EXPECT_EQ(1, sink->GetPin(0)->resize_count);
    CMediaType accepted;
    ASSERT_EQ(S_OK, sink->GetPin(0)->ConnectionMediaType(&accepted));
    const auto* video = reinterpret_cast<VIDEOINFOHEADER2*>(accepted.Format());
    EXPECT_EQ(640, video->bmiHeader.biWidth);
    EXPECT_EQ(0x7a421581u, video->dwControlFlags);
    AM_MEDIA_TYPE* change = NULL;
    EXPECT_EQ(S_FALSE, sample->GetMediaType(&change));
    if(change) DeleteMediaType(change);
}

TEST_F(VideoConnectionTest, PreservesAllocatorStrideWhenColorChanges)
{
    CMediaType initial = MakeP010VideoType(0);
    ASSERT_EQ(S_OK, output->Connect(sink->GetPin(0), &initial));
    ASSERT_EQ(S_OK, output->Active());
    CMediaType hdr = MakeP010VideoType(0x7a421581);
    ASSERT_EQ(S_OK, input->SetMediaType(&hdr));
    auto* video = reinterpret_cast<VIDEOINFOHEADER2*>(initial.Format());
    video->bmiHeader.biWidth = 1344;
    video->bmiHeader.biSizeImage = 1344 * 720 * 3;
    initial.SetSampleSize(video->bmiHeader.biSizeImage);
    sink->GetPin(0)->allocator->SetMediaType(initial);
    CComPtr<IMediaSample> sample;
    ASSERT_EQ(S_OK, filter->GetDeliveryBuffer(1280, 720, &sample));
    AM_MEDIA_TYPE* change = NULL;
    ASSERT_EQ(S_OK, sample->GetMediaType(&change));
    const auto* actual = reinterpret_cast<VIDEOINFOHEADER2*>(change->pbFormat);
    EXPECT_EQ(1344, actual->bmiHeader.biWidth);
    EXPECT_EQ(0x7a421581u, actual->dwControlFlags);
    DeleteMediaType(change);
}

TEST_F(VideoConnectionTest, AllowsYuy2FallbackWithLegacyVideoInfoInput)
{
    CMediaType legacy = MakeP010VideoType(0);
    VIDEOINFOHEADER video = {};
    video.bmiHeader = reinterpret_cast<VIDEOINFOHEADER2*>(legacy.Format())->bmiHeader;
    video.AvgTimePerFrame = 416667;
    legacy.SetFormatType(&FORMAT_VideoInfo);
    ASSERT_TRUE(legacy.SetFormat(reinterpret_cast<BYTE*>(&video), sizeof(video)));
    ASSERT_EQ(S_OK, input->SetMediaType(&legacy));
    sink->GetPin(0)->accept_other_types = false;
    ASSERT_EQ(S_OK, output->Connect(sink->GetPin(0), NULL));
    CMediaType negotiated;
    ASSERT_EQ(S_OK, output->ConnectionMediaType(&negotiated));
    EXPECT_EQ(MEDIASUBTYPE_YUY2, negotiated.subtype);
}

TEST_F(VideoConnectionTest, KeepsNegotiatedTypeIfRendererDeclinesColorChange)
{
    const CMediaType initial = MakeP010VideoType(0);
    ASSERT_EQ(S_OK, output->Connect(sink->GetPin(0), &initial));
    ASSERT_EQ(S_OK, output->Active());
    sink->GetPin(0)->accept_other_types = false;
    const CMediaType hdr = MakeP010VideoType(0x7a421581);
    ASSERT_EQ(S_OK, input->SetMediaType(&hdr));
    CComPtr<IMediaSample> sample;
    ASSERT_EQ(S_OK, filter->GetDeliveryBuffer(1280, 720, &sample));
    AM_MEDIA_TYPE *mt = NULL;
    EXPECT_EQ(S_FALSE, sample->GetMediaType(&mt));
    if (mt) DeleteMediaType(mt);
    CMediaType current;
    ASSERT_EQ(S_OK, output->ConnectionMediaType(&current));
    EXPECT_EQ(0u, reinterpret_cast<VIDEOINFOHEADER2*>(current.Format())->dwControlFlags);
}

TEST_F(VideoConnectionTest, RejectsOversizedAllocatorStrideWithoutChangingOutput)
{
    CMediaType mt = MakeP010VideoType(0);
    mt.subtype.Data1 = '012P';
    auto& bmi = reinterpret_cast<VIDEOINFOHEADER2*>(mt.Format())->bmiHeader;
    bmi.biCompression = mt.subtype.Data1;
    bmi.biPlanes = 1;
    bmi.biBitCount = 32;
    bmi.biSizeImage = 1280 * 720 * 4;
    mt.SetSampleSize(bmi.biSizeImage);
    ASSERT_EQ(S_OK, input->SetMediaType(&mt));
    ASSERT_EQ(S_OK, output->Connect(sink->GetPin(0), &mt));
    ASSERT_EQ(S_OK, output->Active());

    bmi.biWidth = 1344;
    bmi.biSizeImage = 1344 * 720 * 4;
    mt.SetSampleSize(bmi.biSizeImage);
    sink->GetPin(0)->allocator->SetMediaType(mt);
    CComPtr<IMediaSample> sample;
    EXPECT_EQ(VFW_E_BUFFER_OVERFLOW, filter->GetDeliveryBuffer(1280, 720, &sample));
    ASSERT_TRUE(sample == NULL);
    CMediaType current;
    ASSERT_EQ(S_OK, output->ConnectionMediaType(&current));
    EXPECT_EQ(1280, reinterpret_cast<VIDEOINFOHEADER2*>(current.Format())->bmiHeader.biWidth);
    EXPECT_EQ(S_OK, filter->GetDeliveryBuffer(1280, 720, &sample));
}

TEST(HighDepthYuvTest, Blends422PairsOnOneRowAndPreservesTransparentPixels)
{
    for(int type : {MSP_P210, MSP_P216})
    {
        WORD pixels[16];
        for(auto& word : pixels) word = 0x8040;
        SubPicDesc dst;
        dst.type = type;
        dst.bits = reinterpret_cast<BYTE*>(pixels);
        dst.w = 4;
        dst.h = -2;
        dst.pitch = 8;
        const BYTE ayuv[] = {64, 192, 100, 0, 0, 0, 0, 255};
        ASSERT_EQ(S_OK, CMemSubPic::AlphaBltHighDepth(dst, CRect(1, 0, 3, 1), ayuv, 8, nullptr));
        // The odd left edge covers one of the two pixels sharing this chroma.
        for(int i = 0; i < 16; ++i)
        {
            WORD expected = 0x8040;
            if(i == 5) expected = 100 << 8;
            if(i == 12) expected = type == MSP_P210 ? 0xa000 : 0xa020;
            if(i == 13) expected = type == MSP_P210 ? 0x6000 : 0x6020;
            EXPECT_EQ(expected, pixels[i]);
        }
    }
}

TEST(HighDepthYuvTest, Blends420InTwoByTwoCellsWithPaddingAndFlip)
{
    const auto convert = ColorConvTable::GetPreMulArgbToAyuv(
        ColorConvTable::BT2020, ColorConvTable::RANGE_PC);
    const BYTE red[] = {0, 0, 255, 0};
    for(int type : {MSP_P010, MSP_P016})
    {
        // Four visible pixels and two padding words per row, four Y rows and two UV rows.
        WORD pixels[36];
        for(auto& word : pixels) word = 0x8040;
        SubPicDesc dst;
        dst.type = type;
        dst.bits = reinterpret_cast<BYTE*>(pixels);
        dst.w = 4;
        dst.h = -4;
        dst.pitch = 12;
        ASSERT_EQ(S_OK, CMemSubPic::AlphaBltHighDepth(dst, CRect(3, 0, 4, 1), red, 4, convert));
        for(int i = 0; i < 36; ++i)
        {
            WORD expected = 0x8040;
            if(i == 21) expected = 67 << 8;
            if(i == 32) expected = (type == MSP_P010) ? 0x7700 : 0x7730;
            if(i == 33) expected = (type == MSP_P010) ? 0xa000 : 0xa030;
            EXPECT_EQ(expected, pixels[i]) << "word " << i;
        }
    }
}

TEST(HighDepthYuvTest, ArgbConversionKeepsEachMatrixAndRangeIndependent)
{
    const auto matrix = ColorConvTable::GetDefaultYUVType();
    const auto range = ColorConvTable::GetDefaultRangeType();
    const auto hdr = ColorConvTable::GetPreMulArgbToAyuv(ColorConvTable::BT2020, ColorConvTable::RANGE_PC);
    const auto sdr = ColorConvTable::GetPreMulArgbToAyuv(ColorConvTable::BT709, ColorConvTable::RANGE_TV);
    const BYTE argb[] = {0, 0, 255, 0, 0, 0, 0, 0};
    WORD pixels[8] = {};
    SubPicDesc dst;
    dst.type = MSP_Y416;
    dst.w = 2;
    dst.h = 1;
    dst.pitch = sizeof(pixels);
    dst.bits = reinterpret_cast<BYTE*>(pixels);
    const CRect rect(0, 0, 2, 1);
    ASSERT_EQ(S_OK, CMemSubPic::AlphaBltHighDepth(dst, rect, argb, 8, sdr));
    EXPECT_EQ(63 << 8, pixels[1]);
    EXPECT_EQ(16 << 8, pixels[5]);
    ASSERT_EQ(S_OK, CMemSubPic::AlphaBltHighDepth(dst, rect, argb, 8, hdr));
    EXPECT_EQ(67 << 8, pixels[1]);
    EXPECT_EQ(0, pixels[5]);
    EXPECT_EQ(matrix, ColorConvTable::GetDefaultYUVType());
    EXPECT_EQ(range, ColorConvTable::GetDefaultRangeType());
}

TEST(HighDepthYuvTest, BitmapSubtitleConversionPreservesInverseAlpha)
{
    BYTE argb[] = {0, 0, 0, 128};
    SubPicDesc src;
    src.type = MSP_RGBA;
    src.w = src.h = 1;
    src.bpp = 32;
    src.pitch = sizeof(argb);
    src.bits = new BYTE[sizeof(argb)];
    memcpy(src.bits, argb, sizeof(argb));
    CMemSubPic bitmap(src, MSP_AYUV);
    const CRect rect(0, 0, 1, 1);
    CAtlList<CRect> dirty;
    dirty.AddTail(rect);
    ASSERT_EQ(S_OK, bitmap.UnlockEx(&dirty));
    EXPECT_EQ(128, src.bits[3]);

    WORD pixel[] = {0x8000, 0xeb00, 0x8000, 0xcafe};
    SubPicDesc dst;
    dst.type = MSP_Y416;
    dst.w = dst.h = 1;
    dst.pitch = sizeof(pixel);
    dst.bits = reinterpret_cast<BYTE*>(pixel);
    ASSERT_EQ(S_OK, bitmap.AlphaBlt(&rect, &rect, &dst));
    EXPECT_EQ(0x7d80, pixel[1]);
    EXPECT_EQ(0xcafe, pixel[3]);
}

TEST(HighDepthYuvTest, PreservesPackedAlphaAndBlendsAtNativePrecision)
{
    const BYTE ayuv[] = {8, 16, 32, 128, 0, 0, 0, 255};
    SubPicDesc dst;
    dst.w = 2;
    dst.h = 1;
    dst.type = MSP_Y410;
    DWORD packed[] = {0x80000000u | (102u << 20) | (202u << 10) | 302u, 0x12345678u};
    dst.bits = reinterpret_cast<BYTE*>(packed);
    dst.pitch = sizeof(packed);
    ASSERT_EQ(S_OK, CMemSubPic::AlphaBltHighDepth(dst, CRect(0, 0, 2, 1), ayuv, 8, nullptr));
    EXPECT_EQ(0x80000000u | (83u << 20) | (229u << 10) | 215u, packed[0]);
    EXPECT_EQ(0x12345678u, packed[1]);

    dst.type = MSP_Y416;
    WORD words[] = {302, 202, 102, 456, 1, 2, 3, 4};
    dst.bits = reinterpret_cast<BYTE*>(words);
    dst.pitch = sizeof(words);
    ASSERT_EQ(S_OK, CMemSubPic::AlphaBltHighDepth(dst, CRect(0, 0, 2, 1), ayuv, 8, nullptr));
    const WORD expected[] = {4247, 8293, 2099, 456, 1, 2, 3, 4};
    EXPECT_EQ(0, memcmp(words, expected, sizeof(words)));
}

TEST(HighDepthYuvTest, PreservesHighDepthYuvLayoutAndFlipsEachPlane)
{
    for(DWORD code : {DWORD('012P'), DWORD('612P'), DWORD('014Y'), DWORD('614Y')})
    {
        SCOPED_TRACE(code);
        const bool planar = code == '012P' || code == '612P';
        const int bytes = code == '614Y' ? 8 : 4;
        CMediaType mt = MakeP010VideoType(0x7a421581);
        mt.subtype.Data1 = code;
        auto& bmi = reinterpret_cast<VIDEOINFOHEADER2*>(mt.Format())->bmiHeader;
        bmi.biCompression = code;
        bmi.biPlanes = 1;
        bmi.biWidth = 4;
        bmi.biHeight = 2;
        bmi.biBitCount = bytes * 8;
        bmi.biSizeImage = 8 * bytes;
        mt.SetSampleSize(bmi.biSizeImage);

        HRESULT result = S_OK;
        CComPtr<TestBaseVideoFilter> filter = new TestBaseVideoFilter(&result);
        CComPtr<TestVideoSourceFilter> source = new TestVideoSourceFilter(mt, &result);
        ASSERT_EQ(S_OK, result);
        ASSERT_EQ(S_OK, filter->GetPin(0)->ReceiveConnection(source->GetPin(0), &mt));
        CMediaType output;
        ASSERT_EQ(S_OK, filter->GetMediaType(0, &output));
        EXPECT_EQ(mt.subtype, output.subtype);
        auto* video = reinterpret_cast<VIDEOINFOHEADER2*>(output.Format());
        EXPECT_EQ(bmi.biSizeImage, video->bmiHeader.biSizeImage);
        EXPECT_EQ(0x7a421581u, video->dwControlFlags);
        video->bmiHeader.biWidth = 6;
        video->bmiHeader.biSizeImage = 12 * bytes;
        ASSERT_EQ(S_OK, filter->GetPin(1)->SetMediaType(&output));
        BYTE src[64], dst[96];
        for(int i = 0; i < 64; ++i) src[i] = BYTE(i);
        const int stride = planar ? 8 : 4 * bytes;
        const int out_stride = stride * 3 / 2;
        for(int h : {2, -2})
        {
            memset(dst, 0xee, sizeof(dst));
            ASSERT_EQ(S_OK, filter->CopyBuffer(dst, src, 4, h, stride, mt.subtype));
            for(int row = 0; row < (planar ? 4 : 2); ++row)
            {
                const int from = h < 0 ? row ^ 1 : row;
                EXPECT_EQ(0, memcmp(dst + row * out_stride, src + from * stride, stride));
                EXPECT_EQ(0xee, dst[row * out_stride + stride]);
            }
        }
        EXPECT_EQ(S_OK, filter->GetPin(0)->Disconnect());
    }
}

TEST_F(BaseVideoFilterTest, ClearsYuvOnlyMetadataForDifferentOutputSubtypes)
{
    const DWORD control_bits =
        AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT | AMCONTROL_PAD_TO_16x9;
    const DWORD control_flags = 0xABCDEF00 | control_bits;
    const CMediaType input_type = MakeP010VideoType(control_flags);

    ASSERT_NO_FATAL_FAILURE(ConnectInput(input_type));

    const GUID subtypes[] = { MEDIASUBTYPE_YUY2, MEDIASUBTYPE_RGB32 };
    const DWORD expected_flags[] = {
        0xABCDE000 | control_bits,
        0xABCC6000 | control_bits
    };
    for (size_t index = 0; index < _countof(subtypes); ++index) {
        SCOPED_TRACE(index);
        CMediaType output_type;
        bool found = false;
        for (int position = 0; ; ++position) {
            const HRESULT status = filter->GetMediaType(position, &output_type);
            if (status == VFW_S_NO_MORE_ITEMS)
                break;
            ASSERT_EQ(S_OK, status);
            if (output_type.subtype == subtypes[index]) {
                found = true;
                break;
            }
        }
        ASSERT_TRUE(found);
        ASSERT_EQ(subtypes[index], output_type.subtype);
        ASSERT_EQ(FORMAT_VideoInfo2, output_type.formattype);
        ASSERT_GE(output_type.FormatLength(), sizeof(VIDEOINFOHEADER2));
        EXPECT_EQ(expected_flags[index],
                  ((VIDEOINFOHEADER2 *)output_type.Format())->dwControlFlags);
    }
}

TEST_F(BaseVideoFilterTest, PreservesPaddingFlagsWithoutColorInfo)
{
    const DWORD control_flags = AMCONTROL_USED | AMCONTROL_PAD_TO_16x9;
    const CMediaType input_type = MakeP010VideoType(control_flags);

    ASSERT_NO_FATAL_FAILURE(ConnectInput(input_type));
    CMediaType output_type;
    ASSERT_EQ(S_OK, filter->GetMediaType(0, &output_type));
    EXPECT_EQ(control_flags, ((VIDEOINFOHEADER2 *)output_type.Format())->dwControlFlags);
}

}

#endif // __TEST_VIDEO_INFO2_COLOR_INFO_H__
