#include "stdafx.h"
#include "xy_sub_filter.h"
#include "DirectVobSubFilter.h"
#include "VSFilter.h"
#include "DirectVobSubPropPage.h"
#include "SubtitleInputPin2.h"
#include "../../../subtitles/xy_bitmap.h"
#include "../../../subtitles/hdmv_subtitle_provider.h"
#include "../../../SubPic/SimpleSubPicProviderImpl.h"
#include "../../../subpic/SimpleSubPicWrapper.h"
#include "../../../subpic/color_conv_table.h"
#include "../../../subtitles/LibassHinting.h"
#include "../../../subtitles/VsFilterCompatibility.h"

#include "CAutoTiming.h"
#include "xy_logger.h"

#include "moreuuids.h"
#include <Mfidl.h>
#include <evr.h>
#include <deque>
#include <thread>

#include "SubFrame.h"

#if ENABLE_XY_LOG_RENDERER_REQUEST
#  define TRACE_RENDERER_REQUEST(msg) XY_LOG_TRACE(msg)
#  define TRACE_RENDERER_REQUEST_TIMING(msg) XY_AUTO_TIMING(msg)
#else
#  define TRACE_RENDERER_REQUEST(msg)
#  define TRACE_RENDERER_REQUEST_TIMING(msg)
#endif

#if ENABLE_XY_LOG_TRACE_GRAPH
#  define XY_DUMP_GRAPH(graph,level) xy_logger::XyDumpGraph(graph,level)
#else
#  define XY_DUMP_GRAPH(graph,level)
#endif

using namespace DirectVobSubXyOptions;

const SubRenderOptionsImpl::OptionMap options[] = 
{
    {"name",           SubRenderOptionsImpl::OPTION_TYPE_STRING, STRING_NAME                 },
    {"version",        SubRenderOptionsImpl::OPTION_TYPE_STRING, STRING_VERSION              },
    {"yuvMatrix",      SubRenderOptionsImpl::OPTION_TYPE_STRING, STRING_YUV_MATRIX           },
    {"combineBitmaps", SubRenderOptionsImpl::OPTION_TYPE_BOOL,   BOOL_COMBINE_BITMAPS        },
    {"useDestAlpha",   SubRenderOptionsImpl::OPTION_TYPE_BOOL,   BOOL_SUB_FRAME_USE_DST_ALPHA},
    {"outputLevels",   SubRenderOptionsImpl::OPTION_TYPE_STRING, STRING_OUTPUT_LEVELS        },
    {"isMovable",      SubRenderOptionsImpl::OPTION_TYPE_BOOL,   BOOL_IS_MOVABLE             },
    {"isBitmap",       SubRenderOptionsImpl::OPTION_TYPE_BOOL,   BOOL_IS_BITMAP              },
    {0}
};

////////////////////////////////////////////////////////////////////////////
//
// Constructor
//

static void detect_style_changes(const STSStyle *before, const STSStyle *after, const wchar_t *name, std::vector<CStringA> &styles_overrides) {
    if (!after) return;
    CStringA prefix;
    if (name) {
        prefix = UTF16To8(name);
        prefix.AppendChar('.');
    }
    else prefix = "";
    const char *prefix_cstr = prefix.GetString();
    if (!before || before->fontName != after->fontName) {
        CStringA tmp;
        CStringA font_name_utf8 = UTF16To8(after->fontName);
        tmp.Format("%sFontName=%s", prefix_cstr, font_name_utf8.GetString());
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[0] != after->colors[0] || before->alpha[0] != after->alpha[0]) {
        CStringA tmp;
        tmp.Format("%sPrimaryColour=&H%8X", prefix_cstr, (after->alpha[0] << 24) | after->colors[0]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[1] != after->colors[1] || before->alpha[1] != after->alpha[1]) {
        CStringA tmp;
        tmp.Format("%sSecondaryColour=&H%8X", prefix_cstr, (after->alpha[1] << 24) | after->colors[1]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[2] != after->colors[2] || before->alpha[2] != after->alpha[2]) {
        CStringA tmp;
        tmp.Format("%sOutlineColour=&H%8X", prefix_cstr, (after->alpha[2] << 24) | after->colors[2]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->colors[3] != after->colors[3] || before->alpha[3] != after->alpha[3]) {
        CStringA tmp;
        tmp.Format("%sBackColour=&H%8X", prefix_cstr, (after->alpha[3] << 24) | after->colors[3]);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontSize != after->fontSize) {
        CStringA tmp;
        tmp.Format("%sFontSize=%f", prefix_cstr, after->fontSize);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontWeight != after->fontWeight) {
        CStringA tmp;
        tmp.Format("%sBold=%d", prefix_cstr, after->fontWeight);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fItalic != after->fItalic) {
        CStringA tmp;
        tmp.Format("%sItalic=%d", prefix_cstr, after->fItalic ? 1 : 0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fUnderline != after->fUnderline) {
        CStringA tmp;
        tmp.Format("%sUnderline=%d", prefix_cstr, after->fUnderline ? 1 : 0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fStrikeOut != after->fStrikeOut) {
        CStringA tmp;
        tmp.Format("%sStrikeOut=%d", prefix_cstr, after->fStrikeOut ? 1 : 0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontSpacing != after->fontSpacing) {
        CStringA tmp;
        tmp.Format("%sSpacing=%f", prefix_cstr, after->fontSpacing);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontAngleZ != after->fontAngleZ) {
        CStringA tmp;
        tmp.Format("%sAngle=%f", prefix_cstr, after->fontAngleZ);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->borderStyle != after->borderStyle) {
        CStringA tmp;
        tmp.Format("%sBorderStyle=%d", prefix_cstr, after->borderStyle ? 3 : 1);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->scrAlignment != after->scrAlignment) {
        int Alignment = ((after->scrAlignment - 1) % 3) + 1;  // horizontal alignment
        if (after->scrAlignment <= 3)
            Alignment |= VALIGN_SUB;
        else if (after->scrAlignment <= 6)
            Alignment |= VALIGN_CENTER;
        else
            Alignment |= VALIGN_TOP;
        CStringA tmp;
        tmp.Format("%sAlignment=%d", prefix_cstr, Alignment);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->marginRect != after->marginRect) {
        const CRect &r = after->marginRect.get();
        CStringA tmp1, tmp2, tmp3;
        tmp1.Format("%sMarginL=%ld", prefix_cstr, r.left);
        tmp2.Format("%sMarginR=%ld", prefix_cstr, r.right);
        tmp3.Format("%sMarginV=%ld", prefix_cstr, r.bottom); // may not equal to r.top
        styles_overrides.push_back(std::move(tmp1));
        styles_overrides.push_back(std::move(tmp2));
        styles_overrides.push_back(std::move(tmp3));
    }
    if (!before || before->charSet != after->charSet) {
        CStringA tmp;
        tmp.Format("%sEncoding=%d", prefix_cstr, after->charSet);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontScaleX != after->fontScaleX) {
        CStringA tmp;
        tmp.Format("%sScaleX=%f", prefix_cstr, after->fontScaleX / 100.0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fontScaleY != after->fontScaleY) {
        CStringA tmp;
        tmp.Format("%sScaleY=%f", prefix_cstr, after->fontScaleY / 100.0);
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->outlineWidthX != after->outlineWidthX) {
        CStringA tmp;
        tmp.Format("%sOutline=%f", prefix_cstr, after->outlineWidthX); // equal to outlineWidthY
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->shadowDepthX != after->shadowDepthX) {
        CStringA tmp;
        tmp.Format("%sShadow=%f", prefix_cstr, after->shadowDepthX); // equal to shadowDepthY
        styles_overrides.push_back(std::move(tmp));
    }
    if (!before || before->fGaussianBlur != after->fGaussianBlur) {
        CStringA tmp;
        tmp.Format("%sBlur=%f", prefix_cstr, after->fGaussianBlur); // maybe not equal to fBlur
        styles_overrides.push_back(std::move(tmp));
    }
}

XySubFilter::XySubFilter( LPUNKNOWN punk, 
    HRESULT* phr, const GUID& clsid /*= __uuidof(XySubFilter)*/ )
    : CBaseFilter(NAME("XySubFilter"), punk, &m_csFilter, clsid)
    , CDVS4XySubFilter(XyVobFilterOptions, &m_csFilter)
    , SubRenderOptionsImpl(::options, this)
    , m_curSubStream(NULL)
    , m_not_first_pause(false)
    , m_hSystrayThread(0)
    , m_context_id(0)
    , m_last_requested(-1)
    , m_segment_start(0)
    , m_playback_rate(1.0)
    , m_external_subtitle(false)
    , m_paused_stream_time(0)
    , m_workaround_mpc_hc(false)
    , m_disconnect_entered(false)
{
    AFX_MANAGE_STATE(AfxGetStaticModuleState());

    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    m_xy_str_opt[STRING_NAME] = L"XySubFilter with libass";
    m_xy_str_opt[STRING_OUTPUT_LEVELS] = L"PC";
    m_filter_info_string = m_xy_str_opt[STRING_NAME];

#ifdef SUBTITLE_FRAME_DUMP_FILE
    CString dump_subtitle_frame= theApp.GetProfileString(ResStr(IDS_R_GENERAL), _T("dump_subtitle_frame_start_time"),_T("00:00:00,000"));
    m_dump_subtitle_frame_start_rt = StringToReftime(dump_subtitle_frame);
    dump_subtitle_frame = theApp.GetProfileString(ResStr(IDS_R_GENERAL), _T("dump_subtitle_frame_end_time"),_T("00:00:00,000"));
    m_dump_subtitle_frame_end_rt = StringToReftime(dump_subtitle_frame);

    m_dump_subtitle_frame_to_txt        = !!theApp.GetProfileInt(ResStr(IDS_R_GENERAL), _T("dump_subtitle_frame_to_txt"       ),1);
    m_dump_subtitle_frame_alpha_channel = !!theApp.GetProfileInt(ResStr(IDS_R_GENERAL), _T("dump_subtitle_frame_alpha_channel"),1);
    m_dump_subtitle_frame_rgb_bmp       = !!theApp.GetProfileInt(ResStr(IDS_R_GENERAL), _T("dump_subtitle_frame_rgb_bmp"    ),1);

    m_dump_subtitle_frame_background_color = 0x00ffff;
    dump_subtitle_frame = theApp.GetProfileString(ResStr(IDS_R_GENERAL), _T("dump_subtitle_frame_background_color"),_T("00ffff"));
    dump_subtitle_frame.MakeLower().Trim(_T("&h")).TrimLeft(_T("0x"));
    dump_subtitle_frame = _T("0x") + dump_subtitle_frame;
    _stscanf(dump_subtitle_frame.GetString(), _T("%x"), &m_dump_subtitle_frame_background_color);
#endif

    theApp.WriteProfileString(ResStr(IDS_R_DEFTEXTPATHES), _T("Hint"), _T("The first three are fixed, but you can add more up to ten entries."));

    CString tmp;
    tmp.Format(ResStr(IDS_RP_PATH), 0);
    theApp.WriteProfileString(ResStr(IDS_R_DEFTEXTPATHES), tmp, _T("."));
    tmp.Format(ResStr(IDS_RP_PATH), 1);
    theApp.WriteProfileString(ResStr(IDS_R_DEFTEXTPATHES), tmp, _T(".\\subtitles"));
    tmp.Format(ResStr(IDS_RP_PATH), 2);
    theApp.WriteProfileString(ResStr(IDS_R_DEFTEXTPATHES), tmp, _T(".\\subs"));

    m_fLoading = true;

    m_video_yuv_matrix_decided_by_sub = ColorConvTable::NONE;
    m_video_yuv_range_decided_by_sub = ColorConvTable::RANGE_NONE;

    m_csri_loader = std::make_shared<CSRI_Loader>();
    ConfigureCsriRenderer(m_xy_str_opt[STRING_CSRI_LIB_PATH]);

    auto pin = DEBUG_NEW SubtitleInputPin2(this, m_pLock, &m_csFilter, phr);
    pin->m_render_backend = NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]);
    pin->m_text_renderer_mode = NormalizeTextRendererMode(m_xy_int_opt[INT_TEXT_RENDERER_MODE]);
    pin->m_vsfilter_compatibility_mode = NormalizeVsFilterCompatibilityMode(m_xy_int_opt[INT_VSFILTER_COMPATIBILITY_MODE]);
    pin->m_libass_options = GetLibassRenderOptions();
    pin->m_csri_loader = m_csri_loader;
    m_pSubtitleInputPin.Add(pin);
    ASSERT(SUCCEEDED(*phr));
    if(phr && FAILED(*phr)) return;

    m_tbid.WndCreatedEvent.Create(0, FALSE, FALSE, 0);
    m_tbid.hSystrayWnd = NULL;
    m_tbid.graph = NULL;
    m_tbid.fRunOnce = false;
    m_tbid.fShowIcon = true;
    m_tbid.get_backend = [&]() {
        auto backend = NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]);
        m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND] = static_cast<int>(backend);
        return backend;
    };
    m_tbid.get_actual_backend = [&]() {
        return GetActualSubtitleRenderBackend();
    };
    m_tbid.set_backend = [&](SubtitleRenderBackend backend) {
        XySetInt(INT_SUBTITLE_RENDER_BACKEND, static_cast<int>(NormalizeBackend(static_cast<int>(backend))));
    };

    CacheManager::GetPathDataMruCache()->SetMaxItemNum(m_xy_int_opt[INT_PATH_DATA_CACHE_MAX_ITEM_NUM]);
    CacheManager::GetScanLineData2MruCache()->SetMaxItemNum(m_xy_int_opt[INT_SCAN_LINE_DATA_CACHE_MAX_ITEM_NUM]);
    CacheManager::GetOverlayNoBlurMruCache()->SetMaxItemNum(m_xy_int_opt[INT_OVERLAY_NO_BLUR_CACHE_MAX_ITEM_NUM]);
    CacheManager::GetOverlayMruCache()->SetMaxItemNum(m_xy_int_opt[INT_OVERLAY_CACHE_MAX_ITEM_NUM]);

    XyFwGroupedDrawItemsHashKey::GetCacher()->SetMaxItemNum(m_xy_int_opt[INT_BITMAP_MRU_CACHE_ITEM_NUM]);
    CacheManager::GetBitmapMruCache()->SetMaxItemNum(m_xy_int_opt[INT_BITMAP_MRU_CACHE_ITEM_NUM]);

    CacheManager::GetClipperAlphaMaskMruCache()->SetMaxItemNum(m_xy_int_opt[INT_CLIPPER_MRU_CACHE_ITEM_NUM]);
    CacheManager::GetTextInfoCache()->SetMaxItemNum(m_xy_int_opt[INT_TEXT_INFO_CACHE_ITEM_NUM]);
    CacheManager::GetAssTagListMruCache()->SetMaxItemNum(m_xy_int_opt[INT_ASS_TAG_LIST_CACHE_ITEM_NUM]);

    std::size_t max_size = m_xy_int_opt[INT_MAX_CACHE_SIZE_MB] >= 0 ?
        m_xy_int_opt[INT_MAX_CACHE_SIZE_MB] : m_xy_int_opt[INT_AUTO_MAX_CACHE_SIZE_MB];
    max_size = max_size < (SIZE_MAX>>20) ? (max_size<<20) : SIZE_MAX;
    CRenderedTextSubtitle::SetMaxCacheSize(max_size);
    SubpixelPositionControler::GetGlobalControler().SetSubpixelLevel( static_cast<SubpixelPositionControler::SUBPIXEL_LEVEL>(m_xy_int_opt[INT_SUBPIXEL_POS_LEVEL]) );

    m_frd.ThreadStartedEvent.Create(0, FALSE, FALSE, 0);
    m_frd.EndThreadEvent.Create(0, FALSE, FALSE, 0);
    m_frd.RefreshEvent.Create(0, FALSE, FALSE, 0);
    CAMThread::Create();

    WaitForSingleObject(m_frd.ThreadStartedEvent, INFINITE);
}

XySubFilter::~XySubFilter()
{
    StopDelivery();
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    m_frd.EndThreadEvent.Set();
    CAMThread::Close();

    for(unsigned i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
        delete m_pSubtitleInputPin[i];

    m_sub_provider = NULL;
    ::DeleteSystray(&m_hSystrayThread, &m_tbid);
    m_csri_loader->unload();

    _ASSERTE(_CrtCheckMemory());
}

STDMETHODIMP XySubFilter::NonDelegatingQueryInterface(REFIID riid, void** ppv)
{
    CheckPointer(ppv, E_POINTER);

    return
        QI(IDirectVobSub)
        QI(IDirectVobSub2)
        QI(IXyOptions)
        QI(IFilterVersion)
        QI(ISpecifyPropertyPages)
        QI(IAMStreamSelect)
        QI(ISubRenderProvider)
        QI(ISubRenderFrame)
        QI(IXySubFilterGraphMutex)
        (riid==__uuidof(ISubRenderOptions)) ? GetInterface((ISubRenderProvider*)this, ppv) :
        __super::NonDelegatingQueryInterface(riid, ppv);
}

//
// CBaseFilter
//
CBasePin* XySubFilter::GetPin(int n)
{
    CAutoLock cAutoLock(&m_csFilter);
    if (m_workaround_mpc_hc)
        return NULL;

    if(n >= 0 && n < (int)m_pSubtitleInputPin.GetCount())
        return m_pSubtitleInputPin[n];

    return NULL;
}

int XySubFilter::GetPinCount()
{
    CAutoLock cAutoLock(&m_csFilter);
    if (m_workaround_mpc_hc)
        return 0;

    return m_pSubtitleInputPin.GetCount();
}

STDMETHODIMP XySubFilter::JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName)
{
    if (!pGraph) Disconnect();
    CAutoLock cAutoLock(&m_csFilter);
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this)<<" pGraph:"<<(void*)pGraph);
    HRESULT hr = NOERROR;
    if(pGraph)
    {
        bool found_vsfilter = false;
        BeginEnumFilters(pGraph, pEF, pBF)
        {
            if(pBF != (IBaseFilter*)this)
            {
                if (CComQIPtr<IXySubFilterGraphMutex>(pBF))
                {
                    return E_FAIL;
                }
                CLSID clsid;
                pBF->GetClassID(&clsid);
                if (clsid==__uuidof(CDirectVobSubFilter) || clsid==__uuidof(CDirectVobSubFilter2))
                {
                    XY_LOG_INFO("I see VSFilter");
                    if (!m_xy_bool_opt[BOOL_GET_RID_OF_VSFILTER])
                    {
                        XY_LOG_INFO("We do NOT want to get rid of VSFilter");
                        return E_FAIL;
                    }
                    found_vsfilter = true;
                }
            }
        }
        EndEnumFilters;

        bool under_mpc_hc = (theApp.m_AppName.MakeLower().Find(_T("mpc-hc"), 0)==0);
        if (under_mpc_hc)
        {
            bool found_sub_pin = false;
            bool accept_embedded = m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL]==LOADLEVEL_ALWAYS ||
                (m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL]!=LOADLEVEL_DISABLED && m_xy_bool_opt[BOOL_LOAD_SETTINGS_EMBEDDED]);
            CComPtr<IBaseFilter> pBF;
            if (accept_embedded)
            {
                for (int i=0, n=m_known_source_filters_guid.GetCount();i<n;i++)
                {
                    if (pBF = FindFilter(m_known_source_filters_guid[i], pGraph))
                    {
                        break;
                    }
                }
                BeginEnumPins(pBF, pEP, pPin)
                {
                    BeginEnumMediaTypes(pPin, pEM, pmt)
                    {
                        if(pmt->majortype == MEDIATYPE_Text || pmt->majortype == MEDIATYPE_Subtitle)
                        {
                            found_sub_pin = true;
                            break;
                        }
                    }
                    EndEnumMediaTypes(pmt);
                    if(found_sub_pin) break;
                }
                EndEnumPins
            }
            if (!found_sub_pin) {
                m_workaround_mpc_hc = true;
            }
        }
        hr = __super::JoinFilterGraph(pGraph, pName);
        if (FAILED(hr))
        {
            XY_LOG_ERROR("Failed to join filter graph");
            return hr;
        }
        if (found_vsfilter && m_xy_bool_opt[BOOL_GET_RID_OF_VSFILTER])
        {
            hr = GetRidOfVSFilter();
            if (FAILED(hr))
            {
                XY_LOG_FATAL("Failed to get rid of VSFilter");
                return E_FAIL;
            }
        }
        LoadExternalSubtitle(pGraph);
        return hr;
    }
    else
    {
        ::DeleteSystray(&m_hSystrayThread, &m_tbid);
        m_workaround_mpc_hc   = false;
        m_not_first_pause     = false;

        return __super::JoinFilterGraph(pGraph, pName);
    }
    return E_FAIL;
}

