#include "stdafx.h"
#include <gtest/gtest.h>

#include "SubtitleInputPin.h"
#include "RTS.h"
#include "VobSubFile.h"
#include "XSUBSubtitle.h"
#include "DSUtil.h"
#include "MediaTypeEx.h"
#include "moreuuids.h"
#include <algorithm>
#include <memory>
#include <vector>

namespace
{
    class SubtitleFilterStub : public CBaseFilter
    {
    public:
        SubtitleFilterStub(CCritSec* lock) : CBaseFilter(NAME("subtitle contract"), NULL, lock, CLSID_NULL) {}
        DECLARE_IUNKNOWN;
        CBasePin* video = nullptr;
        int GetPinCount() override { return video ? 1 : 0; }
        CBasePin* GetPin(int index) override { return index == 0 ? video : nullptr; }
    };

    class SubtitlePinStub : public CSubtitleInputPin
    {
    public:
        SubtitlePinStub(CBaseFilter* filter, CCritSec* lock, CCritSec* subLock, HRESULT* hr)
            : CSubtitleInputPin(filter, lock, subLock, hr) {}
        virtual ~SubtitlePinStub() { delete m_helper; m_helper = NULL; }
        bool Install(const CMediaType& type)
        {
            delete m_helper;
            m_helper = NULL;
            m_mt = type;
            m_helper = CreateHelper(m_mt, this);
            return m_helper != NULL;
        }
        HRESULT Segment(REFERENCE_TIME start, double rate = 1.0)
        {
            return m_helper->NewSegment(start, 1000000000, rate);
        }
        HRESULT Sample(IMediaSample* sample)
        {
            REFERENCE_TIME invalidateFrom = 0;
            return m_helper->Receive(sample, invalidateFrom);
        }
        CRenderedTextSubtitle* Text() { return dynamic_cast<CRenderedTextSubtitle*>(GetSubStream()); }
        HRESULT CheckStreaming() override { return S_OK; }
        int Invalidations() const { return invalidations_; }
        REFERENCE_TIME LastInvalidation() const { return lastInvalidation_; }
    protected:
        virtual void AddSubStream(ISubStream*) {}
        virtual void RemoveSubStream(ISubStream*) {}
        virtual void InvalidateSubtitle(REFERENCE_TIME rtStart, ISubStream*)
        {
            ++invalidations_;
            lastInvalidation_ = rtStart;
        }
    private:
        int invalidations_ = 0;
        REFERENCE_TIME lastInvalidation_ = 0;
    };

    CMediaType SubtitleType(REFGUID subtype, const char* header)
    {
        CMediaType type;
        type.majortype = MEDIATYPE_Subtitle;
        type.subtype = subtype;
        type.formattype = FORMAT_SubtitleInfo;
        const size_t length = strlen(header);
        const size_t size = sizeof(SUBTITLEINFO) + length;
        BYTE* buffer = type.AllocFormatBuffer(static_cast<ULONG>(size));
        memset(buffer, 0, size);
        reinterpret_cast<SUBTITLEINFO*>(buffer)->dwOffset = sizeof(SUBTITLEINFO);
        memcpy(buffer + sizeof(SUBTITLEINFO), header, length);
        return type;
    }

    CMediaType VideoSubtitleType(REFGUID subtype, LONG width, LONG height, bool withFormat)
    {
        CMediaType type;
        type.majortype = MEDIATYPE_Video;
        type.subtype = subtype;
        if (withFormat) {
            type.formattype = FORMAT_VideoInfo;
            BYTE* buffer = type.AllocFormatBuffer(sizeof(VIDEOINFOHEADER));
            memset(buffer, 0, sizeof(VIDEOINFOHEADER));
            VIDEOINFOHEADER* vih = reinterpret_cast<VIDEOINFOHEADER*>(buffer);
            vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            vih->bmiHeader.biWidth = width;
            vih->bmiHeader.biHeight = height;
        }
        return type;
    }

    class XsubBitWriter
    {
    public:
        void Write(unsigned count, unsigned value)
        {
            for (unsigned i = 0; i < count; ++i) {
                if (bit_ == 0) data_.push_back(0);
                if (value & (1u << (count - i - 1))) data_.back() |= static_cast<BYTE>(1u << (7 - bit_));
                bit_ = (bit_ + 1) & 7;
            }
        }

        void Align()
        {
            if (bit_) bit_ = 0;
        }

        const std::vector<BYTE>& Data() const { return data_; }

    private:
        std::vector<BYTE> data_;
        unsigned bit_ = 0;
    };

    void PutXsubRun(XsubBitWriter& writer, unsigned count, unsigned color)
    {
        unsigned bits = count <= 3 ? 2 : count <= 15 ? 6 : count <= 63 ? 10 : 14;
        writer.Write(bits, count <= 255 ? count : 0);
        writer.Write(2, color & 3);
    }

    std::vector<BYTE> EncodeXsubField(const std::vector<BYTE>& pixels, int width, int height, int firstRow)
    {
        XsubBitWriter writer;
        for (int y = firstRow; y < height; y += 2) {
            for (int x = 0; x < width;) {
                const BYTE color = pixels[static_cast<size_t>(y) * width + x] & 3;
                int end = x + 1;
                while (end < width && (pixels[static_cast<size_t>(y) * width + end] & 3) == color && end - x < 255) ++end;
                PutXsubRun(writer, end - x, color);
                x = end;
            }
            writer.Align();
        }
        return writer.Data();
    }

    std::vector<BYTE> MakeXsubPacket(const std::vector<BYTE>& pixels, int width, int height, int x, int y)
    {
        std::vector<BYTE> even = EncodeXsubField(pixels, width, height, 0);
        std::vector<BYTE> odd = EncodeXsubField(pixels, width, height, 1);
        std::vector<BYTE> packet(53 + even.size() + odd.size(), 0);
        memcpy(packet.data(), "[00:00:01.000-00:00:03.000]", 27);
        const auto put16 = [&](int offset, int value) {
            packet[offset] = static_cast<BYTE>(value & 0xff);
            packet[offset + 1] = static_cast<BYTE>((value >> 8) & 0xff);
        };
        put16(27, width);
        put16(29, height);
        put16(31, x);
        put16(33, y);
        put16(35, x + width - 1);
        put16(37, y + height - 1);
        put16(39, static_cast<int>(even.size()));
        const BYTE palette[] = {0, 0, 0, 0xff, 0, 0, 0, 0xff, 0, 0, 0, 0xff};
        memcpy(packet.data() + 41, palette, sizeof(palette));
        memcpy(packet.data() + 53, even.data(), even.size());
        memcpy(packet.data() + 53 + even.size(), odd.data(), odd.size());
        return packet;
    }

    void AppendXsubPadding(std::vector<BYTE>& packet, BYTE firstPadding, BYTE secondPadding)
    {
        packet.push_back(firstPadding);
        packet.push_back(secondPadding);
    }

    std::vector<BYTE> MakeOversizedRowEndXsubPacket()
    {
        std::vector<BYTE> packet(54, 0);
        memcpy(packet.data(), "[00:00:01.000-00:00:03.000]", 27);
        packet[27] = 2;
        packet[29] = 1;
        packet[35] = 1;
        packet[39] = 1;
        packet[44] = 0xff;
        packet[53] = 0xd0;
        return packet;
    }

    void SetBE16(std::vector<BYTE>& packet, int offset, int value)
    {
        packet[offset] = static_cast<BYTE>((value >> 8) & 0xff);
        packet[offset + 1] = static_cast<BYTE>(value & 0xff);
    }

    std::vector<BYTE> MakeDvdPacket()
    {
        std::vector<BYTE> packet = {
            0x00, 0x18, 0x00, 0x06,
            0x90, 0x90,
            0x00, 0x00, 0x00, 0x06,
            0x01,
            0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01,
            0x06, 0x00, 0x04, 0x00, 0x05,
            0xff,
        };
        return packet;
    }

    std::vector<BYTE> MakePaddedDvdPacket(BYTE padding)
    {
        std::vector<BYTE> packet = MakeDvdPacket();
        int dataSize = (packet[2] << 8) | packet[3];
        packet.insert(packet.begin() + dataSize, padding);
        ++dataSize;
        SetBE16(packet, 0, static_cast<int>(packet.size()));
        SetBE16(packet, 2, dataSize);
        SetBE16(packet, dataSize + 2, dataSize);
        return packet;
    }

