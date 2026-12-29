#include "stdafx.h"
#include <gtest/gtest.h>

#include "STS.h"
#include "SubtitleTextFormats.h"

#include <fstream>
#include <iterator>
#include <string>
#include <thread>

namespace
{
    class InspectableSubtitle : public CSimpleTextSubtitle
    {
    public:
        size_t Count()
        {
            EnsureLegacyEventsLoaded();
            return m_entries.GetCount();
        }
        const STSEntry& Entry(size_t index) const { return m_entries[index]; }

        bool Read(const char* text)
        {
            return Open(reinterpret_cast<BYTE*>(const_cast<char*>(text)),
                        static_cast<int>(strlen(text)), DEFAULT_CHARSET, _T("format contract"));
        }
    };

    struct TemporarySubtitle
    {
        CStringW path;

        TemporarySubtitle()
        {
            wchar_t folder[MAX_PATH], temp[MAX_PATH];
            if (!GetTempPathW(MAX_PATH, folder) || !GetTempFileNameW(folder, L"xys", 0, temp))
                return;
            DeleteFileW(temp);
            path = CStringW(temp) + L".ass";
        }

        ~TemporarySubtitle()
        {
            if (!path.IsEmpty()) {
                DeleteFileW(path);
                DeleteFileW(path + L".style");
            }
        }

        std::string ReadBytes() const
        {
            std::ifstream file(path.GetString(), std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }
    };

    class SubtitleFormatContractTest : public testing::Test
    {
    protected:
        HRESULT com_;
        virtual void SetUp()
        {
            com_ = CoInitializeEx(NULL, COINIT_MULTITHREADED);
            ASSERT_TRUE(SUCCEEDED(com_) || com_ == RPC_E_CHANGED_MODE);
        }
        virtual void TearDown()
        {
            if (SUCCEEDED(com_)) CoUninitialize();
        }
    };

    TEST_F(SubtitleFormatContractTest, WebVTTTimestampPrecisionAndBounds)
    {
        int time = -1;
        EXPECT_TRUE(SubtitleTextFormats::ParseWebVTTTimestamp(L"00:01.250", time));
        EXPECT_EQ(1250, time);
        EXPECT_TRUE(SubtitleTextFormats::ParseWebVTTTimestamp(L"01:02:03.004", time));
        EXPECT_EQ(3723004, time);
        EXPECT_TRUE(SubtitleTextFormats::ParseWebVTTTimestamp(L"596:31:23.647", time));
        EXPECT_EQ(INT_MAX, time);
        const wchar_t* bad[] = { L"00:60.000", L"00:01.25", L"00:01,250", L"-1:00.000",
            L"00:01.000junk", L"00:60:00.000", L"596:31:23.648", L"99999999999:00:00.000",
            L"00::01.000", L":00:01.000", L"00:01:.000" };
        for (size_t i = 0; i < _countof(bad); ++i) {
            EXPECT_FALSE(SubtitleTextFormats::ParseWebVTTTimestamp(bad[i], time));
        }
    }