STDMETHODIMP XySubFilter::QueryFilterInfo( FILTER_INFO* pInfo )
{
    CheckPointer(pInfo, E_POINTER);
    ValidateReadWritePtr(pInfo, sizeof(FILTER_INFO));

    CAutoLock cAutoLock(&m_csFilter);
    HRESULT hr = __super::QueryFilterInfo(pInfo);
    if (SUCCEEDED(hr))
    {
        wcscpy_s(pInfo->achName, countof(pInfo->achName)-1, m_filter_info_string.GetString());
    }
    return hr;
}

STDMETHODIMP XySubFilter::Run(REFERENCE_TIME tStart)
{
    HRESULT hr = CBaseFilter::Run(tStart);
    // On a plain resume stream time continues from where it paused; after a seek
    // or rate change, even one done while paused, it restarts from zero.
    CRefTime now;
    if (SUCCEEDED(hr) && SUCCEEDED(StreamTime(now)) && (now <= 0 || now < m_paused_stream_time - 1000000))
        UpdateSegment();
    return hr;
}

STDMETHODIMP XySubFilter::Pause()
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    // Players stop the graph to seek or change the rate; frames are requested
    // before Run, so pick up the new segment here.
    CRefTime now;
    if (m_State == State_Stopped)
        UpdateSegment();
    else if (m_State == State_Running && SUCCEEDED(StreamTime(now)))
        m_paused_stream_time = now;
    HRESULT hr = NOERROR;
    CAutoLock lck(&m_csFilter);
    if (!m_not_first_pause)
    {
        m_not_first_pause = true;
        if (m_pSubStreams.GetCount()>0 || m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL]==LOADLEVEL_ALWAYS)
        {
            hr = FindAndConnectConsumer(m_pGraph);
            if (FAILED(hr) || !m_consumer)
            {
                m_filter_info_string.Format(L"%s (=> !!!)", m_xy_str_opt[STRING_NAME].GetString());
                XY_LOG_ERROR("Failed when find and connect consumer");
            }
        }
        if (SUCCEEDED(hr))
        {
            hr = StartStreaming();
            if (FAILED(hr))
            {
                XY_LOG_ERROR("Failed to StartStreaming."<<XY_LOG_VAR_2_STR(hr));
                return hr;
            }
        }
    }
    return CBaseFilter::Pause();
}

// Only valid while stream time is zero, i.e. at the start of a segment.
void XySubFilter::UpdateSegment()
{
    // Query the graph without holding m_csFilter: it may call into the renderer,
    // whose threads take m_csFilter in RequestFrame.
    CComQIPtr<IMediaSeeking> seeking = m_pGraph;
    LONGLONG pos;
    double rate;
    if (!seeking || FAILED(seeking->GetRate(&rate)) || rate <= 0 || FAILED(seeking->GetCurrentPosition(&pos)))
        return;
    CAutoLock lock(&m_csFilter);
    m_segment_start = pos;
    m_playback_rate = rate;
    m_paused_stream_time = 0;
}

//
// XyOptionsImpl
//

void XySubFilter::UpdateLibassRenderOptions()
{
    const LibassRenderOptions options = NormalizeLibassOptionsInPlace();

    for(int i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
        m_pSubtitleInputPin[i]->m_libass_options = options;
    POSITION pos = m_pSubStreams.GetHeadPosition();
    while(pos)
    {
        CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
        auto rts = dynamic_cast<CRenderedTextSubtitle*>(pSubStream.p);
        if (rts) {
            rts->SetLibassRenderOptions(options);
        }
    }
}

HRESULT XySubFilter::OnOptionChanged( unsigned field )
{
    HRESULT hr = DirectVobSubImpl::OnOptionChanged(field);
    if (FAILED(hr))
    {
        return hr;
    }
    switch(field)
    {
    case SIZE_ASS_PLAY_RESOLUTION:
    case SIZE_USER_SPECIFIED_LAYOUT_SIZE:
    case DOUBLE_FPS:
    case BOOL_SUB_FRAME_USE_DST_ALPHA:
        m_context_id++;
        InvalidateSubtitle();
        break;
    case STRING_FILE_NAME:
        if (!Open())
        {
            m_xy_str_opt[STRING_FILE_NAME].Empty();
            hr = E_FAIL;
            break;
        }
        if (!m_consumer && !m_fLoading)
        {
            if (FAILED(FindAndConnectConsumer(m_pGraph)))
            {
                XY_LOG_INFO("Failed when find and connect consumer");
            }
        }
        m_context_id++;
        break;
    case STRING_CSRI_LIB_PATH:
        {
            CAutoLock cAutolock(&m_csFilter);
            CStringW normalized(m_xy_str_opt[STRING_CSRI_LIB_PATH]);
            normalized.Trim();
            if (m_csri_loader && m_csri_loader->is_loaded()
                    && normalized.CompareNoCase(m_loaded_csri_lib_path) == 0) {
                break;
            }

            // CSRI instances contain C++ objects and function pointers owned by
            // the renderer DLL. Destroy every instance before replacing it.
            for (POSITION pos = m_pSubStreams.GetHeadPosition(); pos;)
            {
                CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
                auto rts = dynamic_cast<CRenderedTextSubtitle *>(pSubStream.p);
                if (rts) {
                    rts->m_csri_context.csri_unload();
                }
            }

            hr = ConfigureCsriRenderer(normalized);
            if (SUCCEEDED(hr) && m_csri_loader->is_loaded()) {
                for (POSITION pos = m_pSubStreams.GetHeadPosition(); pos;)
                {
                    CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
                    auto rts = dynamic_cast<CRenderedTextSubtitle *>(pSubStream.p);
                    if (!rts) {
                        continue;
                    }

                    rts->m_csri_context.m_loader = m_csri_loader;
                    if (rts->m_csri_context.has_memory_source()) {
                        if (!rts->m_csri_context.csri_reload_memory()) {
                            XY_LOG_WARN(L"Failed to reopen embedded CSRI subtitle '" << rts->m_name.GetString() << L"'");
                        }
                        continue;
                    }

                    const CStringW ext = PathFindExtensionW(rts->m_path);
                    if (ext.CompareNoCase(L".ass") == 0 || ext.CompareNoCase(L".ssa") == 0) {
                        if (!rts->m_csri_context.csri_load_file(rts->m_path)) {
                            XY_LOG_WARN(L"Failed to reopen CSRI subtitle '" << rts->m_name.GetString()
                                << L"' from '" << rts->m_path.GetString() << L"'");
                        }
                    }
                }
            }

            m_context_id++;
            InvalidateSubtitle();
        }
        break;
    case BOOL_OVERRIDE_PLACEMENT:
    case SIZE_PLACEMENT_PERC:
    case BOOL_FORCE_DEFAULT_STYLE:
        m_context_id++;
        UpdateSubtitle(false);
        break;
    case BOOL_HIDE_SUBTITLES:
        UpdateSubtitle(false);
        break;
    case BOOL_VOBSUBSETTINGS_BUFFER:
    case BOOL_VOBSUBSETTINGS_ONLY_SHOW_FORCED_SUBS:
    case BOOL_VOBSUBSETTINGS_POLYGONIZE:
    case BIN2_TEXT_SETTINGS:
    case BIN2_SUBTITLE_TIMING:
        m_context_id++;
        if (m_last_requested!=-1)
        {
            XY_LOG_WARN("Some subtitle frames are cached already!");
            m_last_requested = -1;
        }
        InvalidateSubtitle();
        break;
    case INT_RGB_OUTPUT_TV_LEVEL:
    case INT_COLOR_SPACE:
    case INT_YUV_RANGE:
        UpdateSubtitle(false);
        m_context_id++;
        break;
    case INT_OVERLAY_CACHE_MAX_ITEM_NUM:
        CacheManager::GetOverlayMruCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_SCAN_LINE_DATA_CACHE_MAX_ITEM_NUM:
        CacheManager::GetScanLineData2MruCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_PATH_DATA_CACHE_MAX_ITEM_NUM:
        CacheManager::GetPathDataMruCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_OVERLAY_NO_BLUR_CACHE_MAX_ITEM_NUM:
        CacheManager::GetOverlayNoBlurMruCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_BITMAP_MRU_CACHE_ITEM_NUM:
        CacheManager::GetBitmapMruCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_CLIPPER_MRU_CACHE_ITEM_NUM:
        CacheManager::GetClipperAlphaMaskMruCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_TEXT_INFO_CACHE_ITEM_NUM:
        CacheManager::GetTextInfoCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_ASS_TAG_LIST_CACHE_ITEM_NUM:
        CacheManager::GetAssTagListMruCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_SUBPIXEL_VARIANCE_CACHE_ITEM_NUM:
        CacheManager::GetSubpixelVarianceCache()->SetMaxItemNum(m_xy_int_opt[field]);
        break;
    case INT_MAX_CACHE_SIZE_MB:
        {
            std::size_t max_size = m_xy_int_opt[INT_MAX_CACHE_SIZE_MB] >= 0 ?
                                   m_xy_int_opt[INT_MAX_CACHE_SIZE_MB] : m_xy_int_opt[INT_AUTO_MAX_CACHE_SIZE_MB];
            max_size = max_size < (SIZE_MAX>>20) ? (max_size<<20) : SIZE_MAX;
            CRenderedTextSubtitle::SetMaxCacheSize(max_size);
        }
        break;
    case INT_SUBPIXEL_POS_LEVEL:
        SubpixelPositionControler::GetGlobalControler().SetSubpixelLevel( static_cast<SubpixelPositionControler::SUBPIXEL_LEVEL>(m_xy_int_opt[field]) );
        m_context_id++;
        break;
    case INT_LAYOUT_SIZE_OPT:
        m_context_id++;
        InvalidateSubtitle();
        break;
    case INT_MAX_BITMAP_COUNT2:
        hr = E_INVALIDARG;
        break;
    case INT_SELECTED_LANGUAGE:
    case BIN2_CUR_STYLES:
        UpdateSubtitle(false);
        m_context_id++;
        break;
    case INT_SUBTITLE_RENDER_BACKEND:
    {
        const auto backend = NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]);
        m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND] = static_cast<int>(backend);
        for(int i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
            m_pSubtitleInputPin[i]->m_render_backend = backend;
        POSITION pos = m_pSubStreams.GetHeadPosition();
        while(pos)
        {
            CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
            auto rts = dynamic_cast<CRenderedTextSubtitle*>(pSubStream.p);
            if (rts) {
                rts->m_render_backend = backend;
            }
        }
        m_context_id++;
        InvalidateSubtitle();
        break;
    }
    case INT_TEXT_RENDERER_MODE:
    {
        const auto mode = NormalizeTextRendererMode(m_xy_int_opt[INT_TEXT_RENDERER_MODE]);
        m_xy_int_opt[INT_TEXT_RENDERER_MODE] = static_cast<int>(mode);
        for(int i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
            m_pSubtitleInputPin[i]->m_text_renderer_mode = mode;
        POSITION pos = m_pSubStreams.GetHeadPosition();
        while(pos)
        {
            CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
            auto rts = dynamic_cast<CRenderedTextSubtitle*>(pSubStream.p);
            if (rts) {
                rts->SetTextRendererMode(mode);
            }
        }
        m_context_id++;
        InvalidateSubtitle();
        break;
    }
    case INT_VSFILTER_COMPATIBILITY_MODE:
    {
        const auto mode = NormalizeVsFilterCompatibilityMode(m_xy_int_opt[INT_VSFILTER_COMPATIBILITY_MODE]);
        m_xy_int_opt[INT_VSFILTER_COMPATIBILITY_MODE] = static_cast<int>(mode);
        for(int i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
            m_pSubtitleInputPin[i]->m_vsfilter_compatibility_mode = mode;
        POSITION pos = m_pSubStreams.GetHeadPosition();
        while(pos)
        {
            CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
            auto rts = dynamic_cast<CRenderedTextSubtitle*>(pSubStream.p);
            if (rts) {
                rts->SetVsFilterCompatibilityMode(mode);
            }
        }
        m_context_id++;
        InvalidateSubtitle();
        break;
    }
    case INT_LIBASS_HINTING_MODE:
    case DOUBLE_LIBASS_FONT_SCALE:
    case DOUBLE_LIBASS_LINE_SPACING:
    case DOUBLE_LIBASS_LINE_POSITION:
    case INT_LIBASS_SHAPER:
    case INT_LIBASS_STYLE_OVERRIDE:
    case BOOL_LIBASS_SCALE_SIGNS:
    case BOOL_LIBASS_JUSTIFY:
    case STRING_LIBASS_STYLE_OVERRIDES:
    case STRING_LIBASS_STYLES_FILE:
    case STRING_LIBASS_FONTS_DIR:
    case BOOL_LIBASS_USE_EMBEDDED_FONTS:
    case DOUBLE_LIBASS_PRUNE_DELAY:
    case INT_LIBASS_GLYPH_CACHE_LIMIT:
    case INT_LIBASS_BITMAP_CACHE_MAX_SIZE:
        UpdateLibassRenderOptions();
        m_context_id++;
        InvalidateSubtitle();
        break;
    }

    return hr;
}

HRESULT XySubFilter::DoGetField( unsigned field, void *value )
{
    HRESULT hr = NOERROR;
    switch(field)
    {
    case STRING_NAME:
    case STRING_VERSION:
        //they're read only, no need to lock
        hr = XyOptionsImpl::DoGetField(field, value);
        break;
    case STRING_YUV_MATRIX:
    case STRING_OUTPUT_LEVELS:
    case BOOL_COMBINE_BITMAPS:
    case BOOL_IS_MOVABLE:
    case BOOL_IS_BITMAP:
    case BOOL_SUB_FRAME_USE_DST_ALPHA:
        {
            CAutoLock cAutolock(&m_csProviderFields);//do NOT hold m_csSubLock so that it is faster
            hr = XyOptionsImpl::DoGetField(field, value);
        }
        break;
    case INT_LANGUAGE_COUNT:
        {
            CAutoLock cAutoLock(&m_csFilter);
            UpdateLanguageCount();
            hr = DirectVobSubImpl::DoGetField(field, value);
        }
        break;
    case INT_MAX_BITMAP_COUNT2:
        {
            CAutoLock cAutoLock(&m_csFilter);
            if (m_xy_bool_opt[BOOL_COMBINE_BITMAPS])
            {
                *(int*)value = 1;
            }
            else
            {
                *(int*)value = m_xy_int_opt[INT_MAX_BITMAP_COUNT];
            }
        }
        break;
    case INT_CUR_STYLES_COUNT:
        {
            CAutoLock cAutoLock(&m_csFilter);
            if (dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream)!=NULL)
            {
                hr = S_OK;
                CRenderedTextSubtitle * rts = dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream);
                *(int*)value = rts->m_styles.GetCount();
            }
            else
            {
                hr = S_FALSE;
                *(int*)value = 0;
            }
        }
        break;
    case INT_ACTUAL_SUBTITLE_RENDER_BACKEND:
        *(int*)value = static_cast<int>(GetActualSubtitleRenderBackend());
        break;
    default:
        hr = DirectVobSubImpl::DoGetField(field, value);
        break;
    }
    return hr;
}