    std::vector<BYTE> MakeInheritedDvdPacket()
    {
        std::vector<BYTE> packet = {
            0x00, 0x1d, 0x00, 0x06,
            0x90, 0x90,
            0x00, 0x00, 0x00, 0x17,
            0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01,
            0x06, 0x00, 0x04, 0x00, 0x05,
            0xff,
            0x00, 0x00, 0x00, 0x17,
            0x01, 0xff,
        };
        return packet;
    }

    class SubtitleInputContractTest : public testing::Test
    {
    protected:
        CCritSec filterLock_, subtitleLock_;
        CComPtr<SubtitleFilterStub> filter_;
        std::unique_ptr<SubtitlePinStub> pin_;
        CComPtr<IMemAllocator> allocator_;
        HRESULT com_;

        virtual void SetUp()
        {
            com_ = CoInitializeEx(NULL, COINIT_MULTITHREADED);
            ASSERT_TRUE(SUCCEEDED(com_) || com_ == RPC_E_CHANGED_MODE);
            filter_ = new SubtitleFilterStub(&filterLock_);
            HRESULT hr = S_OK;
            pin_.reset(new SubtitlePinStub(filter_, &filterLock_, &subtitleLock_, &hr));
            ASSERT_TRUE(SUCCEEDED(hr));
            allocator_ = new CMemAllocator(NAME("subtitle samples"), NULL, &hr);
            ASSERT_TRUE(SUCCEEDED(hr));
            ALLOCATOR_PROPERTIES requested = {1, 4096, 1, 0}, actual = {};
            ASSERT_EQ(S_OK, allocator_->SetProperties(&requested, &actual));
            ASSERT_EQ(S_OK, allocator_->Commit());
        }

        virtual void TearDown()
        {
            pin_.reset();
            filter_.Release();
            if (allocator_) allocator_->Decommit();
            allocator_.Release();
            if (SUCCEEDED(com_)) CoUninitialize();
        }

        HRESULT Send(const char* payload, REFERENCE_TIME start, REFERENCE_TIME end)
        {
            return SendBytes(reinterpret_cast<const BYTE*>(payload), strlen(payload), start, end);
        }

        HRESULT SendBytes(const BYTE* payload, size_t length, REFERENCE_TIME start, REFERENCE_TIME end, bool untimed = false)
        {
            CComPtr<IMediaSample> sample;
            HRESULT hr = allocator_->GetBuffer(&sample, NULL, NULL, 0);
            if (FAILED(hr)) return hr;
            BYTE* data = NULL;
            if (FAILED(hr = sample->GetPointer(&data))) return hr;
            if (length > static_cast<size_t>(sample->GetSize())) return E_INVALIDARG;
            memcpy(data, payload, length);
            sample->SetActualDataLength(static_cast<long>(length));
            if (untimed) {
                sample->SetTime(nullptr, nullptr);
                return pin_->Receive(sample);
            }
            sample->SetTime(&start, &end);
            return pin_->Sample(sample);
        }
    };

    TEST_F(SubtitleInputContractTest, AdvertisedMediaTypesMatchAcceptedInput)
    {
        CMediaType type = SubtitleType(MEDIASUBTYPE_WEBVTT, "");
        EXPECT_TRUE(IsSubtitleMediaType(type));
        EXPECT_EQ(S_OK, pin_->CheckMediaType(&type));
        type.majortype = MEDIATYPE_Video;
        type.subtype = MEDIASUBTYPE_XSUB;
        EXPECT_TRUE(IsSubtitleMediaType(type));
        EXPECT_EQ(S_OK, pin_->CheckMediaType(&type));
        type.subtype = MEDIASUBTYPE_DVD_SUBPICTURE;
        EXPECT_TRUE(IsSubtitleMediaType(type));
        EXPECT_EQ(S_OK, pin_->CheckMediaType(&type));
        type.subtype = MEDIASUBTYPE_YUY2;
        EXPECT_FALSE(IsSubtitleMediaType(type));
        type.subtype = MEDIASUBTYPE_DVD_SUBPICTURE;
        type.majortype = MEDIATYPE_DVD_ENCRYPTED_PACK;
        EXPECT_FALSE(IsSubtitleMediaType(type));
        EXPECT_TRUE(FAILED(pin_->CheckMediaType(&type)));
        type.majortype = MEDIATYPE_Audio;
        EXPECT_TRUE(FAILED(pin_->CheckMediaType(&type)));
    }