    TEST_F(SubtitleFormatContractTest, WebVTTBlocksIdentifiersAndFinalCue)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("\xef\xbb\xbfWEBVTT example\r\n\r\n"
            "NOTE comment\r\n00:08.000 --> 00:09.000\r\nhidden\r\n\r\n"
            "REGION\r\nid:zone\r\nwidth:30%\r\n\r\n"
            "arbitrary cue identifier\r\n00:01.250 --> 00:02.500\r\nfirst\r\nsecond\r\n\r\n"
            "another-identifier\r\n00:00:04.250 --> 00:00:05.750\r\nlast"));
        ASSERT_EQ(2u, sub.Count());
        EXPECT_EQ(1250, sub.Entry(0).start);
        EXPECT_EQ(2500, sub.Entry(0).end);
        EXPECT_STREQ(L"first\nsecond", sub.GetStrW(0).GetString());
        EXPECT_EQ(4250, sub.Entry(1).start);
        EXPECT_EQ(5750, sub.Entry(1).end);
        EXPECT_STREQ(L"last", sub.GetStrW(1).GetString());
        EXPECT_TRUE(sub.m_simple);
        EXPECT_FALSE(sub.m_ass_context.m_assloaded);
    }

    TEST_F(SubtitleFormatContractTest, WebVTTBlockKeywordsAreCaseSensitive)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\n"
            "Note 1\n00:01.000 --> 00:02.000\nRead the note.\n\n"
            "00:03.000 --> 00:04.000\nSecond cue.\n"));
        ASSERT_EQ(2u, sub.Count());
        EXPECT_EQ(1000, sub.Entry(0).start);
        EXPECT_EQ(2000, sub.Entry(0).end);
        EXPECT_STREQ(L"Read the note.", sub.GetStrW(0).GetString());
        EXPECT_STREQ(L"Second cue.", sub.GetStrW(1).GetString());

        ASSERT_TRUE(sub.Read("WEBVTT\n\n"
            "NOTE comment\n00:00.000 --> 00:01.000\nhidden\n\n"
            "style\n00:01.000 --> 00:02.000\nfirst\n\n"
            "Region\n00:02.000 --> 00:03.000\nsecond\n\n"
            "note\n00:03.000 --> 00:04.000\nthird\n"));
        ASSERT_EQ(3u, sub.Count());
        EXPECT_STREQ(L"first", sub.GetStrW(0).GetString());
        EXPECT_STREQ(L"second", sub.GetStrW(1).GetString());
        EXPECT_STREQ(L"third", sub.GetStrW(2).GetString());
    }

    TEST_F(SubtitleFormatContractTest, WebVTTInvalidCueDoesNotConsumeNextValidBlock)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\n"
            "00:03.000 --> 00:02.000\nreversed\n\n"
            "00:61.000 --> 00:62.000\nbad seconds\n\n"
            "596:31:23.648 --> 596:31:24.000\noverflow\n\n"
            "00:04.000 --> 00:05.000\nvalid\n\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"valid", sub.GetStrW(0).GetString());
        EXPECT_EQ(4000, sub.Entry(0).start);
    }

    TEST_F(SubtitleFormatContractTest, WebVTTEntitiesAndAnnotationsKeepVisibleText)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\n00:01.000 --> 00:02.000\n"
            "<v Alice><lang en>Hello &amp; &lt;world&gt;</lang></v> <00:01.500>end\n\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"Hello & <world> end", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, WebVTTDecodesReferencesOnceAndPreservesInvalidInput)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\n00:01.000 --> 00:02.000\n"
            "&quot;I&#39;m&apos; &#x1F600; &amp;#39; &#0; &#xD800; &#1114112; &unknown;\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"\"I'm' \U0001F600 &#39; &#0; &#xD800; &#1114112; &unknown;", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, NewFormatsKeepLiteralDialogueSeparateFromRendererTags)
    {
        for (const char* source : {
                "WEBVTT\n\n00:01.000 --> 00:02.000\n<b>{door slams}</b> &#123;\\b1} &lt;i&gt; \\N\n",
                "[00:01.00]{door slams} {\\b1} <i> \\N\n",
                "<tt><body><p begin='1s' end='2s'>{door slams} {\\b1} &lt;i&gt; \\N</p></body></tt>"}) {
            InspectableSubtitle sub;
            ASSERT_TRUE(sub.Read(source));
            ASSERT_EQ(1u, sub.Count());
            EXPECT_STREQ(L"{door slams} {\\b1} <i> \\N", sub.GetStrW(0).GetString());
        }
    }

    TEST_F(SubtitleFormatContractTest, TtmlSkipsMetadataAndDescriptionsInsideDialogue)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt xmlns:ttm='http://www.w3.org/ns/ttml#metadata'><body>"
            "<metadata><p begin='1s' end='2s'>hidden paragraph</p></metadata>"
            "<p begin='1s' end='2s'><metadata><ttm:desc>hidden</ttm:desc></metadata>"
            "Hello <span><ttm:desc begin='1s'>ignored</ttm:desc>world</span></p>"
            "</body></tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"Hello world", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, WebVTTPreservesOverlappingCueIntervals)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\n00:01.000 --> 00:03.000\nfirst\n\n"
            "00:02.000 --> 00:04.000\nsecond\n\n"));
        ASSERT_EQ(2u, sub.Count());
        const STSSegment* segment = sub.SearchSubs(2500, 25.0);
        ASSERT_TRUE(segment != NULL);
        EXPECT_EQ(2u, segment->subs.GetCount());
        EXPECT_EQ(3000, sub.Entry(0).end);
        EXPECT_EQ(2000, sub.Entry(1).start);
    }

    TEST_F(SubtitleFormatContractTest, WebVTTMalformedColorDoesNotAbortFile)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\nSTYLE\n"
            "::cue { color: rgb(9999999999999999999999999999,0,0); }\n\n"
            "00:01.000 --> 00:02.000\nvalid\n\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"valid", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, WebVTTStyleRulesAreCaseInsensitiveAndParseRgbColors)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\nSTYLE\n"
            "/* ::CUE { color: #000000; } */\n"
            "::CUE(.Red) { color: RGB( 0 , 128 , 255 ); }\n\n"
            "00:01.000 --> 00:02.000\n<c.Red>color</c>\n"));
        ASSERT_EQ(1u, sub.Count());
        CStringW raw = sub.GetStrW(0, true);
        raw.MakeLower();
        EXPECT_NE(-1, raw.Find(L"ff8000"));
        EXPECT_STREQ(L"color", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, WebVTTStyleResetBetweenFiles)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\nSTYLE\n::cue { color: #ff0000; }\n\n"
            "00:01.000 --> 00:02.000\nfirst\n\n"));
        ASSERT_EQ(1u, sub.Count());
        CStringW colored = sub.Entry(0).str;
        colored.MakeLower();
        EXPECT_NE(-1, colored.Find(L"0000ff"));
        ASSERT_TRUE(sub.Read("WEBVTT\n\n00:01.000 --> 00:02.000\nplain\n\n"));
        ASSERT_EQ(1u, sub.Count());
        CStringW plain = sub.Entry(0).str;
        plain.MakeLower();
        EXPECT_EQ(-1, plain.Find(L"0000ff"));
        EXPECT_STREQ(L"plain", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, LrcMultipleTimesSimultaneousLinesAndClearing)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("[ar:artist]\n[offset:+9000]\n"
            "[00:04.250][00:01.25]first\n"
            "[00:01.250]second\n[00:02.50]\n"));
        ASSERT_EQ(3u, sub.Count());
        EXPECT_EQ(1250, sub.Entry(0).start);
        EXPECT_EQ(2500, sub.Entry(0).end);
        EXPECT_EQ(1250, sub.Entry(1).start);
        EXPECT_EQ(2500, sub.Entry(1).end);
        EXPECT_EQ(4250, sub.Entry(2).start);
        EXPECT_EQ(14250, sub.Entry(2).end);
        EXPECT_STREQ(L"first", sub.GetStrW(0).GetString());
        EXPECT_STREQ(L"second", sub.GetStrW(1).GetString());
        EXPECT_STREQ(L"first", sub.GetStrW(2).GetString());
        const STSSegment* segment = sub.SearchSubs(3000, 25.0);
        EXPECT_TRUE(segment == NULL || segment->start > 3000 || segment->subs.IsEmpty());
    }

    TEST_F(SubtitleFormatContractTest, LrcFractionalDigitsAreDecimalSeconds)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("[00:01.5]one\n[00:02.05]two\n[00:03.005]three\n[00:04]four\n"));
        ASSERT_EQ(4u, sub.Count());
        EXPECT_EQ(1500, sub.Entry(0).start);
        EXPECT_EQ(2050, sub.Entry(1).start);
        EXPECT_EQ(3005, sub.Entry(2).start);
        EXPECT_EQ(4000, sub.Entry(3).start);
    }

    TEST_F(SubtitleFormatContractTest, EnhancedLyricsKeepWordsWithoutTimingMarkup)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("[0:01]<00:01.00>first <00:01.50>word <live>\n[0:03]next"));
        ASSERT_EQ(2u, sub.Count());
        EXPECT_EQ(1000, sub.Entry(0).start);
        EXPECT_EQ(3000, sub.Entry(0).end);
        EXPECT_STREQ(L"first word <live>", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, TtmlOffsetsFramesAndDurationLimit)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt frameRate=\"25\" subFrameRate=\"2\" tickRate=\"100\">"
            "<body><div><p begin=\"1250ms\" dur=\"25f\" end=\"4s\">first</p>"
            "<p begin=\"00:00:03:12.1\" dur=\"50t\">frames</p>"
            "<p begin=\"1m\" end=\"0.1h\">long</p>"
            "<p begin=\"00:00:01:25\" dur=\"1s\">invalid frame</p>"
            "<p begin=\"00:00:01:12.2\" dur=\"1s\">invalid subframe</p></div></body></tt>"));
        ASSERT_EQ(3u, sub.Count());
        EXPECT_EQ(1250, sub.Entry(0).start);
        EXPECT_EQ(2250, sub.Entry(0).end);
        EXPECT_EQ(3500, sub.Entry(1).start);
        EXPECT_EQ(4000, sub.Entry(1).end);
        EXPECT_EQ(60000, sub.Entry(2).start);
        EXPECT_EQ(360000, sub.Entry(2).end);
    }

    TEST_F(SubtitleFormatContractTest, LegacyLrcUsesTheSelectedCharset)
    {
        InspectableSubtitle sub;
        // 0x5c and 0x7b are trail bytes here, not a backslash and a brace.
        BYTE source[] = "[00:01.00]\xd6\xd0\xce\xc4\n[00:03.00]\x81\x5c\x81\x7b{end}";
        ASSERT_TRUE(sub.Open(source, sizeof(source) - 1, GB2312_CHARSET, _T("legacy LRC")));
        ASSERT_EQ(2u, sub.Count());
        EXPECT_STREQ(L"\u4e2d\u6587", sub.GetStrW(0).GetString());
        EXPECT_STREQ(L"\u4e57\u4e84{end}", sub.GetStrW(1).GetString());
        EXPECT_EQ(3000, sub.Entry(0).end);
    }

    TEST_F(SubtitleFormatContractTest, TtmlWhitespaceFollowsParagraphAndExplicitBreaks)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt><body><div>"
            "<p begin='1s' end='2s'><span>Hello</span> <span>world</span></p>"
            "<p begin='2s' end='3s'>Hello\n  world \t <br/>\n  next<span>!</span></p>"
            "<p begin='3s' end='4s'>a<span>  b </span> c&#160;d</p>"
            "</div></body></tt>"));
        ASSERT_EQ(3u, sub.Count());
        EXPECT_STREQ(L"Hello world", sub.GetStrW(0).GetString());
        EXPECT_STREQ(L"Hello world\nnext!", sub.GetStrW(1).GetString());
        EXPECT_STREQ(L"a b c\u00a0d", sub.GetStrW(2).GetString());
    }

    TEST_F(SubtitleFormatContractTest, TtmlInheritsAndResetsXmlSpace)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt xml:space='preserve'><body><div>"
            "<p begin='1s' dur='1s'>a  b\nc<span xml:space='default'>d   e</span></p>"
            "</div></body></tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"a  b\ncd e", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, TtmlPreservesOnlyExplicitLineEdgeSpaces)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt><body><div>"
            "<p begin='1s' dur='1s' xml:space='preserve'>  credit  </p>"
            "<p begin='2s' dur='1s'>  default  </p>"
            "<p begin='3s' dur='1s'><span xml:space='preserve'>  first  </span><br/>"
            "<span xml:space='preserve'> second </span></p>"
            "</div><div xml:space='preserve'>"
            "<p begin='4s' dur='1s'>  inherited  </p>"
            "<p begin='5s' dur='1s' xml:space='default'>  reset  </p>"
            "</div></body></tt>"));
        ASSERT_EQ(5u, sub.Count());
        EXPECT_STREQ(L"  credit  ", sub.GetStrW(0).GetString());
        EXPECT_STREQ(L"default", sub.GetStrW(1).GetString());
        EXPECT_STREQ(L"  first  \n second ", sub.GetStrW(2).GetString());
        EXPECT_STREQ(L"  inherited  ", sub.GetStrW(3).GetString());
        EXPECT_STREQ(L"reset", sub.GetStrW(4).GetString());
    }

    TEST_F(SubtitleFormatContractTest, TtmlPreservesParagraphEdgeBreaks)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt><body><div>"
            "<p begin='1s' dur='1s' xml:space='preserve'>\ncredit\n</p>"
            "<p begin='2s' dur='1s'>\ncredit\n</p>"
            "<p begin='3s' dur='1s'><br/>credit<br/></p>"
            "</div><div xml:space='preserve'>"
            "<p begin='4s' dur='1s'>\r\n  credit  \r\n\r\n</p>"
            "<p begin='5s' dur='1s' xml:space='default'>\nreset\n</p>"
            "</div></body></tt>"));
        ASSERT_EQ(5u, sub.Count());
        EXPECT_STREQ(L"\ncredit\n", sub.GetStrW(0).GetString());
        EXPECT_STREQ(L"credit", sub.GetStrW(1).GetString());
        EXPECT_STREQ(L"\ncredit\n", sub.GetStrW(2).GetString());
        EXPECT_STREQ(L"\n  credit  \n\n", sub.GetStrW(3).GetString());
        EXPECT_STREQ(L"reset", sub.GetStrW(4).GetString());
    }

    TEST_F(SubtitleFormatContractTest, TtmlMixedUnitsNamespacesAndLineBreaks)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<?xml version=\"1.0\"?><t:tt xmlns:t=\"http://www.w3.org/ns/ttml\">"
            "<t:body><t:div><t:p begin=\"1.25s\" end=\"00:00:02.500\">first<t:br/>"
            "<t:span>second &amp; third</t:span></t:p>"
            "<t:p begin=\"00:00:04.250\" dur=\"1.5s\">last</t:p></t:div></t:body></t:tt>"));
        ASSERT_EQ(2u, sub.Count());
        EXPECT_EQ(1250, sub.Entry(0).start);
        EXPECT_EQ(2500, sub.Entry(0).end);
        EXPECT_STREQ(L"first\nsecond & third", sub.GetStrW(0).GetString());
        EXPECT_EQ(4250, sub.Entry(1).start);
        EXPECT_EQ(5750, sub.Entry(1).end);
    }

    TEST_F(SubtitleFormatContractTest, TtmlExplicitAndDefaultTickRates)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\" "
            "xmlns:ttp=\"http://www.w3.org/ns/ttml#parameter\" ttp:tickRate=\"10000000\">"
            "<body><div><p begin=\"12500000t\" end=\"25000000t\">explicit</p></div></body></tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_EQ(1250, sub.Entry(0).start);
        EXPECT_EQ(2500, sub.Entry(0).end);
        ASSERT_TRUE(sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\">"
            "<body><div><p begin=\"1t\" dur=\"2t\">default</p></div></body></tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_EQ(1000, sub.Entry(0).start);
        EXPECT_EQ(3000, sub.Entry(0).end);
    }

    TEST_F(SubtitleFormatContractTest, TtmlPrefixedRootAndMetadataParagraph)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<t:tt xmlns:t=\"http://www.w3.org/ns/ttml\">"
            "<t:head><t:metadata><t:p begin=\"1s\" end=\"2s\">metadata</t:p></t:metadata></t:head>"
            "<t:body><t:div><t:p begin=\"1s\" end=\"2s\">visible</t:p></t:div></t:body></t:tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"visible", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, TtmlTickDefaultUsesDeclaredEffectiveFrameRate)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\" "
            "xmlns:ttp=\"http://www.w3.org/ns/ttml#parameter\" ttp:frameRate=\"30\" "
            "ttp:frameRateMultiplier=\"1000 1001\" ttp:subFrameRate=\"2\">"
            "<body><div><p begin=\"60t\" dur=\"120t\">tick</p></div></body></tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_EQ(1001, sub.Entry(0).start);
        EXPECT_EQ(3003, sub.Entry(0).end);
    }

    TEST_F(SubtitleFormatContractTest, TtmlRejectsBrokenXmlAndSkipsInvalidIntervals)
    {
        InspectableSubtitle sub;
        EXPECT_FALSE(sub.Read("<tt><body><div><p begin=\"1s\" end=\"2s\">broken</div></body></tt>"));
        EXPECT_EQ(0u, sub.Count());
        ASSERT_TRUE(sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\"><body><div>"
            "<p begin=\"2s\" end=\"1s\">reversed</p>"
            "<p begin=\"2147484s\" dur=\"1s\">overflow</p>"
            "<p begin=\"3s\" dur=\"1s\">valid</p></div></body></tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_EQ(3000, sub.Entry(0).start);
        EXPECT_EQ(4000, sub.Entry(0).end);
        EXPECT_STREQ(L"valid", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, TtmlUnsupportedParentTimingDoesNotBecomeAbsoluteCue)
    {
        InspectableSubtitle sub;
        sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\"><body><div begin=\"10s\">"
            "<p begin=\"1s\" end=\"2s\">relative</p></div></body></tt>");
        EXPECT_EQ(0u, sub.Count());
    }

    TEST_F(SubtitleFormatContractTest, TtmlRejectsNonFiniteAndOverflowedTimes)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\"><body><div>"
            "<p begin=\"1e0s\" end=\"2s\">exponent</p>"
            "<p begin=\"INFs\" dur=\"1s\">infinite</p>"
            "<p begin=\"5124095576030431:59:59\" dur=\"1s\">wrapped</p>"
            "<p begin=\"3s\" dur=\"1s\">valid</p></div></body></tt>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_EQ(3000, sub.Entry(0).start);
        EXPECT_STREQ(L"valid", sub.GetStrW(0).GetString());
        EXPECT_FALSE(sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\" "
            "xmlns:ttp=\"http://www.w3.org/ns/ttml#parameter\" ttp:tickRate=\"INF\">"
            "<body><div><p begin=\"1t\" dur=\"1s\">bad rate</p></div></body></tt>"));
    }

    TEST_F(SubtitleFormatContractTest, TtmlParsesOnWorkerThreadWithoutCallerCom)
    {
        bool ok = false;
        size_t count = 0;
        CStringW text;
        std::thread worker([&]() {
            InspectableSubtitle sub;
            ok = sub.Read("<tt xmlns=\"http://www.w3.org/ns/ttml\"><body><div>"
                "<p begin=\"1s\" end=\"2s\">worker</p></div></body></tt>");
            count = sub.Count();
            if (count) text = sub.GetStrW(0);
        });
        worker.join();
        EXPECT_TRUE(ok);
        EXPECT_EQ(1u, count);
        EXPECT_STREQ(L"worker", text.GetString());
    }

    TEST_F(SubtitleFormatContractTest, EmbeddedFontSectionReturnsFollowingHeader)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("[Fonts]\nfontname:\n[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,after font\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"after font", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, AssRejectsOverflowedDialogueTimes)
    {
        InspectableSubtitle sub;
        EXPECT_FALSE(sub.Read("[Script Info]\nScriptType: v4.00+\n[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,valid\n"
            "Dialogue: 0,99999999:00:00.00,0:00:02.00,Default,,0,0,0,,overflow\n"));
        EXPECT_EQ(0u, sub.Count());
    }

    TEST_F(SubtitleFormatContractTest, MemoryUsfPreservesXmlEncoding)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("<?xml version=\"1.0\" encoding=\"windows-1252\"?>\n"
            "<USFSubtitles><subtitles><subtitle start=\"00:00:01.000\" stop=\"00:00:02.000\">"
            "<text>caf\xe9</text></subtitle></subtitles></USFSubtitles>"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"caf\u00e9", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, MemoryOpenRejectsInvalidBuffers)
    {
        InspectableSubtitle sub;
        EXPECT_FALSE(sub.Open(static_cast<BYTE*>(nullptr), 4, DEFAULT_CHARSET, L"invalid"));
        EXPECT_FALSE(sub.Open(reinterpret_cast<BYTE*>(const_cast<char*>("x")), 0, DEFAULT_CHARSET, L"invalid"));
        EXPECT_FALSE(sub.Open(reinterpret_cast<BYTE*>(const_cast<char*>("x")), -1, DEFAULT_CHARSET, L"invalid"));
    }

    TEST_F(SubtitleFormatContractTest, ExistingSrtLyricsAreNotMistakenForLrc)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("1\n00:00:01,250 --> 00:00:02,500\n[00:30.000]literal lyric\n\n"
            "2\n00:00:04,250 --> 00:00:05,500\nordinary\n\n"));
        ASSERT_EQ(2u, sub.Count());
        EXPECT_EQ(1250, sub.Entry(0).start);
        EXPECT_EQ(2500, sub.Entry(0).end);
        EXPECT_STREQ(L"[00:30.000]literal lyric", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, ExistingSrtStillUsesNativeTextPath)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("1\n00:00:01,250 --> 00:00:02,500\n<b>original</b>\n\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_EQ(1250, sub.Entry(0).start);
        EXPECT_EQ(2500, sub.Entry(0).end);
        EXPECT_TRUE(sub.m_simple);
        EXPECT_FALSE(sub.m_ass_context.m_assloaded);
        EXPECT_STREQ(L"original", sub.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, AssExportKeepsSafeTrailingLiteralBraceForTextFormats)
    {
        for (const char* source : {
                "WEBVTT\n\n00:01.000 --> 00:02.000\n&#123;open\n",
                "[00:01.00]{open\n",
                "<tt><body><p begin='1s' end='2s'>{open</p></body></tt>"}) {
            SCOPED_TRACE(source);
            InspectableSubtitle sub;
            ASSERT_TRUE(sub.Read(source));
            TemporarySubtitle temp;
            ASSERT_FALSE(temp.path.IsEmpty());
            ASSERT_TRUE(sub.SaveAs(temp.path, EXTASS, -1, CTextFile::UTF8));
            InspectableSubtitle exported;
            ASSERT_TRUE(exported.Open(temp.path, DEFAULT_CHARSET));
            ASSERT_EQ(1u, exported.Count());
            EXPECT_STREQ(L"{open", exported.GetStrW(0, true).GetString());
            EXPECT_STREQ(L"{open", exported.GetStrW(0).GetString());
        }
    }

    TEST_F(SubtitleFormatContractTest, AssExportRejectsLiteralBracePairsBeforeTruncatingTarget)
    {
        for (const char* source : {
                "WEBVTT\n\n00:01.000 --> 00:02.000\n&#123;pair}\n",
                "[00:01.00]{pair}\n",
                "<tt><body><p begin='1s' end='2s'>{pair}</p></body></tt>"}) {
            SCOPED_TRACE(source);
            InspectableSubtitle sub;
            ASSERT_TRUE(sub.Read(source));
            TemporarySubtitle temp;
            ASSERT_FALSE(temp.path.IsEmpty());
            {
                std::ofstream sentinel(temp.path.GetString(), std::ios::binary | std::ios::trunc);
                sentinel << "keep";
            }
            EXPECT_FALSE(sub.SaveAs(temp.path, EXTASS, -1, CTextFile::UTF8));
            EXPECT_EQ(std::string("keep"), temp.ReadBytes());
        }
    }

    TEST_F(SubtitleFormatContractTest, AssExportProtectsLiteralAngleTags)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("[00:01.00]<b>literal</b>\n"));
        TemporarySubtitle temp;
        ASSERT_FALSE(temp.path.IsEmpty());
        ASSERT_TRUE(sub.SaveAs(temp.path, EXTASS, -1, CTextFile::UTF8));
        InspectableSubtitle exported;
        ASSERT_TRUE(exported.Open(temp.path, DEFAULT_CHARSET));
        ASSERT_EQ(1u, exported.Count());
        EXPECT_STREQ(L"<{}b>literal<{}/b>", exported.GetStrW(0, true).GetString());
        EXPECT_STREQ(L"<b>literal</b>", exported.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, AssExportRejectsLiteralBackslashControls)
    {
        for (const char* source : {
                "WEBVTT\n\n00:01.000 --> 00:02.000\n\\N\n",
                "[00:01.00]\\n\n",
                "<tt><body><p begin='1s' end='2s'>\\h</p></body></tt>",
                "WEBVTT\n\n00:01.000 --> 00:02.000\n<b>\\</b>\n"}) {
            SCOPED_TRACE(source);
            InspectableSubtitle sub;
            ASSERT_TRUE(sub.Read(source));
            TemporarySubtitle temp;
            ASSERT_FALSE(temp.path.IsEmpty());
            ASSERT_FALSE(sub.SaveAs(temp.path, EXTASS, -1, CTextFile::UTF8));
        }
    }

    TEST_F(SubtitleFormatContractTest, AssExportPreservesStyleAndLineBreakWithSafeLiterals)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\n00:01.000 --> 00:02.000\n"
            "<b>H&amp;\\b</b> {tail\nnext\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"H&\\b {tail\nnext", sub.GetStrW(0).GetString());
        TemporarySubtitle temp;
        ASSERT_FALSE(temp.path.IsEmpty());
        ASSERT_TRUE(sub.SaveAs(temp.path, EXTASS, -1, CTextFile::UTF8));
        InspectableSubtitle exported;
        ASSERT_TRUE(exported.Open(temp.path, DEFAULT_CHARSET));
        ASSERT_EQ(1u, exported.Count());
        EXPECT_STREQ(L"{\\b1}H&\\b{\\b} {tail\\Nnext", exported.GetStrW(0, true).GetString());
        EXPECT_STREQ(L"H&\\b {tail\nnext", exported.GetStrW(0).GetString());
    }

    TEST_F(SubtitleFormatContractTest, AssExportAllowsLiteralBackslashBeforeGeneratedLineBreak)
    {
        InspectableSubtitle sub;
        ASSERT_TRUE(sub.Read("WEBVTT\n\n00:01.000 --> 00:02.000\nfirst\\\nsecond\n"));
        ASSERT_EQ(1u, sub.Count());
        EXPECT_STREQ(L"first\\\nsecond", sub.GetStrW(0).GetString());
        TemporarySubtitle temp;
        ASSERT_FALSE(temp.path.IsEmpty());
        ASSERT_TRUE(sub.SaveAs(temp.path, EXTASS, -1, CTextFile::UTF8));
        InspectableSubtitle exported;
        ASSERT_TRUE(exported.Open(temp.path, DEFAULT_CHARSET));
        ASSERT_EQ(1u, exported.Count());
        EXPECT_STREQ(L"first\\\\Nsecond", exported.GetStrW(0, true).GetString());
        EXPECT_STREQ(L"first\\\nsecond", exported.GetStrW(0).GetString());
    }
}