SubtitleRenderBackend XySubFilter::GetActualSubtitleRenderBackend()
{
    CAutoLock cAutoLock(&m_csFilter);

    const auto configured_backend = NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]);
    auto rts = dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream);
    if (!rts) {
        return SUBTITLE_RENDER_BACKEND_VSFILTER;
    }

    if (configured_backend == SUBTITLE_RENDER_BACKEND_CSRI && rts->m_csri_context.m_csri_loaded) {
        return SUBTITLE_RENDER_BACKEND_CSRI;
    }
    if (configured_backend == SUBTITLE_RENDER_BACKEND_LIBASS && rts->m_ass_context.m_assloaded) {
        return SUBTITLE_RENDER_BACKEND_LIBASS;
    }

    return SUBTITLE_RENDER_BACKEND_VSFILTER;
}

//
// IXyOptions
//

STDMETHODIMP XySubFilter::XyGetString( unsigned field, LPWSTR *value, int *chars )
{
    switch(field)
    {
    case STRING_CONNECTED_CONSUMER:
        {
            CAutoLock cAutoLock(&m_csConsumer);
            if (m_consumer)
            {
                return m_consumer->GetString("name", value, chars);
            }
        }

        break;
    case STRING_CONSUMER_VERSION:
        {
            CAutoLock cAutoLock(&m_csConsumer);
            if (m_consumer)
            {
                return m_consumer->GetString("version", value, chars);
            }
        }
        break;
    }
    return DirectVobSubImpl::XyGetString(field, value,chars);
}

STDMETHODIMP XySubFilter::XySetBool(unsigned field, bool      value)
{
    switch(field)
    {
    case BOOL_COMBINE_BITMAPS:
    case BOOL_SUB_FRAME_USE_DST_ALPHA:
        {
            CAutoLock cAutolock1(&m_csFilter);
            CAutoLock cAutolock2(&m_csProviderFields);
            return XyOptionsImpl::XySetBool(field, value);
        }
        break;
    case BOOL_ALLOW_MOVING:
        {
            CAutoLock cAutolock1(&m_csFilter);
            CRenderedTextSubtitle * rts = dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream);
            if (rts)
                m_xy_bool_opt[BOOL_IS_MOVABLE] = ((rts->IsMovable()) && ((rts->IsSimple()) || (value)));
        }
        break;
    }
    return DirectVobSubImpl::XySetBool(field, value);
}

//
// DirectVobSubImpl
//
HRESULT XySubFilter::GetCurStyles( SubStyle sub_style[], int count )
{
    CAutoLock cAutoLock(&m_csFilter);
    if (dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream)!=NULL)
    {
        CRenderedTextSubtitle * rts = dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream);
        if (count != rts->m_styles.GetCount())
        {
            return E_INVALIDARG;
        }
        POSITION pos = rts->m_styles.GetStartPosition();
        int i = 0;
        while(pos)
        {
            CSTSStyleMap::CPair *pair = rts->m_styles.GetNext(pos);
            if (!pair)
            {
                return E_FAIL;
            }
            if (pair->m_key.GetLength()>=countof(sub_style[0].name))
            {
                return ERROR_BUFFER_OVERFLOW;
            }
            wcscpy_s(sub_style[i].name, pair->m_key.GetString());
            if (sub_style[i].style)
            {
                *(STSStyle*)(sub_style[i].style) = *pair->m_value;
            }
            i++;
        }
    }
    else
    {
        return S_FALSE;
    }
    return S_OK;
}

HRESULT XySubFilter::SetCurStyles( const SubStyle sub_style[], int count )
{
    HRESULT hr = NOERROR;
    CAutoLock cAutoLock(&m_csFilter);
    ++sub_style; // The first entry is the separately applied default style.
    CRenderedTextSubtitle *rts;
    if (rts = dynamic_cast<CRenderedTextSubtitle *>(m_curSubStream))
    {
        if (count != rts->m_styles.GetCount())
        {
            return E_INVALIDARG;
        }
        for (int i=0;i<count;i++)
        {
            if (!rts->m_styles.Lookup(sub_style[i].name))
            {
                return E_FAIL;
            }
        }
        bool changed = false;
        for (int i=0;i<count;i++)
        {
            STSStyle * style = NULL;
            rts->m_styles.Lookup(sub_style[i].name, style);
            ASSERT(style);
            if (sub_style[i].style)
            {
                const auto& edited = *static_cast<STSStyle*>(sub_style[i].style);
                if (rts->m_ass_context.m_assloaded && *style != edited)
                    rts->m_original_styles.emplace(sub_style[i].name, *style);
                *style = edited;
                changed = true;
            }
        }
        if (changed) {
            hr = OnOptionChanged(BIN2_CUR_STYLES);
        }
    }
    else
    {
        return E_FAIL;
    }
    return hr;
}

//
// IDirectVobSub
//
STDMETHODIMP XySubFilter::get_LanguageName(int iLanguage, WCHAR** ppName)
{
    HRESULT hr = DirectVobSubImpl::get_LanguageName(iLanguage, ppName);

    if(!ppName) return E_POINTER;

    if(hr == NOERROR)
    {
        CAutoLock cAutolock(&m_csFilter);

        hr = E_INVALIDARG;

        int i = iLanguage;

        POSITION pos = m_pSubStreams.GetHeadPosition();
        while(i >= 0 && pos)
        {
            CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);

            if(i < pSubStream->GetStreamCount())
            {
                pSubStream->GetStreamInfo(i, ppName, NULL);

                hr = NOERROR;
                break;
            }

            i -= pSubStream->GetStreamCount();
        }
    }

    return hr;
}

STDMETHODIMP XySubFilter::get_CachesInfo(CachesInfo* caches_info)
{
    XY_LOG_INFO(caches_info);
    CheckPointer(caches_info, S_FALSE);
    CAutoLock cAutolock(&m_csFilter);

    caches_info->path_cache_cur_item_num    = CacheManager::GetPathDataMruCache()->GetCurItemNum();
    caches_info->path_cache_hit_count       = CacheManager::GetPathDataMruCache()->GetCacheHitCount();
    caches_info->path_cache_query_count     = CacheManager::GetPathDataMruCache()->GetQueryCount();
    caches_info->scanline_cache2_cur_item_num= CacheManager::GetScanLineData2MruCache()->GetCurItemNum();
    caches_info->scanline_cache2_hit_count   = CacheManager::GetScanLineData2MruCache()->GetCacheHitCount();
    caches_info->scanline_cache2_query_count = CacheManager::GetScanLineData2MruCache()->GetQueryCount();
    caches_info->non_blur_cache_cur_item_num= CacheManager::GetOverlayNoBlurMruCache()->GetCurItemNum();
    caches_info->non_blur_cache_hit_count   = CacheManager::GetOverlayNoBlurMruCache()->GetCacheHitCount();
    caches_info->non_blur_cache_query_count = CacheManager::GetOverlayNoBlurMruCache()->GetQueryCount();
    caches_info->overlay_cache_cur_item_num = CacheManager::GetOverlayMruCache()->GetCurItemNum();
    caches_info->overlay_cache_hit_count    = CacheManager::GetOverlayMruCache()->GetCacheHitCount();
    caches_info->overlay_cache_query_count  = CacheManager::GetOverlayMruCache()->GetQueryCount();

    caches_info->bitmap_cache_cur_item_num  = CacheManager::GetBitmapMruCache()->GetCurItemNum();
    caches_info->bitmap_cache_hit_count     = CacheManager::GetBitmapMruCache()->GetCacheHitCount();
    caches_info->bitmap_cache_query_count   = CacheManager::GetBitmapMruCache()->GetQueryCount();

    caches_info->interpolate_cache_cur_item_num = CacheManager::GetSubpixelVarianceCache()->GetCurItemNum();
    caches_info->interpolate_cache_hit_count    = CacheManager::GetSubpixelVarianceCache()->GetCacheHitCount();
    caches_info->interpolate_cache_query_count  = CacheManager::GetSubpixelVarianceCache()->GetQueryCount();    
    caches_info->text_info_cache_cur_item_num   = CacheManager::GetTextInfoCache()->GetCurItemNum();
    caches_info->text_info_cache_hit_count      = CacheManager::GetTextInfoCache()->GetCacheHitCount();
    caches_info->text_info_cache_query_count    = CacheManager::GetTextInfoCache()->GetQueryCount();

    caches_info->word_info_cache_cur_item_num   = CacheManager::GetAssTagListMruCache()->GetCurItemNum();
    caches_info->word_info_cache_hit_count      = CacheManager::GetAssTagListMruCache()->GetCacheHitCount();
    caches_info->word_info_cache_query_count    = CacheManager::GetAssTagListMruCache()->GetQueryCount();    

    caches_info->scanline_cache_cur_item_num = CacheManager::GetScanLineDataMruCache()->GetCurItemNum();
    caches_info->scanline_cache_hit_count    = CacheManager::GetScanLineDataMruCache()->GetCacheHitCount();
    caches_info->scanline_cache_query_count  = CacheManager::GetScanLineDataMruCache()->GetQueryCount();

    caches_info->overlay_key_cache_cur_item_num = CacheManager::GetOverlayNoOffsetMruCache()->GetCurItemNum();
    caches_info->overlay_key_cache_hit_count = CacheManager::GetOverlayNoOffsetMruCache()->GetCacheHitCount();
    caches_info->overlay_key_cache_query_count = CacheManager::GetOverlayNoOffsetMruCache()->GetQueryCount();

    caches_info->clipper_cache_cur_item_num = CacheManager::GetClipperAlphaMaskMruCache()->GetCurItemNum();
    caches_info->clipper_cache_hit_count    = CacheManager::GetClipperAlphaMaskMruCache()->GetCacheHitCount();
    caches_info->clipper_cache_query_count  = CacheManager::GetClipperAlphaMaskMruCache()->GetQueryCount();

    return S_OK;
}

STDMETHODIMP XySubFilter::get_XyFlyWeightInfo( XyFlyWeightInfo* xy_fw_info )
{
    XY_LOG_INFO(xy_fw_info);
    CheckPointer(xy_fw_info, S_FALSE);
    CAutoLock cAutolock(&m_csFilter);

    xy_fw_info->xy_fw_string_w.cur_item_num = XyFwStringW::GetCacher()->GetCurItemNum();
    xy_fw_info->xy_fw_string_w.hit_count = XyFwStringW::GetCacher()->GetCacheHitCount();
    xy_fw_info->xy_fw_string_w.query_count = XyFwStringW::GetCacher()->GetQueryCount();

    xy_fw_info->xy_fw_grouped_draw_items_hash_key.cur_item_num = XyFwGroupedDrawItemsHashKey::GetCacher()->GetCurItemNum();
    xy_fw_info->xy_fw_grouped_draw_items_hash_key.hit_count = XyFwGroupedDrawItemsHashKey::GetCacher()->GetCacheHitCount();
    xy_fw_info->xy_fw_grouped_draw_items_hash_key.query_count = XyFwGroupedDrawItemsHashKey::GetCacher()->GetQueryCount();

    return S_OK;
}