    TEST_F(SubtitleInputContractTest, CompleteWebVTTDocumentSurvivesSegments)
    {
        CMediaType type = SubtitleType(MEDIASUBTYPE_WEBVTT,
            "WEBVTT\n\n00:01.000 --> 00:03.000\npreloaded\n\n");
        const std::vector<BYTE> original(type.pbFormat, type.pbFormat + type.cbFormat);
        ASSERT_TRUE(pin_->Install(type));
        ASSERT_TRUE(pin_->Text() != NULL);
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        EXPECT_STREQ(L"preloaded", pin_->Text()->GetStrW(0).GetString());
        EXPECT_FALSE(pin_->Text()->m_ass_context.m_assloaded);
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        EXPECT_FALSE(pin_->Text()->IsEmpty());
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(20000000)));
        EXPECT_FALSE(pin_->Text()->IsEmpty());
        EXPECT_EQ(0, memcmp(original.data(), type.pbFormat, original.size()));
    }

    TEST_F(SubtitleInputContractTest, StreamedWebVTTClearsEventsButKeepsStyles)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT,
            "WEBVTT\n\nSTYLE\n::cue { color: #ff0000; }\n\n")));
        ASSERT_TRUE(pin_->Text() != NULL);
        EXPECT_TRUE(pin_->Text()->IsEmpty());
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        ASSERT_TRUE(SUCCEEDED(Send("first", 10000000, 30000000)));
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        CStringW first = pin_->Text()->GetStrW(0, true);
        first.MakeLower();
        EXPECT_NE(-1, first.Find(L"0000ff"));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(100000000)));
        EXPECT_TRUE(pin_->Text()->IsEmpty());
        ASSERT_TRUE(SUCCEEDED(Send("second", 10000000, 30000000)));
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        CStringW second = pin_->Text()->GetStrW(0, true);
        second.MakeLower();
        EXPECT_NE(-1, second.Find(L"0000ff"));
        const STSSegment* segment = pin_->Text()->GetSegment(0);
        ASSERT_TRUE(segment != NULL);
        EXPECT_EQ(11000, segment->start);
        EXPECT_EQ(13000, segment->end);
        EXPECT_STREQ(L"second", pin_->Text()->GetStrW(0).GetString());
    }

    TEST_F(SubtitleInputContractTest, StreamedWebVTTBlocksAreParsedWithoutRenderingMetadata)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "WEBVTT\n\n")));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        ASSERT_TRUE(SUCCEEDED(Send(
            "WEBVTT\n\nNOTE hidden --> text\nnot visible\n\nREGION\nid:r\n\nSTYLE\n::cue { color: blue; }\n\nid1\n00:00:01.000 --> 00:00:02.000 align:end\nfirst\n\n00:00:03.000 --> 00:00:04.000\nsecond",
            50000000, 90000000)));
        ASSERT_TRUE(pin_->Text() != NULL);
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        const STSSegment* first = pin_->Text()->SearchSubs(1500, 25.0);
        const STSSegment* second = pin_->Text()->SearchSubs(3500, 25.0);
        ASSERT_TRUE(first != NULL);
        ASSERT_TRUE(second != NULL);
        EXPECT_STREQ(L"first", pin_->Text()->GetStrW(first->subs[0]).GetString());
        EXPECT_STREQ(L"second", pin_->Text()->GetStrW(second->subs[0]).GetString());
        CStringW rawFirst = pin_->Text()->GetStrW(first->subs[0], true);
        rawFirst.MakeLower();
        EXPECT_NE(-1, rawFirst.Find(L"ff0000"));
        EXPECT_EQ(1000, first->start);
        EXPECT_EQ(4000, second->end);
    }

    TEST_F(SubtitleInputContractTest, StreamedWebVTTStyleBlockSurvivesNewSegment)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "WEBVTT\n\n")));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        ASSERT_TRUE(SUCCEEDED(Send("STYLE\n::cue { color: blue; }\n\n", 0, 1000000)));
        EXPECT_TRUE(pin_->Text()->IsEmpty());
        ASSERT_TRUE(SUCCEEDED(Send("styled", 10000000, 20000000)));
        CStringW styled = pin_->Text()->GetStrW(0, true);
        styled.MakeLower();
        EXPECT_NE(-1, styled.Find(L"ff0000"));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(50000000)));
        EXPECT_TRUE(pin_->Text()->IsEmpty());
        ASSERT_TRUE(SUCCEEDED(Send("again", 10000000, 20000000)));
        CStringW again = pin_->Text()->GetStrW(0, true);
        again.MakeLower();
        EXPECT_NE(-1, again.Find(L"ff0000"));
    }

    TEST_F(SubtitleInputContractTest, Utf8HeaderRecognizesWebVTTAndLeavesTextOnlyPayloadIntact)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_UTF8, "WEBVTT\n\n")));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        ASSERT_TRUE(SUCCEEDED(Send("Ordinary first line\nsecond &amp; third", 10000000, 20000000)));
        ASSERT_TRUE(pin_->Text() != NULL);
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        EXPECT_STREQ(L"Ordinary first line\nsecond & third", pin_->Text()->GetStrW(0).GetString());
        EXPECT_FALSE(pin_->Text()->m_ass_context.m_assloaded);
    }

    TEST_F(SubtitleInputContractTest, NewConnectionDoesNotInheritWebVTTStyles)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT,
            "WEBVTT\n\nSTYLE\n::cue { color: #ff0000; }\n\n")));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        ASSERT_TRUE(SUCCEEDED(Send("old", 10000000, 20000000)));
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "WEBVTT\n\n")));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        ASSERT_TRUE(SUCCEEDED(Send("new", 10000000, 20000000)));
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        CStringW value = pin_->Text()->GetStrW(0, true);
        value.MakeLower();
        EXPECT_EQ(-1, value.Find(L"0000ff"));
        EXPECT_STREQ(L"new", pin_->Text()->GetStrW(0).GetString());
    }

    TEST_F(SubtitleInputContractTest, OptionalSubtitleInfoCanBeAbsentWithoutReadingPastTheBlock)
    {
        for (const auto& subtype : {MEDIASUBTYPE_UTF8, MEDIASUBTYPE_HDMVSUB, MEDIASUBTYPE_DVB_SUBTITLES}) {
            for (int extra : {-1, 0, 3}) {
                auto type = SubtitleType(subtype, "abc");
                reinterpret_cast<SUBTITLEINFO*>(type.pbFormat)->dwOffset = 0;
                type.cbFormat = static_cast<ULONG>(sizeof(SUBTITLEINFO) + extra);
                ASSERT_TRUE(pin_->Install(type));
                if (subtype == MEDIASUBTYPE_UTF8) {
                    ASSERT_EQ(S_OK, pin_->Segment(0));
                    ASSERT_EQ(S_OK, Send("text", 10000000, 20000000));
                    EXPECT_STREQ(L"text", pin_->Text()->GetStrW(0).GetString());
                }
            }
        }
    }

    TEST_F(SubtitleInputContractTest, WebVTTPrivateDataWithoutSignatureKeepsLayoutAndStyles)
    {
        for (const char* header : {"", "unrecognized", "STYLE\n::cue { color: #ff0000; }\n\n"}) {
            ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, header)));
            ASSERT_EQ(S_OK, pin_->Segment(0));
            ASSERT_EQ(S_OK, Send("\n\nHello", 10000000, 20000000));
            auto text = pin_->Text();
            ASSERT_NE(nullptr, text);
            EXPECT_EQ(384, text->m_dstScreenSize.cx);
            EXPECT_EQ(288, text->m_dstScreenSize.cy);
            EXPECT_STREQ(L"Hello", text->GetStrW(0).GetString());
            EXPECT_EQ(header[0] == 'S', text->GetStrW(0, true).Find(L"0000ff") >= 0);
        }
    }

    TEST_F(SubtitleInputContractTest, LiteralWebVTTBracesProduceVisibleText)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "")));
        ASSERT_EQ(S_OK, pin_->Segment(0));
        ASSERT_EQ(S_OK, Send("\n\n{door slams}", 10000000, 20000000));
        auto text = pin_->Text();
        text->CreateDefaultStyle(DEFAULT_CHARSET);
        const CSize size(640, 360);
        const CRect video(CPoint(0, 0), size);
        CComPtr<IXySubRenderFrame> frame;
        ASSERT_EQ(S_OK, text->RenderEx(&frame, MSP_RGBA, video, video, size, 15000000, 25));
        ASSERT_TRUE(frame != nullptr);
        int count = 0;
        ASSERT_EQ(S_OK, frame->GetBitmapCount(&count));
        EXPECT_GT(count, 0);
    }

    TEST_F(SubtitleInputContractTest, MalformedCodecPrivateOffsetsAreRejected)
    {
        const DWORD offsets[] = {1, sizeof(SUBTITLEINFO) - 1, MAXDWORD};
        for (size_t i = 0; i < _countof(offsets); ++i) {
            CMediaType type = SubtitleType(MEDIASUBTYPE_WEBVTT, "WEBVTT\n\n");
            reinterpret_cast<SUBTITLEINFO*>(type.pbFormat)->dwOffset = offsets[i];
            EXPECT_FALSE(pin_->Install(type));
        }
    }

    TEST_F(SubtitleInputContractTest, Utf8SampleHeaderSwitchesToWebVTTOnlyForThatTrack)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_UTF8, "")));
        ASSERT_EQ(S_OK, pin_->Segment(0));
        const char header[] = "\xef\xbb\xbfWEBVTT\n\nSTYLE\n::cue { color: red; }\n\n";
        ASSERT_EQ(S_OK, SendBytes(reinterpret_cast<const BYTE*>(header), sizeof(header) - 1, 0, 0, true));
        EXPECT_TRUE(pin_->Text()->IsEmpty());
        ASSERT_EQ(S_OK, Send("one &amp; two", 10000000, 20000000));
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        EXPECT_STREQ(L"one & two", pin_->Text()->GetStrW(0).GetString());
        EXPECT_NE(-1, pin_->Text()->GetStrW(0, true).Find(L"0000ff"));

        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_UTF8, "")));
        ASSERT_EQ(S_OK, pin_->Segment(0));
        ASSERT_EQ(S_OK, Send("WEBVTT &amp; SRT", 10000000, 20000000));
        EXPECT_STREQ(L"WEBVTT &amp; SRT", pin_->Text()->GetStrW(0).GetString());
    }

    TEST_F(SubtitleInputContractTest, WebVTTUsesExplicitTimeWithoutSampleTime)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "")));
        ASSERT_EQ(S_OK, pin_->Segment(50000000));
        const char text[] = "\xef\xbb\xbfWEBVTT\r\n\r\n00:02.000 --> 00:03.000\r\n<u>cue</u>";
        ASSERT_EQ(S_OK, SendBytes(reinterpret_cast<const BYTE*>(text), sizeof(text) - 1, 0, 0, true));
        EXPECT_EQ(1, pin_->Invalidations());
        const auto* segment = pin_->Text()->GetSegment(0);
        ASSERT_NE(nullptr, segment);
        EXPECT_EQ(2000, segment->start);
        EXPECT_EQ(3000, segment->end);
        EXPECT_STREQ(L"cue", pin_->Text()->GetStrW(0).GetString());
    }

    TEST_F(SubtitleInputContractTest, SingleWebVTTCueKeepsExplicitTimesEvenInATimedSample)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "")));
        ASSERT_EQ(S_OK, pin_->Segment(50000000));
        ASSERT_EQ(S_OK, Send("WEBVTT\n\n00:02.000 --> 00:03.000\ncue", 0, 10000000));
        const auto* segment = pin_->Text()->GetSegment(0);
        ASSERT_NE(nullptr, segment);
        EXPECT_EQ(2000, segment->start);
        EXPECT_EQ(3000, segment->end);
    }

    TEST_F(SubtitleInputContractTest, WebVTTRendersExplicitAndSampleTimedCuesAtMediaTime)
    {
        const CSize size(640, 360);
        const CRect video(CPoint(0, 0), size);
        const struct {
            GUID subtype;
            REFERENCE_TIME segment;
            double rate;
        } cases[] = {
            {MEDIASUBTYPE_WEBVTT, 0, 2.0},
            {MEDIASUBTYPE_WEBVTT, 0, 1.5},
            {MEDIASUBTYPE_UTF8, 110000000, 0.5},
        };
        for (const auto& test : cases) {
            SCOPED_TRACE(test.rate);
            ASSERT_TRUE(pin_->Install(SubtitleType(test.subtype, "")));
            ASSERT_EQ(S_OK, pin_->Segment(test.segment, test.rate));
            const auto sampleTime = [&](REFERENCE_TIME mediaTime) {
                return static_cast<REFERENCE_TIME>((mediaTime - test.segment) / test.rate);
            };
            ASSERT_EQ(S_OK, Send("WEBVTT\n\n00:10.000 --> 00:12.000\nexplicit cue",
                sampleTime(100000000), sampleTime(120000000)));
            ASSERT_EQ(S_OK, Send("sample-timed cue", sampleTime(130000000), sampleTime(150000000)));
            auto* text = pin_->Text();
            const auto* sampled = text->SearchSubs2(13500, 25);
            ASSERT_NE(nullptr, sampled);
            EXPECT_EQ(13000, sampled->start);
            text->CreateDefaultStyle(DEFAULT_CHARSET);
            for (REFERENCE_TIME now : {105000000LL, 135000000LL}) {
                SCOPED_TRACE(now);
                CComPtr<IXySubRenderFrame> frame;
                ASSERT_EQ(S_OK, text->RenderEx(&frame, MSP_RGBA, video, video, size, now, 25));
                ASSERT_TRUE(frame);
                int count = 0;
                ASSERT_EQ(S_OK, frame->GetBitmapCount(&count));
                EXPECT_GT(count, 0);
            }
        }
    }

    TEST_F(SubtitleInputContractTest, WebmEmptyFieldsKeepDialogueThatLooksLikeMetadata)
    {
        const struct {
            const char* sample;
            const wchar_t* text;
        } cases[] = {
            {"\n\nNote that the doors close at six.", L"Note that the doors close at six."},
            {"\r\n\r\nNOTE this is dialogue", L"NOTE this is dialogue"},
            {"\n\nSTYLE", L"STYLE"},
            {"\n\nREGION\nnext line", L"REGION\nnext line"},
            {"\n\nWEBVTT", L"WEBVTT"},
            {"\n\nalign:end\nHello", L"align:end\nHello"},
            {"Note that the doors close at six.", L"Note that the doors close at six."},
            {"A --> B", L"A --> B"},
            {"\n\nA --> B", L"A --> B"},
            {"\n\nHello", L"Hello"},
        };
        for (const auto& item : cases) {
            SCOPED_TRACE(item.sample);
            ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "")));
            ASSERT_EQ(S_OK, pin_->Segment(0));
            ASSERT_EQ(S_OK, Send(item.sample, 10000000, 20000000));
            ASSERT_FALSE(pin_->Text()->IsEmpty());
            EXPECT_STREQ(item.text, pin_->Text()->GetStrW(0).GetString());
        }
    }

    TEST_F(SubtitleInputContractTest, WebVTTDocumentCommentsStaySeparateFromCueText)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "")));
        ASSERT_EQ(S_OK, pin_->Segment(0));
        ASSERT_EQ(S_OK, Send("NOTE hidden\n\n00:01.000 --> 00:02.000\nNote the time.", 10000000, 20000000));
        ASSERT_FALSE(pin_->Text()->IsEmpty());
        EXPECT_STREQ(L"Note the time.", pin_->Text()->GetStrW(0).GetString());
    }

    TEST_F(SubtitleInputContractTest, WebmCueFieldsAreSeparateFromMultilineText)
    {
        ASSERT_TRUE(pin_->Install(SubtitleType(MEDIASUBTYPE_WEBVTT, "")));
        ASSERT_EQ(S_OK, pin_->Segment(50000000));
        ASSERT_EQ(S_OK, Send("12\nalign:end\nHello", 10000000, 20000000));
        ASSERT_EQ(S_OK, Send("\r\nline:80% align:start\r\nfirst\r\nsecond", 20000000, 30000000));
        ASSERT_EQ(S_OK, Send("intro\n\nHello", 30000000, 40000000));
        ASSERT_EQ(S_OK, Send("42\nordinary\ntext", 40000000, 50000000));
        ASSERT_EQ(S_OK, Send("align:center\nText", 50000000, 60000000));
        ASSERT_NE(nullptr, pin_->Text()->GetSegment(4));
        EXPECT_EQ(6000, pin_->Text()->GetSegment(0)->start);
        EXPECT_STREQ(L"Hello", pin_->Text()->GetStrW(0).GetString());
        EXPECT_NE(-1, pin_->Text()->GetStrW(0, true).Find(L"\\an3"));
        EXPECT_STREQ(L"first\nsecond", pin_->Text()->GetStrW(1).GetString());
        EXPECT_NE(-1, pin_->Text()->GetStrW(1, true).Find(L"\\an1"));
        EXPECT_STREQ(L"Hello", pin_->Text()->GetStrW(2).GetString());
        EXPECT_STREQ(L"42\nordinary\ntext", pin_->Text()->GetStrW(3).GetString());
        EXPECT_STREQ(L"Text", pin_->Text()->GetStrW(4).GetString());
    }

    TEST_F(SubtitleInputContractTest, XsubMapsTheSubtitleCanvasToTheVideoSurface)
    {
        CXSUBSubtitle sub(&subtitleLock_, L"xsub", 0, {720, 576});
        auto packet = MakeXsubPacket(std::vector<BYTE>(292 * 72, 1), 292, 72, 214, 464);
        ASSERT_EQ(S_OK, sub.ParseSample(packet.data(), static_cast<long>(packet.size())));
        for (const auto size : {CSize(704, 416), CSize(720, 576), CSize(1440, 1152)}) {
            std::vector<DWORD> pixels(size.cx * size.cy, 0xff000000);
            SubPicDesc spd = {};
            spd.type = MSP_RGBA;
            spd.w = size.cx;
            spd.h = size.cy;
            spd.bpp = 32;
            spd.pitch = spd.w * 4;
            spd.bits = reinterpret_cast<BYTE*>(pixels.data());
            RECT box = {};
            ASSERT_EQ(S_OK, sub.Render(spd, 15000000, 25, box));
            CRect expected(MulDiv(214, spd.w, 720), MulDiv(464, spd.h, 576),
                           MulDiv(506, spd.w, 720), MulDiv(536, spd.h, 576));
            EXPECT_TRUE(EqualRect(&expected, &box));
            EXPECT_EQ(expected.Width() * expected.Height(), std::count(pixels.begin(), pixels.end(), 0x00ff0000u));
        }
    }

    TEST_F(SubtitleInputContractTest, XsubCacheIntervalsFollowAllPictureChanges)
    {
        CXSUBSubtitle sub(&subtitleLock_, L"xsub", 0, {8, 6});
        auto a = MakeXsubPacket({1, 1, 1, 1}, 2, 2, 0, 0);
        auto b = MakeXsubPacket({2, 2, 2, 2}, 2, 2, 4, 0);
        memcpy(a.data(), "[00:00:10.000-00:00:20.000]", 27);
        memcpy(b.data(), "[00:00:15.000-00:00:18.000]", 27);
        // Splitters may deliver the nested picture first.
        ASSERT_EQ(S_OK, sub.ParseSample(b.data(), static_cast<long>(b.size())));
        ASSERT_EQ(S_OK, sub.ParseSample(a.data(), static_cast<long>(a.size())));

        DWORD pixels[48] = {};
        SubPicDesc spd = {};
        spd.type = MSP_RGBA;
        spd.w = 8;
        spd.h = 6;
        spd.pitch = 32;
        spd.bits = reinterpret_cast<BYTE*>(pixels);
        const REFERENCE_TIME second = 10000000;
        const struct { int now, start, stop, right; } cases[] = {
            {11, 10, 15, 2}, {16, 15, 18, 6}, {19, 18, 20, 2}
        };
        POSITION pos = sub.GetStartPosition(0, 25);
        for (const auto& c : cases) {
            ASSERT_NE(nullptr, pos);
            EXPECT_EQ(pos, sub.GetStartPosition(c.now * second, 25));
            EXPECT_EQ(c.start * second, sub.GetStart(pos, 25));
            EXPECT_EQ(c.stop * second, sub.GetStop(pos, 25));
            RECT box = {};
            ASSERT_EQ(S_OK, sub.Render(spd, c.now * second, 25, box));
            EXPECT_EQ(c.right, box.right);
            pos = sub.GetNext(pos);
        }
        EXPECT_EQ(nullptr, pos);
        EXPECT_EQ(nullptr, sub.GetStartPosition(21 * second, 25));
        // A delay adjustment can move the requested time back without a seek.
        EXPECT_NE(nullptr, sub.GetStartPosition(17 * second, 25));
    }

    TEST_F(SubtitleInputContractTest, XsubPlaybackReleasesExpiredPicturesAndKeepsFutureOnes)
    {
        CXSUBSubtitle sub(&subtitleLock_, L"xsub", 0, {8, 6});
        auto packet = MakeXsubPacket({1, 1, 2, 2}, 2, 2, 0, 0);
        ASSERT_EQ(S_OK, sub.ParseSample(packet.data(), static_cast<long>(packet.size())));
        memcpy(packet.data(), "[00:02:00.000-00:02:03.000]", 27);
        ASSERT_EQ(S_OK, sub.ParseSample(packet.data(), static_cast<long>(packet.size())));
        ASSERT_NE(nullptr, sub.GetStartPosition(1210000000, 25));
        POSITION first = sub.GetStartPosition(0, 25);
        ASSERT_NE(nullptr, first);
        EXPECT_EQ(1200000000, sub.GetStart(first, 25));
    }

    TEST_F(SubtitleInputContractTest, UntimedXsubReachesTheProviderAndInvalidatesOnlyValidPackets)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_XSUB, 8, 6, true)));
        ASSERT_EQ(S_OK, pin_->Segment(50000000));
        const auto packet = MakeXsubPacket({1, 1, 2, 2}, 2, 2, 0, 0);
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size() - 1, 0, 0, true));
        EXPECT_EQ(0, pin_->Invalidations());
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 0, 0, true));
        EXPECT_EQ(1, pin_->Invalidations());
        EXPECT_EQ(10000000, pin_->LastInvalidation());
        const auto stream = dynamic_cast<CXSUBSubtitle*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        POSITION pos = stream->GetStartPosition(15000000, 25);
        ASSERT_NE(nullptr, pos);
        EXPECT_EQ(10000000, stream->GetStart(pos, 25));
    }

    TEST_F(SubtitleInputContractTest, XsubUsesFieldOffsetAcrossPadding)
    {
        CXSUBSubtitle subtitle(&subtitleLock_, _T("xsub"), 0, {2, 2});
        auto packet = MakeXsubPacket({1, 1, 2, 2}, 2, 2, 0, 0);
        packet.insert(packet.begin() + 54, 0);
        packet[39] = 2;
        ASSERT_EQ(S_OK, subtitle.ParseSample(packet.data(), static_cast<long>(packet.size())));
        DWORD target[4] = {};
        SubPicDesc spd = {};
        spd.type = MSP_RGBA;
        spd.w = spd.h = 2;
        spd.pitch = 8;
        spd.bits = reinterpret_cast<BYTE*>(target);
        RECT box = {};
        ASSERT_EQ(S_OK, subtitle.Render(spd, 15000000, 25.0, box));
        EXPECT_EQ(0x00ff0000u, target[0]);
        EXPECT_EQ(0x0000ff00u, target[2]);
        packet.resize(54); // The actual odd field and padding are missing.
        packet[39] = 4;
        EXPECT_EQ(E_INVALIDARG, subtitle.ParseSample(packet.data(), static_cast<long>(packet.size())));
    }

    TEST_F(SubtitleInputContractTest, XsubRecoversPackedRowsWithUnreliableHeaderFields)
    {
        for (int offset : {1, 3, 4, 99}) {
            CXSUBSubtitle sub(&subtitleLock_, L"xsub", 0, {2, 4});
            auto packet = MakeXsubPacket({1, 1, 2, 2, 1, 1, 3, 3}, 2, 4, 0, 0);
            packet[35] = packet[37] = 0;
            packet[39] = static_cast<BYTE>(offset);
            if (offset == 4) packet.insert(packet.end(), {0x90, 0x00}); // Fails after one odd row.
            ASSERT_EQ(S_OK, sub.ParseSample(packet.data(), static_cast<long>(packet.size())));
            DWORD pixels[8] = {};
            SubPicDesc spd = {};
            spd.type = MSP_RGBA;
            spd.w = 2;
            spd.h = 4;
            spd.pitch = 8;
            spd.bits = reinterpret_cast<BYTE*>(pixels);
            RECT box = {};
            ASSERT_EQ(S_OK, sub.Render(spd, 15000000, 25, box));
            EXPECT_EQ(0x00ff0000u, pixels[0]);
            EXPECT_EQ(0x0000ff00u, pixels[2]);
            EXPECT_EQ(0x000000ffu, pixels[6]);
        }
    }

    TEST_F(SubtitleInputContractTest, XsubDecodesPaletteAlphaAndInterlacedRows)
    {
        SIZE videoSize = {8, 6};
        CXSUBSubtitle subtitle(&subtitleLock_, _T("xsub"), 0, videoSize);
        std::vector<BYTE> pixels = {
            1, 1, 2, 0,
            3, 0, 0, 1,
            2, 3, 3, 0,
        };
        std::vector<BYTE> packet = MakeXsubPacket(pixels, 4, 3, 1, 2);
        packet[39] = 0xff;
        packet[40] = 0xff;
        ASSERT_EQ(S_OK, subtitle.ParseSample(packet.data(), static_cast<long>(packet.size())));
        POSITION pos = subtitle.GetStartPosition(15000000, 25.0);
        ASSERT_TRUE(pos != NULL);
        EXPECT_EQ(10000000, subtitle.GetStart(pos, 25.0));
        EXPECT_EQ(30000000, subtitle.GetStop(pos, 25.0));

        std::vector<DWORD> target(8 * 6, 0xcccccccc);
        SubPicDesc spd;
        spd.type = MSP_RGBA;
        spd.w = 8;
        spd.h = 6;
        spd.bpp = 32;
        spd.pitch = spd.w * 4;
        spd.bits = reinterpret_cast<BYTE*>(target.data());
        RECT bbox = {};
        ASSERT_EQ(S_OK, subtitle.Render(spd, 15000000, 25.0, bbox));
        EXPECT_EQ(1, bbox.left);
        EXPECT_EQ(2, bbox.top);
        EXPECT_EQ(5, bbox.right);
        EXPECT_EQ(5, bbox.bottom);
        EXPECT_EQ(0x00ff0000u, target[2 * 8 + 1]);
        EXPECT_EQ(0x0000ff00u, target[2 * 8 + 3]);
        EXPECT_EQ(0x000000ffu, target[3 * 8 + 1]);
        EXPECT_EQ(0xccccccccu, target[3 * 8 + 2]); // Transparent runs leave the destination untouched.
        EXPECT_EQ(0x0000ff00u, target[4 * 8 + 1]);
    }

    TEST_F(SubtitleInputContractTest, XsubTransparentRunsPreserveEarlierPictures)
    {
        CXSUBSubtitle sub(&subtitleLock_, L"xsub", 0, {4, 2});
        auto base = MakeXsubPacket({1, 1, 1, 1, 1, 1}, 3, 2, 0, 0);
        auto overlay = MakeXsubPacket({0, 2, 0, 3, 0, 0}, 3, 2, 1, 0);
        memcpy(overlay.data(), "[00:00:02.000-00:00:04.000]", 27);
        ASSERT_EQ(S_OK, sub.ParseSample(base.data(), static_cast<long>(base.size())));
        ASSERT_EQ(S_OK, sub.ParseSample(overlay.data(), static_cast<long>(overlay.size())));

        const DWORD clear = 0xff000000, red = 0x00ff0000, green = 0x0000ff00, blue = 0x000000ff;
        std::vector<DWORD> pixels(8, clear);
        SubPicDesc spd = {};
        spd.type = MSP_RGBA;
        spd.w = 4;
        spd.h = 2;
        spd.pitch = 16;
        spd.bits = reinterpret_cast<BYTE*>(pixels.data());
        RECT box = {};
        ASSERT_EQ(S_OK, sub.Render(spd, 25000000, 25, box));
        EXPECT_EQ(std::vector<DWORD>({red, red, green, clear, red, blue, red, clear}), pixels);

        std::fill(pixels.begin(), pixels.end(), clear);
        ASSERT_EQ(S_OK, sub.Render(spd, 35000000, 25, box));
        EXPECT_EQ(std::vector<DWORD>({clear, clear, green, clear, clear, blue, clear, clear}), pixels);
    }

    TEST_F(SubtitleInputContractTest, XsubScalesWithoutMutatingPosition)
    {
        SIZE videoSize = {10, 8};
        CXSUBSubtitle subtitle(&subtitleLock_, _T("xsub"), 0, videoSize);
        std::vector<BYTE> pixels(4 * 3, 1);
        std::vector<BYTE> packet = MakeXsubPacket(pixels, 4, 3, 6, 4);
        ASSERT_EQ(S_OK, subtitle.ParseSample(packet.data(), static_cast<long>(packet.size())));

        std::vector<DWORD> first(8 * 6, 0xcccccccc), second(8 * 6, 0xcccccccc);
        SubPicDesc spd;
        spd.type = MSP_RGBA;
        spd.w = 8;
        spd.h = 6;
        spd.bpp = 32;
        spd.pitch = spd.w * 4;
        RECT firstBox = {}, secondBox = {};
        spd.bits = reinterpret_cast<BYTE*>(first.data());
        ASSERT_EQ(S_OK, subtitle.Render(spd, 15000000, 25.0, firstBox));
        spd.bits = reinterpret_cast<BYTE*>(second.data());
        ASSERT_EQ(S_OK, subtitle.Render(spd, 15000000, 25.0, secondBox));
        EXPECT_EQ(5, firstBox.left);
        EXPECT_EQ(3, firstBox.top);
        EXPECT_EQ(8, firstBox.right);
        EXPECT_EQ(5, firstBox.bottom);
        EXPECT_EQ(6, std::count(first.begin(), first.end(), 0x00ff0000u));
        EXPECT_TRUE(EqualRect(&firstBox, &secondBox));
        EXPECT_EQ(first, second);
    }

    TEST_F(SubtitleInputContractTest, XsubAcceptsOddDimensionsAndLegalRowEndPadding)
    {
        SIZE videoSize = {6, 6};
        CXSUBSubtitle subtitle(&subtitleLock_, _T("xsub"), 0, videoSize);
        std::vector<BYTE> pixels = {
            1, 1, 2,
            1, 1, 2,
            1, 1, 2,
        };
        std::vector<BYTE> packet = MakeXsubPacket(pixels, 3, 3, 0, 0);
        AppendXsubPadding(packet, 0xd0, 0xd0);
        ASSERT_EQ(S_OK, subtitle.ParseSample(packet.data(), static_cast<long>(packet.size())));
        std::vector<BYTE> oversized = MakeOversizedRowEndXsubPacket();
        ASSERT_EQ(S_OK, subtitle.ParseSample(oversized.data(), static_cast<long>(oversized.size())));
        std::vector<DWORD> target(6 * 6, 0xcccccccc);
        SubPicDesc spd;
        spd.type = MSP_RGBA;
        spd.w = 6;
        spd.h = 6;
        spd.bpp = 32;
        spd.pitch = spd.w * 4;
        spd.bits = reinterpret_cast<BYTE*>(target.data());
        RECT bbox = {};
        ASSERT_EQ(S_OK, subtitle.Render(spd, 15000000, 25.0, bbox));
        EXPECT_EQ(3, bbox.right);
        EXPECT_EQ(3, bbox.bottom);
        EXPECT_EQ(0x0000ff00u, target[2]);
    }

    TEST_F(SubtitleInputContractTest, XsubRejectsTruncatedAndInvalidRleAndClearsOnNewSegment)
    {
        SIZE videoSize = {8, 6};
        CXSUBSubtitle subtitle(&subtitleLock_, _T("xsub"), 0, videoSize);
        std::vector<BYTE> packet = MakeXsubPacket(std::vector<BYTE>(4, 1), 2, 2, 0, 0);
        ASSERT_EQ(S_OK, subtitle.ParseSample(packet.data(), static_cast<long>(packet.size())));
        ASSERT_TRUE(subtitle.GetStartPosition(15000000, 25.0) != NULL);
        ASSERT_EQ(S_OK, subtitle.NewSegment(50000000, 100000000, 1.0));
        EXPECT_TRUE(subtitle.GetStartPosition(15000000, 25.0) == NULL);

        std::vector<BYTE> truncated = packet;
        truncated.pop_back();
        EXPECT_TRUE(FAILED(subtitle.ParseSample(truncated.data(), static_cast<long>(truncated.size()))));

        std::vector<BYTE> bad = MakeOversizedRowEndXsubPacket();
        bad[53] = 0x00;
        EXPECT_TRUE(FAILED(subtitle.ParseSample(bad.data(), static_cast<long>(bad.size()))));
    }

    TEST_F(SubtitleInputContractTest, XsubInputUsesPacketTimestampsWithoutSegmentOrSampleOffset)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_XSUB, 8, 6, true)));
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(50000000)));
        std::vector<BYTE> packet = MakeXsubPacket(std::vector<BYTE>(4, 1), 2, 2, 0, 0);
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 70000000, 90000000));
        CXSUBSubtitle* stream = dynamic_cast<CXSUBSubtitle*>(pin_->GetSubStream());
        ASSERT_TRUE(stream != NULL);
        POSITION pos = stream->GetStartPosition(0, 25.0);
        ASSERT_TRUE(pos != NULL);
        EXPECT_EQ(10000000, stream->GetStart(pos, 25.0));
        EXPECT_EQ(30000000, stream->GetStop(pos, 25.0));
    }

    TEST_F(SubtitleInputContractTest, RawDvdLivesUntilReplacementUnlessThePacketOrSampleEnds)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 720, 576, true)));
        ASSERT_EQ(S_OK, pin_->Segment(5000000));
        auto* stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        auto packet = MakeDvdPacket();
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 10000000, 10000001));
        POSITION first = stream->GetStartPosition(15000000, 25);
        ASSERT_NE(nullptr, first);
        EXPECT_GT(stream->GetStop(first, 25), 25000000);

        CComPtr<IMediaSample> sample;
        ASSERT_EQ(S_OK, allocator_->GetBuffer(&sample, nullptr, nullptr, 0));
        BYTE* data = nullptr;
        ASSERT_EQ(S_OK, sample->GetPointer(&data));
        memcpy(data, packet.data(), packet.size());
        sample->SetActualDataLength(static_cast<long>(packet.size()));
        REFERENCE_TIME start = 30000000;
        ASSERT_EQ(S_OK, sample->SetTime(&start, nullptr));
        ASSERT_EQ(S_OK, pin_->Sample(sample));
        EXPECT_EQ(35000000, stream->GetStop(first, 25));
        sample.Release();
        POSITION second = stream->GetStartPosition(45000000, 25);
        ASSERT_NE(nullptr, second);

        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 50000000, 60000000));
        EXPECT_EQ(55000000, stream->GetStop(second, 25));
        EXPECT_EQ(nullptr, stream->GetStartPosition(65000000, 25));

        SetBE16(packet, 8, static_cast<int>(packet.size()));
        packet.insert(packet.end(), {0, 90, 0, 24, 0x02, 0xff});
        SetBE16(packet, 0, static_cast<int>(packet.size()));
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 70000000, 70000001));
        POSITION last = stream->GetStartPosition(75000000, 25);
        ASSERT_NE(nullptr, last);
        EXPECT_EQ(85240000, stream->GetStop(last, 25));
    }

    TEST_F(SubtitleInputContractTest, StandaloneDvdStopClearsAnOpenEndedPicture)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 720, 576, true)));
        ASSERT_EQ(S_OK, pin_->Segment(0));
        auto* stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        const auto packet = MakeDvdPacket();
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 10000000, 10000001));
        POSITION first = stream->GetStartPosition(15000000, 25);
        ASSERT_NE(nullptr, first);
        const BYTE stop[] = {0, 10, 0, 4, 0, 90, 0, 4, 0x02, 0xff};
        ASSERT_EQ(S_OK, SendBytes(stop, sizeof(stop), 20000000, 20000001));
        EXPECT_EQ(30240000, stream->GetStop(first, 25));
        EXPECT_EQ(nullptr, stream->GetStartPosition(30240000, 25));
    }

    TEST_F(SubtitleInputContractTest, VobSubZeroDurationStillClears)
    {
        CVobSubStream stream(&subtitleLock_);
        auto packet = MakeDvdPacket();
        stream.Add(10000000, 50000000, packet.data(), static_cast<int>(packet.size()));
        stream.Add(20000000, 20000000, packet.data(), static_cast<int>(packet.size()));
        ASSERT_NE(nullptr, stream.GetStartPosition(15000000, 25));
        EXPECT_EQ(nullptr, stream.GetStartPosition(20000000, 25));
    }

    TEST_F(SubtitleInputContractTest, DisablingPlacementOverrideRestoresAuthoredVobSubAlignment)
    {
        CVobSubSettings settings;
        settings.m_size = CSize(400, 200);
        settings.m_img.rect = CRect(20, 30, 60, 50);
        settings.m_org = CPoint(150, 80);
        settings.m_fAlign = true;
        settings.m_alignhor = settings.m_alignver = 2;
        CRect bounds;
        settings.GetDestrect(bounds);
        EXPECT_EQ(CRect(110, 60, 150, 80), bounds);
        settings.SetPlacementOverride(true, CSize(50, 50));
        settings.GetDestrect(bounds);
        EXPECT_EQ(CRect(180, 90, 220, 110), bounds);
        settings.SetPlacementOverride(false, CSize(50, 50));
        settings.GetDestrect(bounds);
        EXPECT_EQ(CRect(110, 60, 150, 80), bounds);
    }

    TEST_F(SubtitleInputContractTest, EmbeddedVobSubForcedOnlyHidesNormalPackets)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 8, 6, true)));
        auto* stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        auto packet = MakeDvdPacket();
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 10000000, 20000000));
        packet[10] = 0x00; // Forced display command.
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 20000000, 30000000));

        DWORD pixels[48] = {};
        SubPicDesc spd = {};
        spd.type = MSP_RGBA;
        spd.w = 8;
        spd.h = 6;
        spd.bpp = 32;
        spd.pitch = 32;
        spd.bits = reinterpret_cast<BYTE*>(pixels);
        RECT box = {};
        const auto hasPixels = [&] {
            return std::any_of(std::begin(pixels), std::end(pixels), [](DWORD pixel) { return pixel != 0; });
        };
        EXPECT_EQ(S_OK, stream->Render(spd, 15000000, 25, box));
        EXPECT_TRUE(hasPixels());

        stream->m_fOnlyShowForcedSubs = true;
        memset(pixels, 0, sizeof(pixels));
        EXPECT_EQ(E_FAIL, stream->Render(spd, 15000000, 25, box));
        EXPECT_FALSE(hasPixels());
        EXPECT_EQ(S_OK, stream->Render(spd, 25000000, 25, box));
        EXPECT_TRUE(hasPixels());
    }

    TEST_F(SubtitleInputContractTest, DvdFallbackColorKeepsPacketContrast)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 8, 6, true)));
        ASSERT_EQ(S_OK, pin_->Segment(0));
        auto* stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        auto packet = MakeDvdPacket();
        packet.insert(packet.begin() + 11, {0x04, 0x00, 0x80});
        SetBE16(packet, 0, static_cast<int>(packet.size()));
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 10000000, 20000000));
        DWORD pixels[48] = {};
        SubPicDesc spd = {};
        spd.type = MSP_RGBA;
        spd.w = 8;
        spd.h = 6;
        spd.bpp = 32;
        spd.pitch = 32;
        spd.bits = reinterpret_cast<BYTE*>(pixels);
        RECT box = {};
        ASSERT_EQ(S_OK, stream->Render(spd, 15000000, 25, box));
        const auto& image = stream->m_img;
        const auto& pixel = image.lpPixels[-image.rect.top * image.rect.Width() - image.rect.left];
        EXPECT_EQ(0xe0, pixel.rgbRed);
        EXPECT_EQ(0x88, pixel.rgbReserved);

        // A real zero contrast command is distinct from no command.
        packet[13] = 0;
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 20000000, 30000000));
        stream->Render(spd, 25000000, 25, box);
        EXPECT_EQ(0, image.lpPixels[0].rgbReserved);

        // Explicit IDX colors retain their own alpha even with a contrast command.
        CVobSubImage custom;
        ASSERT_TRUE(custom.Decode(packet.data(), packet.size(), 6, INT_MAX, true, stream->m_tridx,
                                  stream->m_orgpal, stream->m_cuspal, false));
        EXPECT_EQ(0xff, custom.lpPixels[0].rgbReserved);
    }

    TEST_F(SubtitleInputContractTest, VobSubStopsAtCompleteRowsWhenFieldsEndEarly)
    {
        auto packet = MakeDvdPacket();
        packet[17] = 3; // The display area declares four rows, with one encoded row per field.
        CVobSubImage image;
        RGBQUAD palette[16] = {};
        ASSERT_TRUE(image.Decode(packet.data(), packet.size(), 6, INT_MAX, false, 0, palette, nullptr, false));
        EXPECT_EQ(2, image.rect.Height());
        EXPECT_FALSE(image.GetPacketInfo(packet.data(), packet.size(), 6, INT_MAX, true));
    }

    TEST_F(SubtitleInputContractTest, DvdSkipsColorChangesWithinCommandBounds)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 720, 480, true)));
        ASSERT_EQ(S_OK, pin_->Segment(0));
        auto packet = MakeDvdPacket();
        // CHG_COLCON precedes the coordinates and field offsets. Its length includes the size word.
        packet.insert(packet.begin() + 11, {7, 0, 16, 0, 0, 0x10, 1, 0, 0, 0x32, 0x10,
                                            0xff, 0xf0, 0x0f, 0xff, 0xff, 0xff});
        SetBE16(packet, 0, static_cast<int>(packet.size()));
        ASSERT_EQ(S_OK, SendBytes(packet.data(), packet.size(), 10000000, 20000000));
        auto stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        EXPECT_EQ(480, stream->m_size.cy);
        CVobSubImage image;
        ASSERT_TRUE(image.GetPacketInfo(packet.data(), packet.size(), 6, INT_MAX));
        EXPECT_EQ(2, image.rect.Width());
        for (int length : {0, 1, 0xffff}) {
            SetBE16(packet, 12, length);
            EXPECT_EQ(S_FALSE, SendBytes(packet.data(), packet.size(), 20000000, 30000000));
        }
        packet.resize(13);
        SetBE16(packet, 0, static_cast<int>(packet.size()));
        EXPECT_EQ(S_FALSE, SendBytes(packet.data(), packet.size(), 20000000, 30000000));
    }

    TEST_F(SubtitleInputContractTest, VobSubKeepsPixelsWhenColorChangeLengthIsDamaged)
    {
        // The bitmap and offsets are complete before the damaged CHG_COLCON.
        const std::vector<BYTE> commands[] = {
            {7}, {7, 0}, {7, 0, 0, 0xff}, {7, 0, 1, 0xff}, {7, 0, 3, 0xff}, {7, 0xff, 0xff, 0xff}
        };
        for (const auto& command : commands) {
            SCOPED_TRACE(testing::PrintToString(command));
            auto packet = MakeDvdPacket();
            packet.pop_back();
            packet.insert(packet.end(), command.begin(), command.end());
            // The following command block must still stop the picture at 1024 ms.
            const int next = static_cast<int>(packet.size());
            SetBE16(packet, 8, next);
            packet.insert(packet.end(), {0, 90, 0, 0, 2, 0xff});
            SetBE16(packet, next + 2, next);
            SetBE16(packet, 0, static_cast<int>(packet.size()));

            CVobSubImage image;
            EXPECT_FALSE(image.GetPacketInfo(packet.data(), packet.size(), 6, INT_MAX, true));
            CVobSubStream stream(&subtitleLock_);
            EXPECT_TRUE(stream.Add(10000000, 20000000, packet.data(), static_cast<int>(packet.size())));
            RGBQUAD original[16] = {}, custom[4] = {};
            custom[1].rgbReserved = 0xff;
            const bool decoded = image.Decode(packet.data(), packet.size(), 6, INT_MAX, true, 0, original, custom, false);
            EXPECT_TRUE(decoded);
            if (decoded) {
                EXPECT_EQ(0xff, image.lpPixels[0].rgbReserved);
                EXPECT_EQ(1024, image.stopOffset);
            }
        }
    }

    TEST_F(SubtitleInputContractTest, DvdSubpictureCreatesVobSubProviderAndRejectsMalformedPacket)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 640, 360, true)));
        CVobSubStream* stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_TRUE(stream != NULL);
        EXPECT_EQ(640, stream->m_size.cx);
        EXPECT_EQ(360, stream->m_size.cy);
        EXPECT_TRUE(stream->m_fCustomPal);
        EXPECT_EQ(1, stream->m_tridx);
        EXPECT_EQ(0, stream->m_cuspal[0].rgbReserved);
        EXPECT_EQ(0xff, stream->m_cuspal[1].rgbReserved);
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(5000000)));
        std::vector<BYTE> valid = MakeDvdPacket();
        EXPECT_EQ(S_OK, SendBytes(valid.data(), valid.size(), 10000000, 20000000));
        EXPECT_TRUE(stream->GetStartPosition(15000000, 25.0) != NULL);
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(50000000)));
        EXPECT_TRUE(stream->GetStartPosition(15000000, 25.0) == NULL);
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        std::vector<BYTE> padded = MakePaddedDvdPacket(0x00);
        EXPECT_EQ(S_OK, SendBytes(padded.data(), padded.size(), 10000000, 20000000));
        CVobSubImage image;
        RGBQUAD orgpal[16] = {}, cuspal[4] = {};
        cuspal[1].rgbReserved = 0xff;
        ASSERT_TRUE(image.Decode(padded.data(), padded.size(), (padded[2] << 8) | padded[3], INT_MAX, true, 0, orgpal, cuspal, false));
        EXPECT_EQ(0, image.displayOffset);
        EXPECT_EQ(-1, image.stopOffset);
        EXPECT_EQ(2, image.rect.Width());
        EXPECT_EQ(2, image.rect.Height());
        EXPECT_EQ(0xff, image.lpPixels[0].rgbReserved);
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        std::vector<BYTE> inherited = MakeInheritedDvdPacket();
        EXPECT_EQ(S_OK, SendBytes(inherited.data(), inherited.size(), 10000000, 20000000));
        EXPECT_TRUE(stream->GetStartPosition(15000000, 25.0) != NULL);
        ASSERT_TRUE(SUCCEEDED(pin_->Segment(0)));
        const BYTE malformed[] = {0, 8, 0, 4, 0, 0, 0, 0};
        EXPECT_EQ(S_FALSE, SendBytes(malformed, sizeof(malformed), 10000000, 20000000));
        std::vector<BYTE> missingDisplay = valid;
        missingDisplay[11] = 0xff;
        EXPECT_EQ(S_FALSE, SendBytes(missingDisplay.data(), missingDisplay.size(), 10000000, 20000000));
        std::vector<BYTE> badOffsets = valid;
        badOffsets[21] = 0;
        badOffsets[22] = 0;
        EXPECT_EQ(S_FALSE, SendBytes(badOffsets.data(), badOffsets.size(), 10000000, 20000000));
        auto nonzeroPadding = MakePaddedDvdPacket(0x10);
        nonzeroPadding[4] |= 0x0f;
        EXPECT_EQ(S_OK, SendBytes(nonzeroPadding.data(), nonzeroPadding.size(), 10000000, 20000000));
        auto shortRow = MakeDvdPacket();
        shortRow[4] = 0;
        EXPECT_EQ(S_FALSE, SendBytes(shortRow.data(), shortRow.size(), 10000000, 20000000));
        std::vector<BYTE> truncated = valid;
        truncated.pop_back();
        truncated[1] = static_cast<BYTE>(truncated.size());
        EXPECT_EQ(S_FALSE, SendBytes(truncated.data(), truncated.size(), 10000000, 20000000));
    }

    TEST_F(SubtitleInputContractTest, DvdUsesConnectedVideoHeightWhenSubtitleSizeIsMissing)
    {
        class VideoOutput : public CBasePin
        {
        public:
            VideoOutput(CBaseFilter* filter, CCritSec* lock, HRESULT* hr)
                : CBasePin(NAME("video"), filter, lock, hr, L"video", PINDIR_OUTPUT) {}
            HRESULT CheckMediaType(const CMediaType*) override { return S_OK; }
            STDMETHODIMP BeginFlush() override { return S_OK; }
            STDMETHODIMP EndFlush() override { return S_OK; }
            STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* type) override
            {
                const auto video = VideoSubtitleType(MEDIASUBTYPE_MPEG2_VIDEO, 720, 480, true);
                return CopyMediaType(type, &video);
            }
        };
        HRESULT hr = S_OK;
        VideoOutput video(filter_, &filterLock_, &hr);
        ASSERT_TRUE(SUCCEEDED(hr));
        filter_->video = &video;
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 0, 0, false)));
        auto stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        EXPECT_EQ(480, stream->m_size.cy);
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 720, 576, true)));
        stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_NE(nullptr, stream);
        EXPECT_EQ(576, stream->m_size.cy);
        filter_->video = nullptr;
    }

    TEST_F(SubtitleInputContractTest, DvdSubpictureFallsBackToPalFrameSize)
    {
        ASSERT_TRUE(pin_->Install(VideoSubtitleType(MEDIASUBTYPE_DVD_SUBPICTURE, 0, 0, false)));
        CVobSubStream* stream = dynamic_cast<CVobSubStream*>(pin_->GetSubStream());
        ASSERT_TRUE(stream != NULL);
        EXPECT_EQ(720, stream->m_size.cx);
        EXPECT_EQ(576, stream->m_size.cy);
    }

    TEST_F(SubtitleInputContractTest, LoadExtensionDefaultMigrationPreservesCustomAndEmptyLists)
    {
        EXPECT_STREQ(_T("ass;ssa;srt;idx;sup;txt;usf;xss;ssf;smi;psb;rt;sub;vtt;lrc;ttml"),
            MigrateSubtitleLoadExtList(_T(""), true).GetString());
        EXPECT_STREQ(_T("ass;ssa;srt;idx;sup;txt;usf;xss;ssf;smi;psb;rt;sub;vtt;lrc;ttml"),
            MigrateSubtitleLoadExtList(_T("ass;ssa;srt;idx;sup;txt;usf;xss;ssf;smi;psb;rt;sub"), false).GetString());
        EXPECT_STREQ(_T("ass;srt"), MigrateSubtitleLoadExtList(_T("ass;srt"), false).GetString());
        EXPECT_STREQ(_T(""), MigrateSubtitleLoadExtList(_T(""), false).GetString());
    }

    TEST_F(SubtitleInputContractTest, MediaTypeCodecNamesIncludeBitmapSubtitleInputs)
    {
        EXPECT_STREQ(_T("XSUB"), CMediaTypeEx::GetSubtitleCodecName(MEDIASUBTYPE_XSUB).GetString());
        EXPECT_STREQ(_T("DVD Subpicture"), CMediaTypeEx::GetSubtitleCodecName(MEDIASUBTYPE_DVD_SUBPICTURE).GetString());
        CMediaTypeEx type;
        type.majortype = MEDIATYPE_Video;
        type.subtype = MEDIASUBTYPE_XSUB;
        EXPECT_NE(-1, type.ToString(NULL).Find(_T("XSUB")));
    }
}