//
// IDirectVobSub2
//
STDMETHODIMP XySubFilter::put_TextSettings(STSStyle* pDefStyle)
{
    XY_LOG_INFO(pDefStyle);
    HRESULT hr = DirectVobSubImpl::put_TextSettings(pDefStyle);

    if(hr == NOERROR)
    {
        UpdateSubtitle(false);
    }

    return hr;
}

STDMETHODIMP XySubFilter::put_AspectRatioSettings(CSimpleTextSubtitle::EPARCompensationType* ePARCompensationType)
{
    return E_NOTIMPL;
}

//
// ISpecifyPropertyPages
// 
STDMETHODIMP XySubFilter::GetPages(CAUUID* pPages)
{
    XY_LOG_INFO(pPages);
    CheckPointer(pPages, E_POINTER);

    pPages->cElems = 7;
    pPages->pElems = (GUID*)CoTaskMemAlloc(sizeof(GUID)*pPages->cElems);

    if(pPages->pElems == NULL) return E_OUTOFMEMORY;

    int i = 0;
    pPages->pElems[i++] = __uuidof(CXySubFilterMainPPage);
    pPages->pElems[i++] = __uuidof(CXySubFilterMorePPage);
    pPages->pElems[i++] = __uuidof(CXySubFilterLibassPPage);
    pPages->pElems[i++] = __uuidof(CXySubFilterTimingPPage);
    pPages->pElems[i++] = __uuidof(CXySubFilterPathsPPage);
    pPages->pElems[i++] = __uuidof(CXySubFilterLogsPPage);
    pPages->pElems[i++] = __uuidof(CXySubFilterAboutPPage);

    return NOERROR;
}

//
// IAMStreamSelect
//
STDMETHODIMP XySubFilter::Count(DWORD* pcStreams)
{
    XY_LOG_INFO(pcStreams);
    if(!pcStreams) return E_POINTER;

    *pcStreams = 0;

    int nLangs = 0;
    if(SUCCEEDED(get_LanguageCount(&nLangs)))
        (*pcStreams) += nLangs;

    if(nLangs > 0)
        (*pcStreams) += 2; // enable disable force_default_style

    //fix me: support subtitle flipping
    //(*pcStreams) += 2; // normal flipped

    return S_OK;
}

STDMETHODIMP XySubFilter::Enable(long lIndex, DWORD dwFlags)
{
    CAutoLock cAutolock(&m_csFilter);
    XY_LOG_INFO(XY_LOG_VAR_2_STR(lIndex)<<XY_LOG_VAR_2_STR(dwFlags));
    HRESULT hr = NOERROR;
    if(!(dwFlags & AMSTREAMSELECTENABLE_ENABLE))
        return E_NOTIMPL;

    int nLangs = 0;
    hr = get_LanguageCount(&nLangs);
    CHECK_N_LOG(hr, "Failed to get option");

    if(!(lIndex >= 0 && lIndex < nLangs+2 /* +2 fix me: support subtitle flipping */))
        return E_INVALIDARG;

    int i = lIndex-1;

    if(i == -1) // we need this because when loading something stupid media player pushes the first stream it founds, which is "enable" in our case
    {
        if (!m_fLoading)
        {
            hr = put_HideSubtitles(false);
        }
        else
        {
            //fix me: support even when loading
            XY_LOG_ERROR("Do NOT do this when we are loading");
            return E_FAIL;
        }
    }
    else if(i >= 0 && i < nLangs)
    {
        hr = put_HideSubtitles(false);
        CHECK_N_LOG(hr, "Failed to set option");
        hr = put_SelectedLanguage(i);
        CHECK_N_LOG(hr, "Failed to set option");

        WCHAR* pName = NULL;
        hr = get_LanguageName(i, &pName);
        if(SUCCEEDED(hr))
        {
            UpdatePreferedLanguages(CString(pName));
            if(pName) CoTaskMemFree(pName);
        }
    }
    else if(i == nLangs)
    {
        if (!m_fLoading)
        {
            hr = put_HideSubtitles(true);
        }
        else
        {
            XY_LOG_ERROR("Do NOT do this when we are loading");
            return E_FAIL;
        }
    }
    else if(i == nLangs+1 || i == nLangs+2)
    {
        if (!m_fLoading)
        {
            hr = put_Flip(i == nLangs+2, m_xy_bool_opt[BOOL_FLIP_SUBTITLE]);
        }
        else
        {
            XY_LOG_ERROR("Do NOT do this when we are loading");
            return E_FAIL;
        }
    }
    CHECK_N_LOG(hr, "Failed "<<XY_LOG_VAR_2_STR(lIndex)<<XY_LOG_VAR_2_STR(dwFlags));
    return hr;
}

STDMETHODIMP XySubFilter::Info(long lIndex, AM_MEDIA_TYPE** ppmt, DWORD* pdwFlags, LCID* plcid, DWORD* pdwGroup, WCHAR** ppszName, IUnknown** ppObject, IUnknown** ppUnk)
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(lIndex)<<XY_LOG_VAR_2_STR(ppmt)
        <<XY_LOG_VAR_2_STR(pdwFlags)<<XY_LOG_VAR_2_STR(plcid)<<XY_LOG_VAR_2_STR(pdwGroup)<<XY_LOG_VAR_2_STR(ppszName)
        <<XY_LOG_VAR_2_STR(ppObject)<<XY_LOG_VAR_2_STR(ppUnk));
    HRESULT hr = NOERROR;
    AFX_MANAGE_STATE(AfxGetStaticModuleState());
    const int FLAG_CMD = 1;
    const int FLAG_EXTERNAL_SUB = 2;
    const int FLAG_PICTURE_CMD = 4;
    const int FLAG_VISIBILITY_CMD = 8;

    const int GROUP_NUM_BASE = 0x648E40;//random number

    int nLangs = 0;
    hr = get_LanguageCount(&nLangs);
    CHECK_N_LOG(hr, "Failed to get language count.");

    if(!(lIndex >= 0 && lIndex < nLangs+2 /* +2 fix me: support subtitle flipping */))
        return E_INVALIDARG;

    int i = lIndex-1;

    if(ppmt) 
    {
        //fix me: not supported yet
        *ppmt = NULL;
        //if(i >= 0 && i < nLangs)
        //{
        //    *ppmt = CreateMediaType(&m_pSubtitleInputPin[i]->m_mt);
        //}
        return E_INVALIDARG;
    }

    if(pdwFlags)
    {
        *pdwFlags = 0;

        if(i == -1 && !m_xy_bool_opt[BOOL_HIDE_SUBTITLES]
            || i >= 0 && i < nLangs && i == m_xy_int_opt[INT_SELECTED_LANGUAGE]
            || i == nLangs && m_xy_bool_opt[BOOL_HIDE_SUBTITLES]
            || i == nLangs+1 && !m_xy_bool_opt[BOOL_FLIP_PICTURE]
            || i == nLangs+2 && m_xy_bool_opt[BOOL_FLIP_PICTURE])
        {
            *pdwFlags |= AMSTREAMSELECTINFO_ENABLED;
        }
    }

    if(plcid) *plcid = 0;

    bool under_mpc_hc = (theApp.m_AppName.MakeLower().Find(_T("mpc-hc"), 0) == 0);

    CStringW subStreamName;

    if(under_mpc_hc)
    {
        if(pdwGroup) *pdwGroup = FLAG_EXTERNAL_SUB;

        if(i >= 0 && i < nLangs)
        {
            bool isEmbedded = false;
            hr = GetIsEmbeddedSubStream(i, &isEmbedded);
            ASSERT(SUCCEEDED(hr));
            if(isEmbedded)
            {
                subStreamName = _T("[Embedded (MPC-HC)]");
            }
            else
            {
                WCHAR* subName = NULL;
                subStreamName = _T("[External]");
                hr = GetSubStreamName(i, &subName);
                if(FAILED(hr))
                {
                    CHECK_N_LOG(hr, "Failed to get substream name.");
                }
                else
                {
                    subStreamName.Format(_T("%s %s"), subStreamName.GetString(), subName);
                }
                if(subName) CoTaskMemFree(subName);
            }
        }
    }
    else 
    {
        if(pdwGroup)
        {
            *pdwGroup = GROUP_NUM_BASE;
            if(i == -1)
            {
                *pdwGroup = GROUP_NUM_BASE | FLAG_CMD | FLAG_VISIBILITY_CMD;
            }
            else if(i >= 0 && i < nLangs)
            {
                bool isEmbedded = false;
                hr = GetIsEmbeddedSubStream(i, &isEmbedded);
                ASSERT(SUCCEEDED(hr));
                if(isEmbedded)
                {
                    *pdwGroup = GROUP_NUM_BASE & ~(FLAG_CMD | FLAG_EXTERNAL_SUB);
                }
                else
                {
                    *pdwGroup = (GROUP_NUM_BASE & ~FLAG_CMD) | FLAG_EXTERNAL_SUB;
                }
            }
            else if(i == nLangs)
            {
                *pdwGroup = GROUP_NUM_BASE | FLAG_CMD | FLAG_VISIBILITY_CMD;
            }
            else if(i == nLangs+1)
            {
                *pdwGroup = GROUP_NUM_BASE | FLAG_CMD | FLAG_PICTURE_CMD;
            }
            else if(i == nLangs+2)
            {
                *pdwGroup = GROUP_NUM_BASE | FLAG_CMD | FLAG_PICTURE_CMD;
            }
        }
    }

    if(ppszName)
    {
        *ppszName = NULL;

        CStringW str;
        if(i == -1) str = ResStr(IDS_M_SHOWSUBTITLES);
        else if(i >= 0 && i < nLangs)
        {
            if(under_mpc_hc)
            {
                str = subStreamName;
            }
            else 
            {
                hr = get_LanguageName(i, ppszName);
                CHECK_N_LOG(hr, "Failed to get language name.");
            }
        }
        else if(i == nLangs)
        {
            str = ResStr(IDS_M_HIDESUBTITLES);
        }
        else if(i == nLangs+1)
        {
            str = ResStr(IDS_M_ORIGINALPICTURE);
        }
        else if(i == nLangs+2)
        {
            str = ResStr(IDS_M_FLIPPEDPICTURE);
        }

        if(!str.IsEmpty())
        {
            *ppszName = (WCHAR*)CoTaskMemAlloc((str.GetLength()+1)*sizeof(WCHAR));
            if(*ppszName == NULL) return S_FALSE;
            wcscpy_s(*ppszName, str.GetLength()+1, str);
        }
    }

    if(ppObject) 
    {
        *ppObject = NULL;
        return E_INVALIDARG;
    }

    if(ppUnk)
    {
        *ppUnk = NULL;
        return E_INVALIDARG;
    }

    return hr;
}

//
// FRD
// 
void XySubFilter::SetupFRD(CStringArray& paths, CAtlArray<HANDLE>& handles)
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(paths.GetCount())<<XY_LOG_VAR_2_STR(handles.GetCount()));
    CAutoLock cAutolock(&m_csFilter);

    for(unsigned i = 2; i < handles.GetCount(); i++)
    {
        FindCloseChangeNotification(handles[i]);
    }

    paths.RemoveAll();
    handles.RemoveAll();

    handles.Add(m_frd.EndThreadEvent);
    handles.Add(m_frd.RefreshEvent);

    m_frd.mtime.SetCount(m_frd.files.GetCount());

    POSITION pos = m_frd.files.GetHeadPosition();
    for(unsigned i = 0; pos; i++)
    {
        CString fn = m_frd.files.GetNext(pos);

        CFileStatus status;
        if(CFileGetStatus(fn, status))
            m_frd.mtime[i] = status.m_mtime;

        fn.Replace('\\', '/');
        fn = fn.Left(fn.ReverseFind('/')+1);

        bool fFound = false;

        for(int j = 0; !fFound && j < paths.GetCount(); j++)
        {
            if(paths[j] == fn) fFound = true;
        }

        if(!fFound)
        {
            paths.Add(fn);

            HANDLE h = FindFirstChangeNotification(fn, FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE);
            if(h != INVALID_HANDLE_VALUE) handles.Add(h);
        }
    }
}

DWORD XySubFilter::ThreadProc()
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    SetThreadPriority(m_hThread, THREAD_PRIORITY_LOWEST/*THREAD_PRIORITY_BELOW_NORMAL*/);

    CStringArray paths;
    CAtlArray<HANDLE> handles;

    SetupFRD(paths, handles);
    m_frd.ThreadStartedEvent.Set();
    while(1)
    {
        DWORD idx = WaitForMultipleObjects(handles.GetCount(), handles.GetData(), FALSE, INFINITE);

        if(idx == (WAIT_OBJECT_0 + 0)) // m_frd.hEndThreadEvent
        {
            break;
        }
        if(idx == (WAIT_OBJECT_0 + 1)) // m_frd.hRefreshEvent
        {
            SetupFRD(paths, handles);
        }
        else if(idx >= (WAIT_OBJECT_0 + 2) && idx < (WAIT_OBJECT_0 + handles.GetCount()))
        {
            bool fLocked = true;
            IsSubtitleReloaderLocked(&fLocked);
            if(fLocked) continue;

            if(FindNextChangeNotification(handles[idx - WAIT_OBJECT_0]) == FALSE)
                break;

            int j = 0;

            POSITION pos = m_frd.files.GetHeadPosition();
            for(int i = 0; pos && j == 0; i++)
            {
                CString fn = m_frd.files.GetNext(pos);

                CFileStatus status;
                if(CFileGetStatus(fn, status) && m_frd.mtime[i] != status.m_mtime)
                {
                    for(j = 0; j < 10; j++)
                    {
                        FILE* f = NULL;
                        if(!_tfopen_s(&f, fn, _T("rb+")))
                        {
                            fclose(f);
                            j = 0;
                            break;
                        }
                        else
                        {
                            Sleep(100);
                            j++;
                        }
                    }
                }
            }

            if(j > 0)
            {
                SetupFRD(paths, handles);
            }
            else
            {
                Sleep(500);

                POSITION pos = m_frd.files.GetHeadPosition();
                for(int i = 0; pos; i++)
                {
                    CFileStatus status;
                    if(CFileGetStatus(m_frd.files.GetNext(pos), status)
                        && m_frd.mtime[i] != status.m_mtime)
                    {
                        Open();
                        SetupFRD(paths, handles);
                        break;
                    }
                }
            }
        }
        else
        {
            break;
        }
    }

    for(unsigned i = 2; i < handles.GetCount(); i++)
    {
        FindCloseChangeNotification(handles[i]);
    }

    return 0;
}

//
// ISubRenderProvider
//

// Workers finish out of order. Only this FIFO calls the consumer, without
// holding any filter or renderer locks. No job retains the provider.
struct XySubFilter::DeliveryQueue
{
    struct Entry {
        REFERENCE_TIME start, stop;
        LPVOID context;
        ULONGLONG context_id;
        AssFrame pending;
        CComPtr<IXySubRenderFrame> frame;
    };

    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Entry> entries;
    bool stopped = false;
    std::thread thread;

    void Run(CComPtr<ISubRenderConsumer> consumer)
    {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            changed.wait(lock, [&] { return stopped || !entries.empty(); });
            if (stopped) return;
            Entry item = std::move(entries.front());
            entries.pop_front();
            changed.notify_all();
            lock.unlock();
            if (item.pending.valid()) {
                item.frame = new XySubRenderFrameWrapper2(item.pending.get(), item.context_id);
            }
            lock.lock();
            if (stopped) return;
            lock.unlock();
            consumer->DeliverFrame(item.start, item.stop, item.context, item.frame);
            lock.lock();
        }
    }

    bool WaitForSpace()
    {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&] { return stopped || entries.size() < (sizeof(void*) == 8 ? 16 : 4); });
        return !stopped;
    }

    void Push(Entry entry)
    {
        std::lock_guard<std::mutex> lock(mutex);
        entries.push_back(std::move(entry));
        changed.notify_all();
    }
};

void XySubFilter::StopDelivery()
{
    std::shared_ptr<DeliveryQueue> queue;
    {
        CAutoLock lock(&m_csFilter);
        queue.swap(m_delivery);
    }
    if (!queue) return;
    {
        std::lock_guard<std::mutex> lock(queue->mutex);
        queue->stopped = true;
        queue->entries.clear();
        queue->changed.notify_all();
    }
    // A consumer can disconnect from inside DeliverFrame.
    if (queue->thread.get_id() == std::this_thread::get_id())
        queue->thread.detach();
    else
        queue->thread.join();
}

STDMETHODIMP XySubFilter::RequestFrame( REFERENCE_TIME start, REFERENCE_TIME stop, LPVOID context )
{
    TRACE_RENDERER_REQUEST_TIMING("Look up subpic for start:"<<start
        <<"("<<ReftimeToCString(start)<<")"
        <<" stop:"<<stop<<"("<<ReftimeToCString(stop)<<XY_LOG_VAR_2_STR((int)context));

    HRESULT hr;

    std::shared_ptr<DeliveryQueue> delivery;
    {
        CAutoLock lock(&m_csFilter);
        delivery = m_delivery;
    }
    if (delivery && !delivery->WaitForSpace()) return VFW_E_WRONG_STATE;

    CComPtr<IXySubRenderFrame> sub_render_frame;
    {
        CAutoLock cAutoLock(&m_csFilter);

        if (!m_consumer || m_disconnect_entered || (delivery && delivery != m_delivery))
            return VFW_E_WRONG_STATE;
        hr = UpdateParamFromConsumer();
        if (FAILED(hr))
        {
            XY_LOG_ERROR("Failed to get parameters from consumer.");
            return hr;
        }

        //
        REFERENCE_TIME media_start = start, media_stop = stop;
        if (m_external_subtitle && m_playback_rate != 1.0)
        {
            media_start = m_segment_start + static_cast<REFERENCE_TIME>((start - m_segment_start) * m_playback_rate);
            media_stop = m_segment_start + static_cast<REFERENCE_TIME>((stop - m_segment_start) * m_playback_rate);
        }
        REFERENCE_TIME subtitleStart = (media_start - 10000i64*m_SubtitleDelay) * m_SubtitleSpeedMul / m_SubtitleSpeedDiv; // no, it won't overflow if we use normal parameters (__int64 is enough for about 2000 hours if we multiply it by the max: 65536 as m_SubtitleSpeedMul)
        REFERENCE_TIME subtitleStop = (media_stop - 10000i64*m_SubtitleDelay) * m_SubtitleSpeedMul / m_SubtitleSpeedDiv;
        REFERENCE_TIME now = subtitleStart; //NOTE: It seems that the physically right way is (start + stop) / 2, but...
        m_last_requested = now;

        if(m_sub_provider)
        {
            auto rts = dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream);
#ifndef SUBTITLE_FRAME_DUMP_FILE
            if (rts && rts->m_render_backend == SUBTITLE_RENDER_BACKEND_LIBASS &&
                rts->m_ass_context.CanPreRender() && !m_xy_str_opt[STRING_CONNECTED_CONSUMER].IsEmpty() &&
                m_xy_str_opt[STRING_CONNECTED_CONSUMER].CompareNoCase(L"XySubFilterConsumer") != 0) {
                XySubRenderProviderWrapper2::Params params;
                if (SUCCEEDED(params.Read(this)) && (params.output_rect & params.subtitle_target_rect) == params.output_rect) {
                    params.output_rect.MoveToXY(0, 0);
                    auto cfg = XySubRenderFrameCreater::GetDefaultCreater()->SnapshotConfig(
                        params.use_dst_alpha ? XY_CS_ARGB : XY_CS_ARGB_F, params.output_rect, params.subtitle_target_rect);
                    AssFrame pending = rts->m_ass_context.QueueFrame(cfg, params.original_video_size,
                        params.max_bitmap_count, now, params.fps, false);
                    if (pending.valid()) {
                        if (!m_delivery) {
                            auto queue = std::make_shared<DeliveryQueue>();
                            queue->thread = std::thread([queue, consumer = m_consumer] {
                                HRESULT result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
                                queue->Run(consumer);
                                if (SUCCEEDED(result)) CoUninitialize();
                            });
                            m_delivery = queue;
                        }
                        m_delivery->Push({start, stop, context, m_context_id, pending, {}});
                        return S_OK;
                    }
                }
            }
#endif
            hr = m_sub_provider->RequestFrame(&sub_render_frame, now);
            if (FAILED(hr))
            {
                XY_LOG_ERROR("Failed to RequestFrame."<<XY_LOG_VAR_2_STR(hr));
                return hr;
            }
            if (sub_render_frame)
            {
                sub_render_frame = DEBUG_NEW XySubRenderFrameWrapper2(sub_render_frame, m_context_id);
#ifdef SUBTITLE_FRAME_DUMP_FILE
                if (now >= m_dump_subtitle_frame_start_rt && now < m_dump_subtitle_frame_end_rt)
                {
                    CStringA dump_file;
                    dump_file.Format("%s%lld",SUBTITLE_FRAME_DUMP_FILE,now);
                    if (m_dump_subtitle_frame_to_txt &&
                        FAILED(DumpSubRenderFrame( sub_render_frame, dump_file.GetString() )))
                    {
                        XY_LOG_ERROR("Failed to dump subtitle frame to txt file: "<<dump_file.GetString());
                    }
                    CString dump_bitmap(dump_file);
                    if ((m_dump_subtitle_frame_alpha_channel || m_dump_subtitle_frame_rgb_bmp) &&
                        FAILED(
                        DumpToBitmap( sub_render_frame,
                                      dump_bitmap.GetString(),
                                      m_dump_subtitle_frame_alpha_channel,
                                      m_dump_subtitle_frame_rgb_bmp,
                                      m_dump_subtitle_frame_background_color)))
                    {
                        XY_LOG_ERROR("Failed to dump subtitle frame to file: "<<dump_bitmap.GetString());
                    }
                }
#endif
            }
            if(m_xy_bool_opt[BOOL_FLIP_SUBTITLE])
            {
                //fix me:
                ASSERT(0);
            }

            m_xy_bool_opt[BOOL_IS_MOVABLE] = (!rts) || ((rts->IsMovable()) && ((rts->IsSimple()) || (m_xy_bool_opt[BOOL_ALLOW_MOVING])));
        }
        if (m_delivery) {
            m_delivery->Push({start, stop, context, m_context_id, {}, sub_render_frame});
            return S_OK;
        }
    }
    CAutoLock cAutoLock(&m_csConsumer);
    if (!m_consumer) return VFW_E_WRONG_STATE;
    //fix me: print osd message
    TRACE_RENDERER_REQUEST("Returnning "<<XY_LOG_VAR_2_STR(hr)<<XY_LOG_VAR_2_STR(sub_render_frame));
    hr =  m_consumer->DeliverFrame(start, stop, context, sub_render_frame);
    return hr;
}

STDMETHODIMP XySubFilter::Disconnect( void )
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    // Detach before calling the consumer. Disconnect may be reentrant.
    CComPtr<ISubRenderConsumer> consumer;
    {
        CAutoLock lock(&m_csFilter);
        if (!m_consumer || m_disconnect_entered) return S_FALSE;
        m_disconnect_entered = true;
        CAutoLock consumer_lock(&m_csConsumer);
        consumer.Attach(m_consumer.Detach());
        m_filter_info_string = m_xy_str_opt[STRING_NAME];
    }
    StopDelivery();
    if (FAILED(consumer->Disconnect())) {
        XY_LOG_WARN("Failed to disconnect with consumer!");
    }
    {
        CAutoLock lock(&m_csFilter);
        m_disconnect_entered = false;
    }
    return S_OK;
}

//
// XySubFilter
//
void XySubFilter::SetYuvMatrix()
{
    CAutoLock cAutolock(&m_csFilter);
    CAutoLock cAutoLock(&m_csProviderFields);
    m_xy_str_opt[STRING_YUV_MATRIX] = L"None";
    if (dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream)!=NULL) {
        ColorConvTable::YuvMatrixType yuv_matrix = ColorConvTable::BT601;
        ColorConvTable::YuvRangeType  yuv_range  = ColorConvTable::RANGE_TV;
        if ( m_xy_int_opt[INT_COLOR_SPACE]==DirectVobSubImpl::YuvMatrix_AUTO )
        {
            if (m_video_yuv_matrix_decided_by_sub!=ColorConvTable::NONE)
            {
                yuv_matrix = m_video_yuv_matrix_decided_by_sub;
            }
            else
            {
                if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"601")==0)
                {
                    yuv_matrix = ColorConvTable::BT601;
                }
                else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"709")==0)
                {
                    yuv_matrix = ColorConvTable::BT709;
                }
                else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(4).CompareNoCase(L"2020")==0)
                {
                    yuv_matrix = ColorConvTable::BT2020;
                }
                else
                {
                    XY_LOG_WARN(L"Can NOT get useful YUV range from consumer:"<<m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].GetString());
                    yuv_matrix = (m_xy_size_opt[SIZE_ORIGINAL_VIDEO].cx > m_bt601Width || 
                        m_xy_size_opt[SIZE_ORIGINAL_VIDEO].cy > m_bt601Height) ? ColorConvTable::BT709 : ColorConvTable::BT601;
                }
            }
        }
        else
        {
            switch(m_xy_int_opt[INT_COLOR_SPACE])
            {
            case DirectVobSubImpl::BT_601:
                yuv_matrix = ColorConvTable::BT601;
                break;
            case DirectVobSubImpl::BT_709:
                yuv_matrix = ColorConvTable::BT709;
                break;
            case DirectVobSubImpl::BT_2020:
                yuv_matrix = ColorConvTable::BT2020;
                break;
            case DirectVobSubImpl::GUESS:
            default:
                if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"601")==0)
                {
                    yuv_matrix = ColorConvTable::BT601;
                }
                else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"709")==0)
                {
                    yuv_matrix = ColorConvTable::BT709;
                }
                else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(4).CompareNoCase(L"2020")==0)
                {
                    yuv_matrix = ColorConvTable::BT2020;
                }
                else
                {
                    XY_LOG_WARN(L"Can NOT get useful YUV range from consumer:"<<m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].GetString());
                    yuv_matrix = (m_xy_size_opt[SIZE_ORIGINAL_VIDEO].cx > m_bt601Width || 
                        m_xy_size_opt[SIZE_ORIGINAL_VIDEO].cy > m_bt601Height) ? ColorConvTable::BT709 : ColorConvTable::BT601;
                }
                break;
            }
        }

        if( m_xy_int_opt[INT_YUV_RANGE]==DirectVobSubImpl::YuvRange_Auto )
        {
            if (m_video_yuv_range_decided_by_sub!=ColorConvTable::RANGE_NONE)
                yuv_range = m_video_yuv_range_decided_by_sub;
            else
                yuv_range = ColorConvTable::RANGE_TV;
        }
        else
        {
            switch(m_xy_int_opt[INT_YUV_RANGE])
            {
            case DirectVobSubImpl::YuvRange_TV:
                yuv_range = ColorConvTable::RANGE_TV;
                break;
            case DirectVobSubImpl::YuvRange_PC:
                yuv_range = ColorConvTable::RANGE_PC;
                break;
            case DirectVobSubImpl::YuvRange_Auto:
                yuv_range = ColorConvTable::RANGE_TV;
                break;
            }
        }

        ColorConvTable::SetDefaultConvType(yuv_matrix, yuv_range);
        XySubRenderFrameCreater * sub_frame_creater = XySubRenderFrameCreater::GetDefaultCreater();

        if ( m_xy_int_opt[INT_VSFILTER_COMPACT_RGB_CORRECTION]==RGB_CORRECTION_ALWAYS ||
            (m_xy_int_opt[INT_VSFILTER_COMPACT_RGB_CORRECTION]==RGB_CORRECTION_AUTO &&
            m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].CompareNoCase(L"TV.709")==0 &&
            yuv_matrix==ColorConvTable::BT601 && yuv_range==ColorConvTable::RANGE_TV ))
        {
            sub_frame_creater->SetVsfilterCompactRgbCorrection(true);
            m_xy_str_opt[STRING_YUV_MATRIX] = L"None";
            return;
        }
        else if (m_video_yuv_matrix_decided_by_sub==ColorConvTable::NONE)
        {
            m_xy_str_opt[STRING_YUV_MATRIX] = L"None";
            return;
        }

        if (yuv_range==ColorConvTable::RANGE_TV) {
            m_xy_str_opt[STRING_YUV_MATRIX] = L"TV";
        }
        else if (yuv_range==ColorConvTable::RANGE_PC) {
            m_xy_str_opt[STRING_YUV_MATRIX] = L"PC";
        }
        else {
            XY_LOG_WARN("This is unexpected."<<XY_LOG_VAR_2_STR(yuv_range));
            m_xy_str_opt[STRING_YUV_MATRIX] = L"None";
            return;
        }
        if (yuv_matrix==ColorConvTable::BT601) {
            m_xy_str_opt[STRING_YUV_MATRIX] += L".601";
        }
        else if (yuv_matrix==ColorConvTable::BT709) {
            m_xy_str_opt[STRING_YUV_MATRIX] += L".709";
        }
        else if (yuv_matrix==ColorConvTable::BT2020) {
            m_xy_str_opt[STRING_YUV_MATRIX] += L".2020";
        }
        else {
            XY_LOG_WARN("This is unexpected."<<XY_LOG_VAR_2_STR(yuv_matrix));
            m_xy_str_opt[STRING_YUV_MATRIX] = L"None";
            return;
        }
        sub_frame_creater->SetVsfilterCompactRgbCorrection(false);
    }
    else if (dynamic_cast<HdmvSubtitleProvider*>(m_curSubStream)!=NULL
        || dynamic_cast<SupFileSubtitleProvider*>(m_curSubStream)!=NULL)
    {
        if ( m_xy_str_opt[STRING_PGS_YUV_RANGE].CompareNoCase(_T("PC"))==0 )
        {
            m_xy_str_opt[STRING_YUV_MATRIX] = L"PC";
        }
        else if ( m_xy_str_opt[STRING_PGS_YUV_RANGE].CompareNoCase(_T("TV"))==0 )
        {
            m_xy_str_opt[STRING_YUV_MATRIX] = L"TV";
        }
        else
        {
            if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Left(2).CompareNoCase(L"TV")==0)
            {
                m_xy_str_opt[STRING_YUV_MATRIX] = L"TV";
            }
            else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Left(2).CompareNoCase(L"PC")==0)
            {
                m_xy_str_opt[STRING_YUV_MATRIX] = L"PC";
            }
            else
            {
                XY_LOG_WARN(L"Can NOT get useful YUV range from consumer:"<<m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].GetString());
                m_xy_str_opt[STRING_YUV_MATRIX] = L"TV";
            }
        }
        if ( m_xy_str_opt[STRING_PGS_YUV_MATRIX].CompareNoCase(_T("BT601"))==0 )
        {
            m_xy_str_opt[STRING_YUV_MATRIX] += L"601";
        }
        else if ( m_xy_str_opt[STRING_PGS_YUV_MATRIX].CompareNoCase(_T("BT709"))==0 )
        {
            m_xy_str_opt[STRING_YUV_MATRIX] += L"709";
        }
        else if ( m_xy_str_opt[STRING_PGS_YUV_MATRIX].CompareNoCase(_T("BT2020"))==0 )
        {
            m_xy_str_opt[STRING_YUV_MATRIX] += L"2020";
        }
        else
        {
            if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"601")==0)
            {
                m_xy_str_opt[STRING_YUV_MATRIX] += L"601";
            }
            else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"709")==0)
            {
                m_xy_str_opt[STRING_YUV_MATRIX] += L"709";
            }
            else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(4).CompareNoCase(L"2020")==0)
            {
                m_xy_str_opt[STRING_YUV_MATRIX] += L"2020";
            }
            else
            {
                XY_LOG_WARN(L"Can NOT get useful YUV range from consumer:"<<m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].GetString()
                    <<"A guess based on subtitle width would be done. We do NOT know the result before reveiving a sample.");
                m_xy_str_opt[STRING_YUV_MATRIX] = L"None";
            }
        }
    }
    else if (m_curSubStream)
    {
        m_xy_str_opt[STRING_YUV_MATRIX] = L"TV.601";
    }
}

void XySubFilter::SetRgbOutputLevel()
{
    const int NO_PREFERENCE = 1;
    const int PREFERED_TV = 3;

    CAutoLock cAutolock(&m_csFilter);
    CAutoLock cAutoLock(&m_csProviderFields);

    XySubRenderFrameCreater * sub_frame_creater = XySubRenderFrameCreater::GetDefaultCreater();
    if (dynamic_cast<CRenderedTextSubtitle*>(m_curSubStream)!=NULL)
    {
        if (m_xy_int_opt[INT_RGB_OUTPUT_TV_LEVEL]==RGB_OUTPUT_LEVEL_AUTO)
        {
            if (m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]==PREFERED_TV)
            {
                sub_frame_creater->SetRgbOutputTvLevel(true);
            }
            else
            {
                sub_frame_creater->SetRgbOutputTvLevel(false);
            }
        }
        else if (m_xy_int_opt[INT_RGB_OUTPUT_TV_LEVEL]==RGB_OUTPUT_LEVEL_FORCE_TV)
        {
            sub_frame_creater->SetRgbOutputTvLevel(true);
        }
        else
        {
            sub_frame_creater->SetRgbOutputTvLevel(false);
        }

        m_xy_str_opt[STRING_OUTPUT_LEVELS] = sub_frame_creater->GetRgbOutputTvLevel() ? 
            L"TV" : L"PC";
    }
    else if (dynamic_cast<HdmvSubtitleProvider*>(m_curSubStream)!=NULL
        || dynamic_cast<SupFileSubtitleProvider*>(m_curSubStream)!=NULL)
    {
        if (m_xy_int_opt[INT_RGB_OUTPUT_TV_LEVEL]==RGB_OUTPUT_LEVEL_AUTO)
        {
            if (m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]==PREFERED_TV || 
                m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]==NO_PREFERENCE)
            {
                CompositionObject::m_output_tv_range_rgb = true;
            }
            else
            {
                CompositionObject::m_output_tv_range_rgb = false;
            }
        }
        else if (m_xy_int_opt[INT_RGB_OUTPUT_TV_LEVEL]==RGB_OUTPUT_LEVEL_FORCE_TV)
        {
            CompositionObject::m_output_tv_range_rgb = true;
        }
        else
        {
            CompositionObject::m_output_tv_range_rgb = false;
        }
    }
    else
    {
        m_xy_str_opt[STRING_OUTPUT_LEVELS] = L"PC";
    }
}

bool XySubFilter::Open()
{
    XY_AUTO_TIMING(TEXT("XySubFilter::Open"));

    HRESULT hr = NOERROR;
    AFX_MANAGE_STATE(AfxGetStaticModuleState());

    CAutoLock cAutolock(&m_csFilter);

    m_pSubStreams.RemoveAll();
    m_fIsSubStreamEmbeded.RemoveAll();

    m_frd.files.RemoveAll();

    CAtlArray<CString> paths;

    for(int i = 0; i < 10; i++)
    {
        CString tmp;
        tmp.Format(IDS_RP_PATH, i);
        CString path = theApp.GetProfileString(ResStr(IDS_R_DEFTEXTPATHES), tmp);
        if(!path.IsEmpty()) paths.Add(path);
    }

    CAtlArray<SubFile> ret;
    GetSubFileNames(m_xy_str_opt[STRING_FILE_NAME], paths, m_xy_str_opt[DirectVobSubXyOptions::STRING_LOAD_EXT_LIST], ret);

    for(unsigned i = 0; i < ret.GetCount(); i++)
    {
        if(m_frd.files.Find(ret[i].full_file_name))
            continue;

        const CStringW ext = PathFindExtensionW(ret[i].full_file_name.MakeLower().GetString());
        CComPtr<ISubStream> pSubStream;

        if (!pSubStream && ext == L".sup")
        {
            CAutoPtr<SupFileSubtitleProvider> sup(DEBUG_NEW SupFileSubtitleProvider());
            if (sup && sup->Open(ret[i].full_file_name) && sup->GetStreamCount() > 0)
            {
                pSubStream = sup.Detach();
            }
        }

        if (!pSubStream && ext == L".idx")
        {
            CAutoTiming t(TEXT("CVobSubFile::Open"), 0);
            CAutoPtr<CVobSubFile> pVSF(DEBUG_NEW CVobSubFile(&m_csFilter));
            if (pVSF && pVSF->Open(ret[i].full_file_name) && pVSF->GetStreamCount() > 0)
            {
                pSubStream = pVSF.Detach();
                m_frd.files.AddTail(ret[i].full_file_name.Left(ret[i].full_file_name.GetLength() - 4) + _T(".sub"));
            }
        }

        if (!pSubStream && ext == L".ssf")
        {
            CAutoTiming t(TEXT("ssf::CRenderer::Open"), 0);
            CAutoPtr<ssf::CRenderer> pSSF(DEBUG_NEW ssf::CRenderer(&m_csFilter));
            if (pSSF && pSSF->Open(ret[i].full_file_name) && pSSF->GetStreamCount() > 0)
            {
                pSubStream = pSSF.Detach();
            }
        }

        if(!pSubStream)
        {
            //            CAutoTiming t(TEXT("CRenderedTextSubtitle::Open"), 0);
            XY_AUTO_TIMING(TEXT("CRenderedTextSubtitle::Open"));
            CAutoPtr<CRenderedTextSubtitle> pRTS(DEBUG_NEW CRenderedTextSubtitle(&m_csFilter));
            pRTS && (pRTS->m_render_backend = NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]));
            if (pRTS) pRTS->SetTextRendererMode(NormalizeTextRendererMode(m_xy_int_opt[INT_TEXT_RENDERER_MODE]));
            if (pRTS) pRTS->SetVsFilterCompatibilityMode(NormalizeVsFilterCompatibilityMode(m_xy_int_opt[INT_VSFILTER_COMPATIBILITY_MODE]));
            if (pRTS) pRTS->SetLibassRenderOptions(GetLibassRenderOptions());
            pRTS && (pRTS->m_csri_context.m_loader = m_csri_loader);
            pRTS && (pRTS->m_warning_callback = [this](const CString& message) {
                ShowSystrayNotification(&m_tbid, _T("Subtitle warning"), message);
            });
            if(pRTS && pRTS->Open(ret[i].full_file_name, DEFAULT_CHARSET) && pRTS->GetStreamCount() > 0)
            {
                pSubStream = pRTS.Detach();
                m_frd.files.AddTail(ret[i].full_file_name + _T(".style"));
            }
        }

        if(pSubStream)
        {
            m_pSubStreams.AddTail(pSubStream);
            m_fIsSubStreamEmbeded.AddTail(false);
            m_frd.files.AddTail(ret[i].full_file_name);
        }
    }

    for(unsigned i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
    {
        if(m_pSubtitleInputPin[i]->IsConnected())
        {
            m_pSubStreams.AddTail(m_pSubtitleInputPin[i]->GetSubStream());
            m_fIsSubStreamEmbeded.AddTail(true);
        }
    }

    hr = put_SelectedLanguage(FindPreferedLanguage());
    CHECK_N_LOG(hr, "Failed to set option");
    if (S_FALSE == hr)
        UpdateSubtitle(false); // make sure pSubPicProvider of our queue gets updated even if the stream number hasn't changed

    m_frd.RefreshEvent.Set();

    return (m_pSubStreams.GetCount() > 0);
}

void XySubFilter::UpdateSubtitle(bool fApplyDefStyle/*= true*/)
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(fApplyDefStyle));
    CAutoLock cAutolock(&m_csFilter);

    if (m_last_requested!=-1)
    {
        XY_LOG_WARN("Some subtitle frames are cached already!");
        m_last_requested = -1;
    }
    InvalidateSubtitle();

    CComPtr<ISubStream> pSubStream;

    if(!m_xy_bool_opt[BOOL_HIDE_SUBTITLES])
    {
        int i = m_xy_int_opt[INT_SELECTED_LANGUAGE];

        for(POSITION pos = m_pSubStreams.GetHeadPosition(); i >= 0 && pos; pSubStream = NULL)
        {
            pSubStream = m_pSubStreams.GetNext(pos);

            if(i < pSubStream->GetStreamCount())
            {
                CAutoLock cAutoLock(&m_csFilter);
                pSubStream->SetStream(i);
                break;
            }

            i -= pSubStream->GetStreamCount();
        }
    }

    SetSubtitle(pSubStream, fApplyDefStyle);
    XY_LOG_INFO("SelectedSubtitle:"<<m_xy_int_opt[INT_SELECTED_LANGUAGE]
    <<" YuvMatrix:"<<m_xy_str_opt[STRING_YUV_MATRIX].GetString()
    <<" outputLevels:"<<m_xy_str_opt[STRING_OUTPUT_LEVELS].GetString()
    <<" TextSubRendererVSFilterCompactRGBCorrection:"<<XySubRenderFrameCreater::GetDefaultCreater()->GetVsfilterCompactRgbCorrection());
}

void XySubFilter::SetSubtitle( ISubStream* pSubStream, bool fApplyDefStyle /*= true*/ )
{
    HRESULT hr = NOERROR;
    XY_LOG_INFO(XY_LOG_VAR_2_STR(pSubStream)<<XY_LOG_VAR_2_STR(fApplyDefStyle));
    CAutoLock cAutolock(&m_csFilter);

    CSize playres(0,0);
    m_video_yuv_matrix_decided_by_sub = ColorConvTable::NONE;
    m_video_yuv_range_decided_by_sub = ColorConvTable::RANGE_NONE;
    if(pSubStream)
    {
        CLSID clsid;
        pSubStream->GetClassID(&clsid);

        if(clsid == __uuidof(CVobSubFile))
        {
            CVobSubSettings* pVSS = dynamic_cast<CVobSubFile*>(pSubStream);

            pVSS->SetAlignment(m_xy_bool_opt[BOOL_OVERRIDE_PLACEMENT], m_xy_size_opt[SIZE_PLACEMENT_PERC].cx, m_xy_size_opt[SIZE_PLACEMENT_PERC].cy, 1, 1);
            pVSS->m_fOnlyShowForcedSubs = m_xy_bool_opt[BOOL_VOBSUBSETTINGS_ONLY_SHOW_FORCED_SUBS];
            m_xy_bool_opt[BOOL_IS_BITMAP] = true;
            m_xy_bool_opt[BOOL_IS_MOVABLE] = true;
        }
        else if(clsid == __uuidof(CVobSubStream))
        {
            CVobSubSettings* pVSS = dynamic_cast<CVobSubStream*>(pSubStream);

            pVSS->SetAlignment(m_xy_bool_opt[BOOL_OVERRIDE_PLACEMENT], m_xy_size_opt[SIZE_PLACEMENT_PERC].cx, m_xy_size_opt[SIZE_PLACEMENT_PERC].cy, 1, 1);
            pVSS->m_fOnlyShowForcedSubs = m_xy_bool_opt[BOOL_VOBSUBSETTINGS_ONLY_SHOW_FORCED_SUBS];
            m_xy_bool_opt[BOOL_IS_BITMAP] = true;
            m_xy_bool_opt[BOOL_IS_MOVABLE] = true;
        }
        else if(clsid == __uuidof(CRenderedTextSubtitle))
        {
            CRenderedTextSubtitle* pRTS = dynamic_cast<CRenderedTextSubtitle*>(pSubStream);
            pRTS->Deinit();//clear caches

            STSStyle s = m_defStyle;
            bool succeeded = pRTS->SetDefaultStyle(s);
            if (!succeeded)
            {
                XY_LOG_ERROR("Failed to set default style");
            }
            pRTS->SetForceDefaultStyle(m_xy_bool_opt[BOOL_FORCE_DEFAULT_STYLE]);
            if (pRTS->m_ass_context.m_assloaded) {
                // Always derive the full set of edits from the original styles.
                // A toggle or track rebuild must not lose earlier property edits.
                std::vector<CStringA> overrides;
                if (m_xy_bool_opt[BOOL_FORCE_DEFAULT_STYLE]) {
                    detect_style_changes(nullptr, &m_defStyle, nullptr, overrides);
                } else {
                    for (const auto& original : pRTS->m_original_styles) {
                        STSStyle* current;
                        if (pRTS->m_styles.Lookup(original.first, current))
                            detect_style_changes(&original.second, current, original.first, overrides);
                    }
                }
                pRTS->m_ass_context.SetExtraStyleOverrides(std::move(overrides));
            }

            pRTS->m_ePARCompensationType = CSimpleTextSubtitle::EPCTDisabled;
            pRTS->m_dPARCompensation = 1.00;

            switch(pRTS->m_eYCbCrMatrix)
            {
            case CSimpleTextSubtitle::YCbCrMatrix_BT601:
                m_video_yuv_matrix_decided_by_sub = ColorConvTable::BT601;
                break;
            case CSimpleTextSubtitle::YCbCrMatrix_BT709:
                m_video_yuv_matrix_decided_by_sub = ColorConvTable::BT709;
                break;
            case CSimpleTextSubtitle::YCbCrMatrix_BT2020:
                m_video_yuv_matrix_decided_by_sub = ColorConvTable::BT2020;
                break;
            default:
                m_video_yuv_matrix_decided_by_sub = ColorConvTable::NONE;
                break;
            }
            switch(pRTS->m_eYCbCrRange)
            {
            case CSimpleTextSubtitle::YCbCrRange_PC:
                m_video_yuv_range_decided_by_sub = ColorConvTable::RANGE_PC;
                break;
            case CSimpleTextSubtitle::YCbCrRange_TV:
                m_video_yuv_range_decided_by_sub = ColorConvTable::RANGE_TV;
                break;
            default:
                m_video_yuv_range_decided_by_sub = ColorConvTable::RANGE_NONE;
                break;
            }
            pRTS->Deinit();
            playres = pRTS->m_dstScreenSize;
            m_xy_bool_opt[BOOL_IS_BITMAP] = false;
            m_xy_bool_opt[BOOL_IS_MOVABLE] = ((pRTS->IsMovable()) && ((pRTS->IsSimple()) || (m_xy_bool_opt[BOOL_ALLOW_MOVING])));
        }
        else if(clsid == __uuidof(HdmvSubtitleProvider) || clsid == __uuidof(SupFileSubtitleProvider))
        {
            CompositionObject::ColorType color_type = CompositionObject::NONE;
            CompositionObject::YuvRangeType range_type = CompositionObject::RANGE_NONE;
            if ( m_xy_str_opt[STRING_PGS_YUV_RANGE].CompareNoCase(_T("PC"))==0 )
            {
                range_type = CompositionObject::RANGE_PC;
            }
            else if ( m_xy_str_opt[STRING_PGS_YUV_RANGE].CompareNoCase(_T("TV"))==0 )
            {
                range_type = CompositionObject::RANGE_TV;
            }
            else
            {
                if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Left(2).CompareNoCase(L"TV")==0)
                {
                    range_type = CompositionObject::RANGE_TV;
                }
                else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Left(2).CompareNoCase(L"PC")==0)
                {
                    range_type = CompositionObject::RANGE_PC;
                }
                else
                {
                    XY_LOG_WARN(L"Can NOT get useful YUV range from consumer:"<<m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].GetString());
                    range_type = CompositionObject::RANGE_TV;
                }
            }
            if ( m_xy_str_opt[STRING_PGS_YUV_MATRIX].CompareNoCase(_T("BT601"))==0 )
            {
                color_type = CompositionObject::YUV_Rec601;
            }
            else if ( m_xy_str_opt[STRING_PGS_YUV_MATRIX].CompareNoCase(_T("BT709"))==0 )
            {
                color_type = CompositionObject::YUV_Rec709;
            }
            else if ( m_xy_str_opt[STRING_PGS_YUV_MATRIX].CompareNoCase(_T("BT2020"))==0 )
            {
                color_type = CompositionObject::YUV_Rec2020;
            }
            else
            {
                if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"601")==0)
                {
                    color_type = CompositionObject::YUV_Rec601;
                }
                else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(3).CompareNoCase(L"709")==0)
                {
                    color_type = CompositionObject::YUV_Rec709;
                }
                else if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].Right(4).CompareNoCase(L"2020")==0)
                {
                    color_type = CompositionObject::YUV_Rec2020;
                }
                else
                {
                    XY_LOG_WARN(L"Can NOT get useful YUV matrix from consumer:"<<m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].GetString());
                }
            }

            if (clsid == __uuidof(HdmvSubtitleProvider))
            {
                HdmvSubtitleProvider *sub = dynamic_cast<HdmvSubtitleProvider*>(pSubStream);
                sub->SetYuvType(color_type, range_type);
            }
            else
            {
                SupFileSubtitleProvider *sub = dynamic_cast<SupFileSubtitleProvider*>(pSubStream);
                sub->SetYuvType(color_type, range_type);
            }
            m_xy_bool_opt[BOOL_IS_BITMAP] = true;
            m_xy_bool_opt[BOOL_IS_MOVABLE] = true;
        }
    }

    if(!fApplyDefStyle)
    {
        int i = 0;

        POSITION pos = m_pSubStreams.GetHeadPosition();
        while(pos)
        {
            CComPtr<ISubStream> pSubStream2 = m_pSubStreams.GetNext(pos);

            if(pSubStream == pSubStream2)
            {
                m_xy_int_opt[INT_SELECTED_LANGUAGE] = i + pSubStream2->GetStream();
                break;
            }

            i += pSubStream2->GetStreamCount();
        }
    }

    m_curSubStream = pSubStream;
    m_external_subtitle = false;
    POSITION pos = m_pSubStreams.GetHeadPosition(), pos2 = m_fIsSubStreamEmbeded.GetHeadPosition();
    while (pos)
    {
        bool embedded = m_fIsSubStreamEmbeded.GetNext(pos2);
        if (m_pSubStreams.GetNext(pos) == pSubStream)
        {
            m_external_subtitle = !embedded;
            break;
        }
    }

    SetYuvMatrix();
    SetRgbOutputLevel();

    m_xy_size_opt[SIZE_ASS_PLAY_RESOLUTION] = playres;

    if (CComQIPtr<IXySubRenderProvider>(pSubStream))
    {
        m_sub_provider = CComQIPtr<IXySubRenderProvider>(pSubStream);
    }
    else if (CComQIPtr<ISubPicProviderEx2>(pSubStream))
    {
        m_sub_provider = DEBUG_NEW XySubRenderProviderWrapper2(CComQIPtr<ISubPicProviderEx2>(pSubStream), NULL);
    }
    else if (CComQIPtr<ISubPicProviderEx>(pSubStream))
    {
        m_sub_provider = DEBUG_NEW XySubRenderProviderWrapper(CComQIPtr<ISubPicProviderEx>(pSubStream), NULL);
    }
    else
    {
        m_sub_provider = NULL;
        if (pSubStream!=NULL)
        {
            XY_LOG_WARN("This subtitle stream is NOT supported");
        }
    }
    if (m_sub_provider)
    {
        m_sub_provider->Connect(this);
    }
}

void XySubFilter::InvalidateSubtitle( REFERENCE_TIME rtInvalidate /*= -1*/, DWORD_PTR nSubtitleId /*= -1*/ )
{
    CAutoLock cAutolock(&m_csFilter);

    if(m_sub_provider)
    {
        if (nSubtitleId == -1 || nSubtitleId == reinterpret_cast<DWORD_PTR>(m_curSubStream))
        {
            if (m_last_requested>rtInvalidate)
            {
                //ASSERT(0);
                XY_LOG_ERROR("New subtitle samples received after a request.");
            }
            m_sub_provider->Invalidate(rtInvalidate);
            XY_LOG_INFO("Subtitles cleared in provider and consumer");
        }
    }
}

HRESULT XySubFilter::UpdateParamFromConsumer( bool getNameAndVersion/*=false*/ )
{

#define GET_PARAM_FROM_CONSUMER(func, param, ret_addr) \
    hr = func(param, ret_addr);\
    if (FAILED(hr))\
    {\
        XY_LOG_ERROR("Failed to get "param" from consumer.");\
        return E_UNEXPECTED;\
    }

    HRESULT hr = NOERROR;
    CAutoLock cAutolock(&m_csFilter);

    if (getNameAndVersion)
    {
        LPWSTR str;
        int len;
        hr = m_consumer->GetString("name", &str, &len);
        if (FAILED(hr))
        {
            XY_LOG_ERROR("Failed to get name from consumer");
        }
        else
        {
            m_xy_str_opt[STRING_CONNECTED_CONSUMER] = CStringW(str, len);
            LocalFree(str);
        }
        hr = m_consumer->GetString("version", &str, &len);
        if (FAILED(hr))
        {
            XY_LOG_ERROR("Failed to get version from consumer");
        }
        else
        {
            m_xy_str_opt[STRING_CONSUMER_VERSION] = CStringW(str, len);
            LocalFree(str);
        }
    }
    SIZE originalVideoSize;
    GET_PARAM_FROM_CONSUMER(m_consumer->GetSize, "originalVideoSize", &originalVideoSize);
    if (originalVideoSize.cx==0 || originalVideoSize.cy==0)
    {
        return E_UNEXPECTED;
    }

    SIZE arAdjustedVideoSize;
    GET_PARAM_FROM_CONSUMER(m_consumer->GetSize, "arAdjustedVideoSize", &arAdjustedVideoSize);

    RECT videoOutputRect;
    GET_PARAM_FROM_CONSUMER(m_consumer->GetRect, "videoOutputRect", &videoOutputRect);
    if (videoOutputRect.right<=videoOutputRect.left || videoOutputRect.bottom<=videoOutputRect.top)
    {
        return E_UNEXPECTED;
    }

    RECT subtitleTargetRect;
    GET_PARAM_FROM_CONSUMER(m_consumer->GetRect, "subtitleTargetRect", &subtitleTargetRect);
    if (subtitleTargetRect.right<=subtitleTargetRect.left || subtitleTargetRect.bottom<=subtitleTargetRect.top)
    {
        return E_UNEXPECTED;
    }

    LPWSTR str;
    int len;
    CStringW consumer_yuv_matrix = m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX];
    hr = m_consumer->GetString("yuvMatrix", &str, &len);
    if (FAILED(hr)) {
        XY_LOG_WARN("Failed to get yuvMatrix from consumer.");
    }
    else
    {
        consumer_yuv_matrix = CStringW(str, len);
        LocalFree(str);
    }

    int consumer_supported_levels = 0;
    hr = m_consumer->GetInt("supportedLevels", &consumer_supported_levels);
    if (FAILED(hr))
    {
        XY_LOG_INFO("Failed to get supportedLevels from consumer");
        consumer_supported_levels = 0;
    }

    ULONGLONG rt_fps;
    hr = m_consumer->GetUlonglong("frameRate", &rt_fps);
    if (FAILED(hr))
    {
        XY_LOG_ERROR("Failed to get fps from consumer.");
        rt_fps = 10000000.0/24.0;
    }
    //fix me: is it right?
    //fix me: use REFERENCE_TIME instead?
    double fps = 10000000.0/rt_fps;
    if (m_external_subtitle)
        fps /= m_playback_rate; // external subtitles advance rate * frame duration per frame
    bool update_subtitle = false;
    //bool clear_consumer = false;

    if (m_xy_size_opt[SIZE_ORIGINAL_VIDEO]!=originalVideoSize)
    {
        XY_LOG_INFO("Size original video changed from "<<m_xy_size_opt[SIZE_ORIGINAL_VIDEO]
            <<" to "<<originalVideoSize);
        m_xy_size_opt[SIZE_ORIGINAL_VIDEO] = originalVideoSize;
        update_subtitle = true;
    }
    if (m_xy_size_opt[SIZE_AR_ADJUSTED_VIDEO]!=arAdjustedVideoSize)
    {
        XY_LOG_INFO("Size AR adjusted video changed from "<<m_xy_size_opt[SIZE_AR_ADJUSTED_VIDEO]
            <<" to "<<arAdjustedVideoSize);
        m_xy_size_opt[SIZE_AR_ADJUSTED_VIDEO] = arAdjustedVideoSize;
        update_subtitle = true;
    }
    if (m_xy_rect_opt[RECT_VIDEO_OUTPUT]!=videoOutputRect)
    {
        XY_LOG_INFO("Video output rect changed from "<<m_xy_rect_opt[RECT_VIDEO_OUTPUT]
            <<" to "<<videoOutputRect);
        m_xy_rect_opt[RECT_VIDEO_OUTPUT] =videoOutputRect;
        update_subtitle = true;
    }
    if (m_xy_rect_opt[RECT_SUBTITLE_TARGET]!=subtitleTargetRect)
    {
        XY_LOG_INFO("Subtitle target rect changed from "<<m_xy_rect_opt[RECT_SUBTITLE_TARGET]
            <<" to "<<subtitleTargetRect);
        m_xy_rect_opt[RECT_SUBTITLE_TARGET] =subtitleTargetRect;
        update_subtitle = true;
    }
    if (m_xy_double_opt[DOUBLE_FPS]!=fps)
    {
        XY_LOG_INFO("FPS changed from "<<m_xy_double_opt[DOUBLE_FPS]
            <<" to "<<fps);
        hr = XySetDouble(DOUBLE_FPS, fps);
        CHECK_N_LOG(hr, "Failed to set option");
        ASSERT(SUCCEEDED(hr));
    }
    if (m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX]!=consumer_yuv_matrix) {
        XY_LOG_INFO(L"Consumer yuv matrix changed from "<<m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].GetString()
        <<L" to "<<consumer_yuv_matrix.GetString());
        m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX] = consumer_yuv_matrix;
        update_subtitle = true;
        //clear_consumer = true;
    }
    if (m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]!=consumer_supported_levels)
    {
        XY_LOG_INFO("Consumer supportedLevels changed from "<<m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]
            <<" to "<<consumer_supported_levels);
        m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS] = consumer_supported_levels;
        update_subtitle = true;
        //clear_consumer = true;
    }

    if (update_subtitle)
    {
        UpdateSubtitle(false);
        //if (clear_consumer)
        //{
    	//    m_consumer->Clear();
        //}
    }
    return hr;
}

#define MAXPREFLANGS 5

int XySubFilter::FindPreferedLanguage( bool fHideToo /*= true*/ )
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(fHideToo));
    HRESULT hr = NOERROR;
    AFX_MANAGE_STATE(AfxGetStaticModuleState());

    int nLangs = 0;
    hr = get_LanguageCount(&nLangs);
    CHECK_N_LOG(hr, "Failed to get option");

    if(nLangs <= 0) {
        XY_LOG_WARN("There is NO languages yet");
        return(0);
    }

    for(int i = 0; i < MAXPREFLANGS; i++)
    {
        CString tmp;
        tmp.Format(IDS_RL_LANG, i);

        CString lang = theApp.GetProfileString(ResStr(IDS_R_PREFLANGS), tmp);

        if(!lang.IsEmpty())
        {
            for(int ret = 0; ret < nLangs; ret++)
            {
                CString l;
                WCHAR* pName = NULL;
                hr = get_LanguageName(ret, &pName);
                CHECK_N_LOG(hr, "Failed to get option");

                l = pName;
                CoTaskMemFree(pName);

                if(!l.CompareNoCase(lang)) return(ret);
            }
        }
    }

    return(0);
}

void XySubFilter::UpdatePreferedLanguages(CString l)
{
    XY_LOG_INFO(l);
    AFX_MANAGE_STATE(AfxGetStaticModuleState());

    CString langs[MAXPREFLANGS+1];

    int i = 0, j = 0, k = -1;
    for(; i < MAXPREFLANGS; i++)
    {
        CString tmp;
        tmp.Format(IDS_RL_LANG, i);

        langs[j] = theApp.GetProfileString(ResStr(IDS_R_PREFLANGS), tmp);

        if(!langs[j].IsEmpty())
        {
            if(!langs[j].CompareNoCase(l)) k = j;
            j++;
        }
    }

    if(k == -1)
    {
        langs[k = j] = l;
        j++;
    }

    // move the selected to the top of the list

    while(k > 0)
    {
        CString tmp = langs[k]; langs[k] = langs[k-1]; langs[k-1] = tmp;
        k--;
    }

    // move "Hide subtitles" to the last position if it wasn't our selection

    CString hidesubs;
    hidesubs.LoadString(IDS_M_HIDESUBTITLES);

    for(k = 1; k < j; k++)
    {
        if(!langs[k].CompareNoCase(hidesubs)) break;
    }

    while(k < j-1)
    {
        CString tmp = langs[k]; langs[k] = langs[k+1]; langs[k+1] = tmp;
        k++;
    }

    for(i = 0; i < j; i++)
    {
        CString tmp;
        tmp.Format(IDS_RL_LANG, i);

        theApp.WriteProfileString(ResStr(IDS_R_PREFLANGS), tmp, langs[i]);
    }
}

void XySubFilter::AddSubStream(ISubStream* pSubStream)
{
    XY_LOG_INFO(pSubStream);
    CAutoLock cAutolock(&m_csFilter);
	if (auto rts = dynamic_cast<CRenderedTextSubtitle*>(pSubStream)) {
		rts->SetLibassRenderOptions(GetLibassRenderOptions());
	}

    POSITION pos = m_pSubStreams.Find(pSubStream);
    if(!pos)
    {
        m_pSubStreams.AddTail(pSubStream);
        m_fIsSubStreamEmbeded.AddTail(true);//todo: fix me
    }

    int len = m_pSubtitleInputPin.GetCount();
    for(unsigned i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
        if(m_pSubtitleInputPin[i]->IsConnected()) len--;

    if(len == 0)
    {
        HRESULT hr = S_OK;
        auto pin = DEBUG_NEW SubtitleInputPin2(this, m_pLock, &m_csFilter, &hr);
        pin->m_render_backend = NormalizeBackend(m_xy_int_opt[INT_SUBTITLE_RENDER_BACKEND]);
        pin->m_text_renderer_mode = NormalizeTextRendererMode(m_xy_int_opt[INT_TEXT_RENDERER_MODE]);
        pin->m_vsfilter_compatibility_mode = NormalizeVsFilterCompatibilityMode(m_xy_int_opt[INT_VSFILTER_COMPATIBILITY_MODE]);
        pin->m_libass_options = GetLibassRenderOptions();
        pin->m_csri_loader = m_csri_loader;
        m_pSubtitleInputPin.Add(pin);
    }
    UpdateSubtitle(false);
}

void XySubFilter::RemoveSubStream(ISubStream* pSubStream)
{
    XY_LOG_INFO(pSubStream);
    CAutoLock cAutolock(&m_csFilter);

    POSITION pos = m_pSubStreams.GetHeadPosition();
    POSITION pos2 = m_fIsSubStreamEmbeded.GetHeadPosition();
    while(pos!=NULL)
    {
        if( m_pSubStreams.GetAt(pos)==pSubStream )
        {
            m_pSubStreams.RemoveAt(pos);
            m_fIsSubStreamEmbeded.RemoveAt(pos2);
            break;
        }
        else
        {
            m_pSubStreams.GetNext(pos);
            m_fIsSubStreamEmbeded.GetNext(pos2);
        }
    }
    UpdateSubtitle(false);
}

HRESULT XySubFilter::CheckInputType( const CMediaType* pmt )
{
    CAutoLock cAutolock(&m_csFilter);
    bool accept_embedded = m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL]==LOADLEVEL_ALWAYS ||
        (m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL]!=LOADLEVEL_DISABLED && m_xy_bool_opt[BOOL_LOAD_SETTINGS_EMBEDDED]);
    return accept_embedded ? S_OK : E_NOT_SET;
}

HRESULT XySubFilter::GetIsEmbeddedSubStream( int iSelected, bool *fIsEmbedded )
{
    CAutoLock cAutolock(&m_csFilter);

    HRESULT hr = E_INVALIDARG;
    if (!fIsEmbedded)
    {
        return S_FALSE;
    }

    int i = iSelected;
    *fIsEmbedded = false;

    POSITION pos = m_pSubStreams.GetHeadPosition();
    POSITION pos2 = m_fIsSubStreamEmbeded.GetHeadPosition();
    while(i >= 0 && pos)
    {
        CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
        bool isEmbedded = m_fIsSubStreamEmbeded.GetNext(pos2);
        if(i < pSubStream->GetStreamCount())
        {
            hr = NOERROR;
            *fIsEmbedded = isEmbedded;
            break;
        }

        i -= pSubStream->GetStreamCount();
    }
    return hr;
}

HRESULT XySubFilter::GetSubStreamName(int iSelected, WCHAR** ppName)
{
    CAutoLock cAutolock(&m_csFilter);

    HRESULT hr = E_INVALIDARG;
    if (!ppName)
    {
        return S_FALSE;
    }

    int i = iSelected;

    POSITION pos = m_pSubStreams.GetHeadPosition();
    while (i >= 0 && pos)
    {
        CComPtr<ISubStream> pSubStream = m_pSubStreams.GetNext(pos);
        if (i < pSubStream->GetStreamCount())
        {
            hr = NOERROR;
            pSubStream->GetStreamInfo(i, ppName, NULL);
            break;
        }

        i -= pSubStream->GetStreamCount();
    }
    return hr;
}

bool XySubFilter::LoadExternalSubtitle(IFilterGraph* pGraph)
{
    XY_LOG_INFO(pGraph);

    CAutoLock cAutolock(&m_csFilter);
    bool fRet = false;
    HRESULT hr = NOERROR;
    int level;
    bool load_external, load_web, load_embedded;
    hr = get_LoadSettings(&level, &load_external, &load_web, &load_embedded);
    if (FAILED(hr))
    {
        XY_LOG_ERROR("Failed to get option");
        return false;
    }

    if(level < 0 || level >= LOADLEVEL_COUNT || level==LOADLEVEL_DISABLED) {
        XY_LOG_DEBUG("Disabled by load setting: "<<XY_LOG_VAR_2_STR(level));
        return false;
    }

    if(level == LOADLEVEL_ALWAYS)
        load_external = load_web = load_embedded = true;

    // find file name

    CStringW fn;

    BeginEnumFilters(pGraph, pEF, pBF)
    {
        if(CComQIPtr<IFileSourceFilter> pFSF = pBF)
        {
            LPOLESTR fnw = NULL;
            if(!pFSF || FAILED(pFSF->GetCurFile(&fnw, NULL)) || !fnw)
                continue;
            fn = CString(fnw);
            CoTaskMemFree(fnw);
            break;
        }
    }
    EndEnumFilters;
    XY_LOG_INFO(L"fn:"<<fn.GetString());
    if((load_external || load_web) && (load_web || !(wcsstr(fn, L"http://") || wcsstr(fn, L"mms://"))))
    {
        bool fTemp = m_xy_bool_opt[BOOL_HIDE_SUBTITLES];
        fRet = !fn.IsEmpty() && SUCCEEDED(put_FileName((LPWSTR)(LPCWSTR)fn))
            || SUCCEEDED(put_FileName(L"c:\\tmp.srt"));
        if(fTemp) m_xy_bool_opt[BOOL_HIDE_SUBTITLES] = true;
    }

    return fRet;
}

HRESULT IsPinConnected(IPin *pPin, bool *pResult)
{
    CComPtr<IPin> pTmp = NULL;
    HRESULT hr = pPin->ConnectedTo(&pTmp);
    if (SUCCEEDED(hr))
    {
        *pResult = true;
    }
    else if (hr == VFW_E_NOT_CONNECTED)
    {
        // The pin is not connected. This is not an error for our purposes.
        *pResult = false;
        hr = S_OK;
    }

    return hr;
}

HRESULT XySubFilter::GetRidOfVSFilter()
{
    XY_LOG_INFO("Remove VSFilter from the graph.");
    HRESULT hr = NOERROR;
    CComPtr<IBaseFilter> pBF;
    CComPtr<IPin> video_input_pin,video_output_pin;
    while((pBF=FindFilter(__uuidof(CDirectVobSubFilter2), m_pGraph)) || 
          (pBF=FindFilter(__uuidof(CDirectVobSubFilter ), m_pGraph)))
    {
        BeginEnumPins(pBF, pEP, pPin)
        {
            PIN_DIRECTION dir;
            CComPtr<IPin> pPinTo;

            hr = pPin->QueryDirection(&dir);
            if (FAILED(hr))
            {
                XY_LOG_FATAL("Failed to QueryDirection.");
                return hr;
            }
            if (dir==PINDIR_OUTPUT)
            {
                if (SUCCEEDED(pPin->ConnectedTo(&video_input_pin)))
                {
                    m_pGraph->Disconnect(video_input_pin);
                    m_pGraph->Disconnect(pPin);
                }
            }
            else/*PINDIR_INPUT*/
            {
                if (SUCCEEDED(pPin->ConnectedTo(&pPinTo)))
                {
                    m_pGraph->Disconnect(pPinTo);
                    m_pGraph->Disconnect(pPin);
                    bool is_video_pin = false;
                    BeginEnumMediaTypes(pPinTo, pEM, pmt)
                    {
                        if (pmt->majortype == MEDIATYPE_Video)
                        {
                            is_video_pin = true;
                            break;
                        }
                    }
                    EndEnumMediaTypes(pmt)
                    if (is_video_pin)
                    {
                        video_output_pin = pPinTo;
                    }
                    else if (GetPinCount()>0)
                    {
                        m_pGraph->ConnectDirect(pPinTo, GetPin(m_pSubtitleInputPin.GetCount()-1), NULL);
                    }
                }
            }
        }
        EndEnumPins
        if (video_input_pin && video_output_pin)
        {
            m_pGraph->ConnectDirect(video_input_pin, video_output_pin, NULL);
        }
        hr = m_pGraph->RemoveFilter(pBF);
        if (FAILED(hr))
        {
            XY_LOG_FATAL("Failed to remove filter");
            return hr;
        }
    }
    return hr;
}

HRESULT XySubFilter::StartStreaming()
{
    XY_LOG_INFO("");
    CAutoLock cAutolock(&m_csFilter);

    /* WARNING: calls to m_pGraph member functions from within this function will generate deadlock with Haali
     * Video Renderer in MPC. Reason is that CAutoLock's variables in IFilterGraph functions are overriden by
     * CFGManager class.
     */

    m_fLoading = false;

    m_tbid.fRunOnce = true;

    return S_OK;
}

HRESULT XySubFilter::FindAndConnectConsumer(IFilterGraph* pGraph)
{
    XY_LOG_INFO(pGraph);
    HRESULT hr = NOERROR;
    CComPtr<ISubRenderConsumer> consumer;
    ULONG meric = 0;


    CAutoLock cAutolock(&m_csFilter);
    if(pGraph)
    {
        BeginEnumFilters(pGraph, pEF, pBF)
        {
            if(pBF != (IBaseFilter*)this)
            {
                CComQIPtr<ISubRenderConsumer> new_consumer(pBF);
                CLSID filterID;
				hr = pBF->GetClassID(&filterID);
				
				if(!new_consumer && filterID == CLSID_EnhancedVideoRenderer)
				{
					//EVR wouldn't implement ISubRenderConsumer itself, but a custom presenter might.
					CComQIPtr<IMFGetService> evrservices(pBF);
					if(evrservices)
					{
						ISubRenderConsumer * tmpCI = NULL;
						HRESULT hrevr = evrservices->GetService(MR_VIDEO_RENDER_SERVICE, __uuidof(ISubRenderConsumer), (LPVOID*)&tmpCI);
						if(tmpCI)
						{
							CComQIPtr<ISubRenderConsumer> tmpconsumer(tmpCI);
							new_consumer = tmpconsumer;
							SAFE_RELEASE(tmpCI);
						}
					}
				}

                if (new_consumer)
                {
                    ULONG new_meric = 0;
                    HRESULT hr2 = new_consumer->GetMerit(&new_meric);
                    if (SUCCEEDED(hr2))
                    {
                        if (meric < new_meric)
                        {
                            consumer = new_consumer;
                            meric = new_meric;
                        }
                    }
                    else
                    {
                        XY_LOG_ERROR("Failed to get meric from consumer. "<<XY_LOG_VAR_2_STR(pBF));
                        if (!consumer)
                        {
                            XY_LOG_WARN("No consumer found yet.");
                            consumer = new_consumer;
                        }
                    }
					m_consumer = consumer;
					hr = UpdateParamFromConsumer(true);
                }
            }
        }
        EndEnumFilters;//Add a ; so that my editor can do a correct auto-indent
        if (consumer)
        {
            m_consumer = consumer;
            hr = UpdateParamFromConsumer(true);
            if (FAILED(hr))
            {
                XY_LOG_WARN("Failed to read consumer field.");
            }
            hr = consumer->Connect(this);
            if (FAILED(hr))
            {
                XY_LOG_ERROR("Failed to connect "<<XY_LOG_VAR_2_STR(consumer)<<XY_LOG_VAR_2_STR(hr));
                m_consumer = NULL;
                return hr;
            }
            XY_LOG_INFO("Connected with "<<XY_LOG_VAR_2_STR(consumer)<<" "
                <<DumpConsumerInfo().GetString()<<" as "<<DumpProviderInfo().GetString());

            //update filter info string
            do {
                LPWSTR consumer_name = NULL;
                int name_len = 0;
                hr = m_consumer->GetString("name", &consumer_name, &name_len);
                if (FAILED(hr))
                {
                    LocalFree(consumer_name);
                    XY_LOG_WARN("Failed to get consumer name.");
                    break;
                }
                m_filter_info_string.Format(L"%s (=> %s)", m_xy_str_opt[STRING_NAME].GetString(), consumer_name);
                LocalFree(consumer_name);
            } while(0);

            if(!m_hSystrayThread && !m_xy_bool_opt[BOOL_HIDE_TRAY_ICON])
            {
                m_tbid.graph = m_pGraph;
                m_tbid.dvs = this;

                m_hSystrayThread = ::CreateSystray(&m_tbid);
                XY_LOG_INFO("Systray thread created "<<m_hSystrayThread);
            }
        }
        else
        {
            XY_LOG_INFO("No consumer found.");
            hr = S_FALSE;
        }
    }
    else
    {
        XY_LOG_ERROR("Unexpected parameter. "<<"pGraph:"<<(void*)pGraph);
        hr = E_INVALIDARG;
    }
    return hr;
}

void XySubFilter::UpdateLanguageCount()
{
    CAutoLock cAutolock(&m_csFilter);

    int tmp = 0;
    POSITION pos = m_pSubStreams.GetHeadPosition();
    while(pos) {
        tmp += m_pSubStreams.GetNext(pos)->GetStreamCount();
    }
    m_xy_int_opt[INT_LANGUAGE_COUNT] = tmp;
}

CStringW XySubFilter::DumpProviderInfo()
{
    CAutoLock cAutoLock(&m_csProviderFields);
    CStringW strTemp;
    strTemp.Format(L"name:'%ls' version:'%ls' yuvMatrix:'%ls' outputLevels:'%ls' combineBitmaps:%ls",
        m_xy_str_opt[STRING_NAME]      , m_xy_str_opt[STRING_VERSION],
        m_xy_str_opt[STRING_YUV_MATRIX], m_xy_str_opt[STRING_OUTPUT_LEVELS],
        m_xy_bool_opt[BOOL_COMBINE_BITMAPS]?L"True":L"False");
    return strTemp;
}

CStringW XySubFilter::DumpConsumerInfo()
{
    CAutoLock cAutolock(&m_csFilter);
    CStringW strTemp;
    strTemp.Format(L"name:'%ls' version:'%ls' yuvMatrix:'%ls' supportedLevels:'%d'",
        m_xy_str_opt[STRING_CONNECTED_CONSUMER], m_xy_str_opt[STRING_CONSUMER_VERSION],
        m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX], m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]);
    return strTemp;
}

HRESULT XySubFilter::ConfigureCsriRenderer(const CStringW& path)
{
    CAutoLock cAutolock(&m_csFilter);

    if (!m_csri_loader) {
        return E_FAIL;
    }

    CStringW normalized(path);
    normalized.Trim();

    if (normalized.CompareNoCase(m_loaded_csri_lib_path) == 0) {
        return S_OK;
    }

    if (normalized.IsEmpty()) {
        XY_LOG_INFO(L"CSRI renderer unloaded (previous: " << m_loaded_csri_lib_path.GetString() << L")");
        m_csri_loader->unload();
        m_loaded_csri_lib_path.Empty();
        return S_OK;
    }

    if (m_csri_loader->load(normalized)) {
        m_loaded_csri_lib_path = normalized;
        XY_LOG_INFO(L"CSRI renderer loaded from " << normalized.GetString());
        return S_OK;
    }

    m_loaded_csri_lib_path.Empty();
    return E_FAIL;
}
