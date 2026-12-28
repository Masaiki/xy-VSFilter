#include "stdafx.h"
#include "xy_sub_filter.h"
#include "DirectVobSubFilter.h"
#include "VSFilter.h"
#include "DirectVobSubPropPage.h"
#include "SubtitleInputPin2.h"
#include "../../../subtitles/xy_bitmap.h"
#include "../../../subtitles/hdmv_subtitle_provider.h"
#include "../../../subtitles/XSUBSubtitle.h"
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
#include <limits>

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

static constexpr REFERENCE_TIME UnknownMediaPosition = std::numeric_limits<REFERENCE_TIME>::lowest();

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

XySubFilter::XySubFilter( LPUNKNOWN punk, 
    HRESULT* phr, const GUID& clsid /*= __uuidof(XySubFilter)*/ )
    : CBaseFilter(NAME("XySubFilter"), punk, &m_csFilter, clsid)
    , CDVS4XySubFilter(XyVobFilterOptions, &m_csFilter)
    , SubRenderOptionsImpl(::options, this)
    , m_not_first_pause(false)
    , m_hSystrayThread(0)
    , m_context_id(0)
    , m_last_requested(-1)
    , m_segment_start(0)
    , m_playback_rate(1.0)
    , m_paused_stream_time(0)
    , m_paused_position(UnknownMediaPosition)
    , m_workaround_mpc_hc(false)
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

    auto pin = DEBUG_NEW SubtitleInputPin2(this, m_pLock, &m_csFilter, phr);
    ConfigureSubtitlePin(*pin);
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

    if (!CAMThread::Create() && phr) *phr = E_FAIL;
}

XySubFilter::~XySubFilter()
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    m_watcher.Stop();
    CAMThread::Close();

    for(unsigned i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
        delete m_pSubtitleInputPin[i];

    m_sub_provider = NULL;
    ::DeleteSystray(&m_hSystrayThread, &m_tbid);
    m_streams.Clear();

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
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this)<<" pGraph:"<<(void*)pGraph);
    if (!pGraph)
    {
        HRESULT hr;
        {
            CAutoLock lock(&m_csFilter);
            hr = CBaseFilter::JoinFilterGraph(nullptr, pName);
            m_workaround_mpc_hc = false;
            m_not_first_pause = false;
            m_fLoading = true;
            m_connectAfterTransition = false;
        }
        Disconnect();
        ::DeleteSystray(&m_hSystrayThread, &m_tbid);
        return hr;
    }

    bool getRidOfVSFilter, acceptEmbedded;
    {
        CAutoLock lock(&m_csFilter);
        getRidOfVSFilter = m_xy_bool_opt[BOOL_GET_RID_OF_VSFILTER];
        acceptEmbedded = IsEmbeddedLoadEnabled();
    }

    bool foundVSFilter = false;
    BeginEnumFilters(pGraph, pEF, pBF)
    {
        if (pBF == static_cast<IBaseFilter*>(this)) continue;
        if (CComQIPtr<IXySubFilterGraphMutex>(pBF)) return E_FAIL;
        CLSID clsid;
        if (SUCCEEDED(pBF->GetClassID(&clsid)) &&
            (clsid == __uuidof(CDirectVobSubFilter) || clsid == __uuidof(CDirectVobSubFilter2))) {
            if (!getRidOfVSFilter) return E_FAIL;
            foundVSFilter = true;
        }
    }
    EndEnumFilters;

    CString appName = theApp.m_AppName;
    bool workaroundMpcHc = false;
    if (appName.MakeLower().Find(_T("mpc-hc")) == 0)
    {
        bool foundSubtitlePin = false;
        if (acceptEmbedded) {
            CComPtr<IBaseFilter> pBF;
            for (size_t i = 0; i < m_known_source_filters_guid.GetCount(); ++i) {
                if ((pBF = FindFilter(m_known_source_filters_guid[i], pGraph))) break;
            }
            BeginEnumPins(pBF, pEP, pPin)
            {
                BeginEnumMediaTypes(pPin, pEM, pmt)
                {
                    if (IsSubtitleMediaType(*pmt)) {
                        foundSubtitlePin = true;
                        break;
                    }
                }
                EndEnumMediaTypes(pmt);
                if (foundSubtitlePin) break;
            }
            EndEnumPins
        }
        workaroundMpcHc = !foundSubtitlePin;
    }

    HRESULT hr;
    {
        CAutoLock lock(&m_csFilter);
        m_workaround_mpc_hc = workaroundMpcHc;
        hr = CBaseFilter::JoinFilterGraph(pGraph, pName);
    }
    if (FAILED(hr)) return hr;
    if (foundVSFilter && FAILED(GetRidOfVSFilter(pGraph))) {
        XY_LOG_ERROR("Failed to get rid of VSFilter");
        return E_FAIL;
    }
    LoadExternalSubtitle(pGraph);
    return hr;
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
    // CBaseFilter::Run calls Pause under m_csFilter when starting from stopped.
    // Prepare the graph before entering the base class's locked transition.
    bool stopped;
    {
        CAutoLock lock(&m_csFilter);
        stopped = m_State == State_Stopped;
    }
    if (stopped) {
        HRESULT hr = Pause();
        if (FAILED(hr)) return hr;
    }
    // On a plain resume stream time continues from where it paused; after a seek
    // or rate change, even one done while paused, it restarts from zero.
    HRESULT hr;
    bool updateSegment;
    {
        CAutoLock lock(&m_csFilter);
        if (m_State == State_Stopped) return VFW_E_WRONG_STATE;
        hr = CBaseFilter::Run(tStart);
        CRefTime now;
        const auto tolerance = std::min<REFERENCE_TIME>(1000000, m_paused_stream_time / 2);
        updateSegment = SUCCEEDED(hr) && SUCCEEDED(StreamTime(now))
            && (now <= 0 || now < m_paused_stream_time - tolerance);
    }
    if (updateSegment) UpdateSegment();
    return hr;
}

static REFERENCE_TIME ReadGraphPosition(IFilterGraph* graph)
{
    CComQIPtr<IMediaSeeking> seeking = graph;
    REFERENCE_TIME position;
    if (seeking && seeking->GetCurrentPosition(&position) == S_OK) return position;
    return UnknownMediaPosition;
}

STDMETHODIMP XySubFilter::Pause()
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    // Players stop the graph to seek or change the rate; frames are requested
    // before Run, so pick up the new segment here.
    bool stopped;
    CComPtr<IFilterGraph> pausingGraph;
    {
        CAutoLock lock(&m_csFilter);
        stopped = m_State == State_Stopped;
        if (m_State == State_Running && m_playback_rate != 1.0) pausingGraph = m_pGraph;
    }
    if (stopped) UpdateSegment();
    const auto pausedPosition = ReadGraphPosition(pausingGraph);

    CComPtr<IFilterGraph> graph;
    bool loadEmbedded, hasStreams;
    {
        CAutoLock lock(&m_csFilter);
        if (m_State == State_Running) {
            CRefTime now;
            if (SUCCEEDED(StreamTime(now))) m_paused_stream_time = now;
            m_paused_position = pausingGraph == m_pGraph ? pausedPosition : UnknownMediaPosition;
        }
        if (m_not_first_pause) {
            return m_fLoading ? VFW_E_WRONG_STATE : CBaseFilter::Pause();
        }

        m_not_first_pause = true;
        graph = m_pGraph;
        loadEmbedded = IsPotPlayerProcess() && IsEmbeddedLoadEnabled();
        hasStreams = !m_streams.Sources().empty() || m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL] == LOADLEVEL_ALWAYS;
    }

    // An embedded-only file can have no streams until PotPlayer's pins are
    // reconnected. Only take those pins if a consumer can display them.
    const bool needsConsumer = graph && (hasStreams || (loadEmbedded && HasSubtitleOutputPin(graph)));
    if (needsConsumer && FindAndConnectConsumer(graph) == S_OK && loadEmbedded)
        ConnectPotPlayerSubtitlePins(graph);

    CAutoLock lock(&m_csFilter);
    if (graph != m_pGraph) return VFW_E_WRONG_STATE;
    if (needsConsumer && !m_consumer && m_consumerTransition == ConsumerTransition::Idle) {
        m_filter_info_string.Format(L"%s (=> !!!)", m_xy_str_opt[STRING_NAME].GetString());
        XY_LOG_ERROR("Failed to find and connect a consumer");
    }
    m_fLoading = false;
    m_tbid.fRunOnce = true;
    return CBaseFilter::Pause();
}

// Only valid while stream time is zero, i.e. at the start of a segment.
void XySubFilter::UpdateSegment()
{
    CComPtr<IFilterGraph> graph;
    {
        CAutoLock lock(&m_csFilter);
        graph = m_pGraph;
    }
    // Seeking can call into the renderer, whose threads take m_csFilter.
    CComQIPtr<IMediaSeeking> seeking = graph;
    LONGLONG pos;
    double rate;
    if (!seeking || FAILED(seeking->GetRate(&rate)) || rate <= 0 || FAILED(seeking->GetCurrentPosition(&pos)))
        return;
    CAutoLock lock(&m_csFilter);
    if (graph != m_pGraph) return;
    m_segment_start = pos;
    m_playback_rate = rate;
    m_paused_stream_time = 0;
    m_paused_position = pos;
}

//
// XyOptionsImpl
//

HRESULT XySubFilter::DoSetField(unsigned field, const void* value)
{
    HRESULT hr = DirectVobSubImpl::DoSetField(field, value);
    if (field == STRING_FILE_NAME && hr == S_OK) {
        CComPtr<IFilterGraph> graph;
        {
            CAutoLock lock(&m_csFilter);
            if (!m_fLoading && !m_consumer) graph = m_pGraph;
        }
        if (graph && FAILED(FindAndConnectConsumer(graph)))
            XY_LOG_INFO("Failed to find and connect a consumer after opening subtitles");
    }
    return hr;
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
        m_context_id++;
        break;
    case BOOL_OVERRIDE_PLACEMENT:
    case SIZE_PLACEMENT_PERC:
    case BOOL_FORCE_DEFAULT_STYLE:
        m_context_id++;
        UpdateSubtitle();
        break;
    case BOOL_HIDE_SUBTITLES:
        UpdateSubtitle();
        break;
    case BOOL_VOBSUBSETTINGS_BUFFER:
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
    case INT_VSFILTER_COMPACT_RGB_CORRECTION:
    case INT_RGB_OUTPUT_TV_LEVEL:
    case INT_COLOR_SPACE:
    case INT_YUV_RANGE:
        UpdateSubtitle();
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
        if (auto* rts = m_streams.Text())
            rts->m_render_settings.subpixel.SetSubpixelLevel(m_xy_int_opt[field]);
        m_context_id++;
        InvalidateSubtitle();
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
        UpdateSubtitle();
        m_context_id++;
        break;
    default:
        if (UpdateRendererOption(field, m_pSubtitleInputPin, m_streams)) {
            m_context_id++;
            InvalidateSubtitle();
        }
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
            CAutoLock lock(&m_csFilter);
            *static_cast<int*>(value) = m_streams.LanguageCount();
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
            CAutoLock lock(&m_csFilter);
            return m_streams.StyleCount(static_cast<int*>(value));
        }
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
    CAutoLock lock(&m_csFilter);
    return m_streams.ActualBackend();
}

//
// IXyOptions
//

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
            CRenderedTextSubtitle * rts = m_streams.Text();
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
HRESULT XySubFilter::GetCurStyles(SubStyle styles[], int count)
{
    CAutoLock lock(&m_csFilter);
    return m_streams.GetStyles(styles, count);
}

HRESULT XySubFilter::SetCurStyles(const SubStyle styles[], int count)
{
    CAutoLock lock(&m_csFilter);
    return ApplyStyleEdits(m_streams.Text(), styles, count);
}

//
// IDirectVobSub
//
STDMETHODIMP XySubFilter::get_LanguageName(int language, WCHAR** name)
{
    CAutoLock lock(&m_csFilter);
    return m_streams.LanguageName(language, name);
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
        UpdateSubtitle();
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
                hr = get_LanguageName(i, &subName);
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

DWORD XySubFilter::ThreadProc()
{
    return m_watcher.Run(m_csFilter, *this, [this] { return Open(true); });
}

//
// ISubRenderProvider
//

STDMETHODIMP XySubFilter::RequestFrame( REFERENCE_TIME start, REFERENCE_TIME stop, LPVOID context )
{
    TRACE_RENDERER_REQUEST_TIMING("Look up subpic for start:"<<start
        <<"("<<ReftimeToCString(start)<<")"
        <<" stop:"<<stop<<"("<<ReftimeToCString(stop)<<XY_LOG_VAR_2_STR((int)context));

    HRESULT hr;

    CComPtr<IFilterGraph> pausedGraph;
    REFERENCE_TIME previousPausedPosition = UnknownMediaPosition;
    {
        CAutoLock lock(&m_csFilter);
        if (m_State == State_Paused && m_playback_rate != 1.0 && m_streams.UsesMediaTime()) {
            pausedGraph = m_pGraph;
            previousPausedPosition = m_paused_position;
        }
    }
    // A seek can deliver a still frame without another Pause or Run call.
    // Query the selected media position without holding either filter lock.
    const auto pausedPosition = ReadGraphPosition(pausedGraph);

    CComPtr<ISubRenderConsumer> consumer;
    CComPtr<IXySubRenderFrame> sub_render_frame;
    {
        CAutoLock cAutoLock(&m_csFilter);

        if (!m_pGraph || !m_consumer)
            return VFW_E_WRONG_STATE;
        consumer = m_consumer;
        hr = UpdateParamFromConsumer(consumer);
        if (FAILED(hr))
        {
            XY_LOG_ERROR("Failed to get parameters from consumer.");
            return hr;
        }

        REFERENCE_TIME media_start = start;
        if (m_streams.UsesMediaTime() && m_playback_rate != 1.0)
        {
            const auto mediaTime = [&](REFERENCE_TIME segmentStart) {
                return segmentStart + static_cast<REFERENCE_TIME>((start - segmentStart) * m_playback_rate);
            };
            media_start = mediaTime(m_segment_start);
            if (m_State == State_Paused && pausedGraph == m_pGraph && pausedPosition != UnknownMediaPosition
                && previousPausedPosition == m_paused_position) {
                if (m_paused_position == UnknownMediaPosition) {
                    m_paused_position = pausedPosition;
                } else if (pausedPosition != m_paused_position && stop > start) {
                    // A paused seek can start a new segment without another Pause.
                    // A request close to the new cursor can identify the first
                    // frame of the new segment. Keep the offset within that frame.
                    const auto frame = static_cast<REFERENCE_TIME>((stop - start) / std::min<double>(1.0, m_playback_rate));
                    const auto firstFrameOffset = std::abs(start - pausedPosition);
                    if (firstFrameOffset <= frame && std::abs(media_start - pausedPosition) > firstFrameOffset + frame) {
                        m_segment_start = pausedPosition;
                        m_paused_position = pausedPosition;
                        m_paused_stream_time = 0;
                        media_start = mediaTime(m_segment_start);
                    }
                }
            }
        }
        REFERENCE_TIME subtitleStart = (media_start - 10000i64*m_SubtitleDelay) * m_SubtitleSpeedMul / m_SubtitleSpeedDiv; // no, it won't overflow if we use normal parameters (__int64 is enough for about 2000 hours if we multiply it by the max: 65536 as m_SubtitleSpeedMul)
        REFERENCE_TIME now = subtitleStart; //NOTE: It seems that the physically right way is (start + stop) / 2, but...
        m_last_requested = now;

        if(m_sub_provider)
        {
            auto rts = m_streams.Text();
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
    }

    // Deliver synchronously outside the filter lock. A consumer can disconnect
    // from its callback, or be replaced while the filter lock is released.
    CAutoLock consumer_lock(&m_csConsumer);
    {
        CAutoLock lock(&m_csFilter);
        if (!m_pGraph || consumer != m_consumer) return VFW_E_WRONG_STATE;
    }
    TRACE_RENDERER_REQUEST("Delivering " << XY_LOG_VAR_2_STR(sub_render_frame));
    return consumer->DeliverFrame(start, stop, context, sub_render_frame);
}

STDMETHODIMP XySubFilter::Disconnect( void )
{
    XY_LOG_INFO(XY_LOG_VAR_2_STR(this));
    // Detach before calling the consumer. Disconnect may be reentrant.
    CComPtr<ISubRenderConsumer> consumer;
    {
        // Wait for an in-flight callback before locking the filter. The callback
        // may itself call a provider method that needs m_csFilter.
        CAutoLock consumer_lock(&m_csConsumer);
        CAutoLock lock(&m_csFilter);
        if (m_consumerTransition == ConsumerTransition::Connecting) {
            m_consumerTransition = ConsumerTransition::Cancelled;
        }
        if (!m_consumer) return S_FALSE;
        m_consumerTransition = ConsumerTransition::Disconnecting;
        consumer.Attach(m_consumer.Detach());
        m_xy_str_opt[STRING_CONNECTED_CONSUMER].Empty();
        m_xy_str_opt[STRING_CONSUMER_VERSION].Empty();
        m_filter_info_string = m_xy_str_opt[STRING_NAME];
    }
    if (FAILED(consumer->Disconnect())) {
        XY_LOG_WARN("Failed to disconnect with consumer!");
    }
    FinishConsumerTransition();
    return S_OK;
}

void XySubFilter::FinishConsumerTransition()
{
    CComPtr<IFilterGraph> graph;
    {
        CAutoLock lock(&m_csFilter);
        m_consumerTransition = ConsumerTransition::Idle;
        if (m_connectAfterTransition) {
            m_connectAfterTransition = false;
            graph = m_pGraph;
        }
    }
    if (graph && FAILED(FindAndConnectConsumer(graph))) {
        XY_LOG_WARN("Failed to connect a consumer after the previous connection closed");
    }
}

//
// XySubFilter
//
void XySubFilter::SetYuvMatrix()
{
    CAutoLock cAutolock(&m_csFilter);
    CAutoLock cAutoLock(&m_csProviderFields);
    m_xy_str_opt[STRING_YUV_MATRIX] = L"None";
    if (auto* rts = m_streams.Text()) {
        const auto scriptMatrix = m_streams.ScriptMatrix();
        const auto scriptRange = m_streams.ScriptRange();
        ColorConvTable::YuvMatrixType yuv_matrix = ColorConvTable::BT601;
        ColorConvTable::YuvRangeType  yuv_range  = ColorConvTable::RANGE_TV;
        if ( m_xy_int_opt[INT_COLOR_SPACE]==DirectVobSubImpl::YuvMatrix_AUTO )
        {
            if (scriptMatrix != ColorConvTable::NONE)
            {
                yuv_matrix = scriptMatrix;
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
            if (scriptRange != ColorConvTable::RANGE_NONE)
                yuv_range = scriptRange;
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

        rts->m_render_settings.matrix = yuv_matrix;
        rts->m_render_settings.range = yuv_range;
        rts->m_render_settings.subpixel.SetSubpixelLevel(m_xy_int_opt[INT_SUBPIXEL_POS_LEVEL]);
        const int correction = m_xy_int_opt[INT_VSFILTER_COMPACT_RGB_CORRECTION];
        rts->m_render_settings.compact_correction = correction == RGB_CORRECTION_ALWAYS ||
            (correction == RGB_CORRECTION_AUTO &&
             m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX].CompareNoCase(L"TV.709") == 0 &&
             yuv_matrix == ColorConvTable::BT601 && yuv_range == ColorConvTable::RANGE_TV);
        if (rts->m_render_settings.compact_correction || scriptMatrix == ColorConvTable::NONE)
            return;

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
    }
    else if (dynamic_cast<HdmvSubtitleProvider*>(m_streams.Current())!=NULL
        || dynamic_cast<SupFileSubtitleProvider*>(m_streams.Current())!=NULL)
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
    else if (m_streams.Current())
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

    if (auto* rts = m_streams.Text())
    {
        const int level = m_xy_int_opt[INT_RGB_OUTPUT_TV_LEVEL];
        rts->m_render_settings.tv_level = level == RGB_OUTPUT_LEVEL_FORCE_TV ||
            (level == RGB_OUTPUT_LEVEL_AUTO && m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS] == PREFERED_TV);
        m_xy_str_opt[STRING_OUTPUT_LEVELS] = rts->m_render_settings.tv_level ? L"TV" : L"PC";
    }
    else if (dynamic_cast<HdmvSubtitleProvider*>(m_streams.Current())!=NULL
        || dynamic_cast<SupFileSubtitleProvider*>(m_streams.Current())!=NULL)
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

bool XySubFilter::Open(bool reload)
{
    XY_AUTO_TIMING(TEXT("XySubFilter::Open"));

    HRESULT hr = NOERROR;
    AFX_MANAGE_STATE(AfxGetStaticModuleState());

    CAutoLock cAutolock(&m_csFilter);

    SubtitleFileWatcher::Files files;
    SubtitleStreams next;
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
        const CString& path = ret[i].full_file_name;
        if (files.count(path)) continue;
        const auto stamp = SubtitleFileWatcher::LastWrite(path);
        CStringW ext = PathFindExtensionW(path);
        ext.MakeLower();
        CComPtr<ISubStream> pSubStream;

        if (!pSubStream && ext == L".sup")
        {
            CAutoPtr<SupFileSubtitleProvider> sup(DEBUG_NEW SupFileSubtitleProvider());
            if (sup && sup->Open(path) && sup->GetStreamCount() > 0)
            {
                pSubStream = sup.Detach();
            }
        }

        if (!pSubStream && ext == L".idx")
        {
            CAutoTiming t(TEXT("CVobSubFile::Open"), 0);
            CAutoPtr<CVobSubFile> pVSF(DEBUG_NEW CVobSubFile(&m_csFilter));
            if (pVSF && pVSF->Open(path) && pVSF->GetStreamCount() > 0)
            {
                pSubStream = pVSF.Detach();
                const CString sub = path.Left(path.GetLength() - 4) + _T(".sub");
                files.emplace(sub, SubtitleFileWatcher::LastWrite(sub));
            }
        }

        if (!pSubStream && ext == L".ssf")
        {
            CAutoTiming t(TEXT("ssf::CRenderer::Open"), 0);
            CAutoPtr<ssf::CRenderer> pSSF(DEBUG_NEW ssf::CRenderer(&m_csFilter));
            if (pSSF && pSSF->Open(path) && pSSF->GetStreamCount() > 0)
            {
                pSubStream = pSSF.Detach();
            }
        }

        if(!pSubStream)
        {
            XY_AUTO_TIMING(TEXT("CRenderedTextSubtitle::Open"));
            CAutoPtr<CRenderedTextSubtitle> pRTS(DEBUG_NEW CRenderedTextSubtitle(&m_csFilter));
            if (pRTS) ConfigureTextRenderer(*pRTS);
            pRTS && (pRTS->m_warning_callback = [this](const CString& message) {
                ShowSystrayNotification(&m_tbid, _T("Subtitle warning"), message);
            });
            if(pRTS && pRTS->Open(path, DEFAULT_CHARSET) && pRTS->GetStreamCount() > 0)
            {
                pSubStream = pRTS.Detach();
                const CString style = path + _T(".style");
                files.emplace(style, SubtitleFileWatcher::LastWrite(style));
            }
        }

        if (pSubStream) {
            next.AddExternal(pSubStream, path);
            files.emplace(path, stamp);
        } else if (reload && m_watcher.IsWatched(path)) {
            if (m_streams.HasExternalSource(path)) return false;
            files.emplace(path, stamp);
        }
    }

    if (reload && next.Sources().empty()) return false;
    for(unsigned i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
    {
        if(m_pSubtitleInputPin[i]->IsConnected())
        {
            next.AddEmbedded(m_pSubtitleInputPin[i]->GetSubStream());
        }
    }

    const int restored = m_streams.Replace(std::move(next), reload ? m_xy_int_opt[INT_SELECTED_LANGUAGE] : -1);
    hr = put_SelectedLanguage(restored >= 0 ? restored : FindPreferedLanguage());
    CHECK_N_LOG(hr, "Failed to set option");
    if (S_FALSE == hr)
        UpdateSubtitle(); // make sure pSubPicProvider of our queue gets updated even if the stream number hasn't changed

    m_watcher.SetFiles(std::move(files));

    return !m_streams.Sources().empty();
}

void XySubFilter::UpdateSubtitle()
{
    CAutoLock cAutolock(&m_csFilter);

    if (m_last_requested!=-1)
    {
        XY_LOG_WARN("Some subtitle frames are cached already!");
        m_last_requested = -1;
    }
    InvalidateSubtitle();

    m_streams.Select(m_xy_int_opt[INT_SELECTED_LANGUAGE], m_xy_bool_opt[BOOL_HIDE_SUBTITLES]);
    ISubStream* pSubStream = m_streams.Current();
    CSize playres(0,0);
    if(pSubStream)
    {
        CLSID clsid;
        pSubStream->GetClassID(&clsid);

        if (auto* vob = dynamic_cast<CVobSubSettings*>(pSubStream))
        {
            ConfigureVobSub(*vob);
            m_xy_bool_opt[BOOL_IS_BITMAP] = true;
            m_xy_bool_opt[BOOL_IS_MOVABLE] = true;
        }
        else if(clsid == __uuidof(CXSUBSubtitle))
        {
            m_xy_bool_opt[BOOL_IS_BITMAP] = true;
            m_xy_bool_opt[BOOL_IS_MOVABLE] = true;
        }
        else if(clsid == __uuidof(CRenderedTextSubtitle))
        {
            CRenderedTextSubtitle* pRTS = dynamic_cast<CRenderedTextSubtitle*>(pSubStream);
            STSStyle s = m_defStyle;
            bool succeeded = pRTS->SetDefaultStyle(s);
            if (!succeeded)
            {
                XY_LOG_ERROR("Failed to set default style");
            }
            pRTS->SetForceDefaultStyle(m_xy_bool_opt[BOOL_FORCE_DEFAULT_STYLE]);
            UpdateAssStyleOverrides(*pRTS, m_defStyle, m_xy_bool_opt[BOOL_FORCE_DEFAULT_STYLE]);

            pRTS->m_ePARCompensationType = CSimpleTextSubtitle::EPCTDisabled;
            pRTS->m_dPARCompensation = 1.00;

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
    XY_LOG_INFO("SelectedSubtitle:"<<m_xy_int_opt[INT_SELECTED_LANGUAGE]
        <<" YuvMatrix:"<<m_xy_str_opt[STRING_YUV_MATRIX].GetString()
        <<" outputLevels:"<<m_xy_str_opt[STRING_OUTPUT_LEVELS].GetString());
}

void XySubFilter::InvalidateSubtitle( REFERENCE_TIME rtInvalidate /*= -1*/, DWORD_PTR nSubtitleId /*= -1*/ )
{
    CAutoLock cAutolock(&m_csFilter);

    if(m_sub_provider)
    {
        if (nSubtitleId == -1 || nSubtitleId == reinterpret_cast<DWORD_PTR>(m_streams.Current()))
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

HRESULT XySubFilter::UpdateParamFromConsumer(ISubRenderConsumer* consumer)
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

    SIZE originalVideoSize;
    GET_PARAM_FROM_CONSUMER(consumer->GetSize, "originalVideoSize", &originalVideoSize);
    if (originalVideoSize.cx==0 || originalVideoSize.cy==0)
    {
        return E_UNEXPECTED;
    }

    SIZE arAdjustedVideoSize;
    GET_PARAM_FROM_CONSUMER(consumer->GetSize, "arAdjustedVideoSize", &arAdjustedVideoSize);

    RECT videoOutputRect;
    GET_PARAM_FROM_CONSUMER(consumer->GetRect, "videoOutputRect", &videoOutputRect);
    if (videoOutputRect.right<=videoOutputRect.left || videoOutputRect.bottom<=videoOutputRect.top)
    {
        return E_UNEXPECTED;
    }

    RECT subtitleTargetRect;
    GET_PARAM_FROM_CONSUMER(consumer->GetRect, "subtitleTargetRect", &subtitleTargetRect);
    if (subtitleTargetRect.right<=subtitleTargetRect.left || subtitleTargetRect.bottom<=subtitleTargetRect.top)
    {
        return E_UNEXPECTED;
    }

    LPWSTR str;
    int len;
    CStringW consumer_yuv_matrix = m_xy_str_opt[STRING_CONSUMER_YUV_MATRIX];
    hr = consumer->GetString("yuvMatrix", &str, &len);
    if (FAILED(hr)) {
        XY_LOG_WARN("Failed to get yuvMatrix from consumer.");
    }
    else
    {
        consumer_yuv_matrix = CStringW(str, len);
        LocalFree(str);
    }

    int consumer_supported_levels = 0;
    hr = consumer->GetInt("supportedLevels", &consumer_supported_levels);
    if (FAILED(hr))
    {
        XY_LOG_INFO("Failed to get supportedLevels from consumer");
        consumer_supported_levels = 0;
    }

    ULONGLONG rt_fps;
    hr = consumer->GetUlonglong("frameRate", &rt_fps);
    if (FAILED(hr))
    {
        XY_LOG_ERROR("Failed to get fps from consumer.");
        rt_fps = 10000000.0/24.0;
    }
    //fix me: is it right?
    //fix me: use REFERENCE_TIME instead?
    double fps = 10000000.0/rt_fps;
    if (m_streams.UsesMediaTime())
        fps /= m_playback_rate;
    bool update_subtitle = false;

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
    }
    if (m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]!=consumer_supported_levels)
    {
        XY_LOG_INFO("Consumer supportedLevels changed from "<<m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS]
            <<" to "<<consumer_supported_levels);
        m_xy_int_opt[INT_CONSUMER_SUPPORTED_LEVELS] = consumer_supported_levels;
        update_subtitle = true;
    }

    if (update_subtitle) UpdateSubtitle();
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

    m_streams.AddEmbedded(pSubStream);

    int len = m_pSubtitleInputPin.GetCount();
    for(unsigned i = 0; i < m_pSubtitleInputPin.GetCount(); i++)
        if(m_pSubtitleInputPin[i]->IsConnected()) len--;

    if(len == 0)
    {
        HRESULT hr = S_OK;
        auto pin = DEBUG_NEW SubtitleInputPin2(this, m_pLock, &m_csFilter, &hr);
        ConfigureSubtitlePin(*pin);
        m_pSubtitleInputPin.Add(pin);
    }
    UpdateSubtitle();
}

void XySubFilter::RemoveSubStream(ISubStream* pSubStream)
{
    XY_LOG_INFO(pSubStream);
    CAutoLock cAutolock(&m_csFilter);

    m_streams.Remove(pSubStream);
    UpdateSubtitle();
}

HRESULT XySubFilter::CheckInputType( const CMediaType* pmt )
{
    CAutoLock cAutolock(&m_csFilter);
    bool accept_embedded = m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL]==LOADLEVEL_ALWAYS ||
        (m_xy_int_opt[INT_LOAD_SETTINGS_LEVEL]!=LOADLEVEL_DISABLED && m_xy_bool_opt[BOOL_LOAD_SETTINGS_EMBEDDED]);
    return accept_embedded ? S_OK : E_NOT_SET;
}

HRESULT XySubFilter::GetIsEmbeddedSubStream(int language, bool* embedded)
{
    CAutoLock lock(&m_csFilter);
    return m_streams.IsEmbedded(language, embedded);
}

bool XySubFilter::LoadExternalSubtitle(IFilterGraph* pGraph)
{
    XY_LOG_INFO(pGraph);

    int level;
    bool load_external, load_web, load_embedded;
    {
        CAutoLock lock(&m_csFilter);
        if (FAILED(get_LoadSettings(&level, &load_external, &load_web, &load_embedded)))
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
    bool fRet = false;
    if((load_external || load_web) && (load_web || !(wcsstr(fn, L"http://") || wcsstr(fn, L"mms://"))))
    {
        CAutoLock lock(&m_csFilter);
        if (m_pGraph != pGraph) return false;
        bool fTemp = m_xy_bool_opt[BOOL_HIDE_SUBTITLES];
        // Initial loading only needs to open the subtitle. Pause connects it.
        const CStringW fallback(L"c:\\tmp.srt");
        fRet = (!fn.IsEmpty() && SUCCEEDED(DirectVobSubImpl::DoSetField(STRING_FILE_NAME, &fn)))
            || SUCCEEDED(DirectVobSubImpl::DoSetField(STRING_FILE_NAME, &fallback));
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

HRESULT XySubFilter::GetRidOfVSFilter(IFilterGraph* graph)
{
    XY_LOG_INFO("Remove VSFilter from the graph.");
    HRESULT hr = NOERROR;
    CComPtr<IBaseFilter> pBF;
    CComPtr<IPin> video_input_pin,video_output_pin;
    while((pBF=FindFilter(__uuidof(CDirectVobSubFilter2), graph)) ||
          (pBF=FindFilter(__uuidof(CDirectVobSubFilter ), graph)))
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
                    graph->Disconnect(video_input_pin);
                    graph->Disconnect(pPin);
                }
            }
            else/*PINDIR_INPUT*/
            {
                if (SUCCEEDED(pPin->ConnectedTo(&pPinTo)))
                {
                    graph->Disconnect(pPinTo);
                    graph->Disconnect(pPin);
                    bool is_video_pin = false;
                    BeginEnumMediaTypes(pPinTo, pEM, pmt)
                    {
                        if (pmt->majortype == MEDIATYPE_Video && !IsSubtitleMediaType(*pmt))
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
                    else if (int count = GetPinCount())
                    {
                        graph->ConnectDirect(pPinTo, GetPin(count - 1), NULL);
                    }
                }
            }
        }
        EndEnumPins
        if (video_input_pin && video_output_pin)
        {
            graph->ConnectDirect(video_input_pin, video_output_pin, NULL);
        }
        hr = graph->RemoveFilter(pBF);
        if (FAILED(hr))
        {
            XY_LOG_FATAL("Failed to remove filter");
            return hr;
        }
    }
    return hr;
}

// With a third-party video decoder PotPlayer routes all embedded subtitles to XySubFilter.
// With its built-in decoder it routes them to the decoder's Caption Input pins instead (issue #38).
// Once we have a consumer, take all subtitle streams so another subtitle renderer cannot render
// them a second time. This runs on the first Pause, after PotPlayer has built the graph and while
// the splitter and decoder are still stopped. A stream XySubFilter cannot render stays where it is.
void XySubFilter::ConnectPotPlayerSubtitlePins(IFilterGraph* graph)
{
    BeginEnumFilters(graph, pEF, pBF)
    {
        BeginEnumPins(pBF, pEP, pPin)
        {
            if (IsSubtitleOutputPin(pPin)) {
                ConnectPotPlayerSubtitlePin(graph, pPin);
            }
        }
        EndEnumPins
    }
    EndEnumFilters
}

static bool IsFilterStopped(IPin* pin)
{
    CPinInfo info;
    FILTER_STATE state;
    return SUCCEEDED(pin->QueryPinInfo(&info)) && info.pFilter
        && info.pFilter->GetState(0, &state) == S_OK && state == State_Stopped;
}

void XySubFilter::ConnectPotPlayerSubtitlePin(IFilterGraph* graph, IPin* output)
{
    CComPtr<IPin> peer;
    HRESULT hr = output->ConnectedTo(&peer);
    if (hr != S_OK && hr != VFW_E_NOT_CONNECTED) {
        XY_LOG_WARN("Cannot query subtitle connection " << GetPinName(output).GetString() << XY_LOG_VAR_2_STR(hr));
        return;
    }
    if (peer) {
        CPinInfo info;
        if (SUCCEEDED(peer->QueryPinInfo(&info)) && info.pFilter == this) return;
    }

    CComPtr<IPin> input = GetFirstDisconnectedPin(this, PINDIR_INPUT);
    if (!input) {
        XY_LOG_ERROR("No free subtitle input");
        return;
    }

    CMediaType originalType;
    if (peer) {
        hr = output->ConnectionMediaType(&originalType);
        if (FAILED(hr)) {
            XY_LOG_WARN("Cannot save subtitle media type " << GetPinName(output).GetString() << XY_LOG_VAR_2_STR(hr));
            return;
        }
        // The pin may offer subtitle types but carry something else.
        if (!IsSubtitleMediaType(originalType)) {
            return;
        }
        if (input->QueryAccept(&originalType) != S_OK) {
            XY_LOG_INFO("Leave unsupported subtitle stream " << GetPinName(output).GetString());
            return;
        }
        // Pins can only be disconnected while their filters are stopped.
        if (!IsFilterStopped(output) || !IsFilterStopped(peer)) {
            XY_LOG_WARN("Subtitle stream is not stopped " << GetPinName(output).GetString());
            return;
        }
        hr = graph->Disconnect(peer);
        if (FAILED(hr)) {
            XY_LOG_WARN("Cannot disconnect subtitle input " << GetPinName(peer).GetString() << XY_LOG_VAR_2_STR(hr));
            return;
        }
        hr = graph->Disconnect(output);
        if (FAILED(hr)) {
            // The output still holds its connection. Restore only the input side.
            HRESULT restoreHr = peer->ReceiveConnection(output, &originalType);
            XY_LOG_WARN("Cannot disconnect subtitle output " << GetPinName(output).GetString()
                << XY_LOG_VAR_2_STR(hr) << XY_LOG_VAR_2_STR(restoreHr));
            return;
        }
    }

    hr = graph->ConnectDirect(output, input, peer ? &originalType : NULL);
    if (FAILED(hr) && peer) {
        HRESULT restoreHr = graph->ConnectDirect(output, peer, &originalType);
        XY_LOG_WARN("Cannot take subtitle pin " << GetPinName(output).GetString()
            << XY_LOG_VAR_2_STR(hr) << XY_LOG_VAR_2_STR(restoreHr));
    } else {
        XY_LOG_INFO("Connect subtitle pin " << GetPinName(output).GetString() << XY_LOG_VAR_2_STR(hr));
    }
}

static CComPtr<ISubRenderConsumer> FindConsumer(IFilterGraph* graph)
{
    CComPtr<ISubRenderConsumer> consumer;
    ULONG bestMerit = 0;
    BeginEnumFilters(graph, filters, filter)
    {
        CComQIPtr<ISubRenderConsumer> candidate = filter;
        CLSID clsid;
        if (!candidate && SUCCEEDED(filter->GetClassID(&clsid)) && clsid == CLSID_EnhancedVideoRenderer) {
            // EVR itself lacks this interface, but a custom presenter can expose it.
            if (CComQIPtr<IMFGetService> services = filter) {
                CComPtr<ISubRenderConsumer> presenter;
                if (SUCCEEDED(services->GetService(MR_VIDEO_RENDER_SERVICE, __uuidof(ISubRenderConsumer),
                                                  reinterpret_cast<void**>(&presenter))))
                    candidate = presenter;
            }
        }
        if (!candidate) continue;

        ULONG merit = 0;
        if (FAILED(candidate->GetMerit(&merit))) {
            XY_LOG_WARN("Failed to get consumer merit: " << filter);
            merit = 0;
        }
        if (!consumer || merit > bestMerit) {
            consumer = candidate;
            bestMerit = merit;
        }
    }
    EndEnumFilters;
    return consumer;
}

static CStringW GetConsumerString(ISubRenderConsumer* consumer, const char* field)
{
    LPWSTR value = nullptr;
    int length = 0;
    CStringW text;
    if (SUCCEEDED(consumer->GetString(field, &value, &length)) && value)
        text.SetString(value, length);
    LocalFree(value);
    return text;
}

HRESULT XySubFilter::FindAndConnectConsumer(IFilterGraph* graph)
{
    {
        CAutoLock lock(&m_csFilter);
        if (graph != m_pGraph) return VFW_E_WRONG_STATE;
        if (m_consumer) return S_OK;
        if (m_consumerTransition != ConsumerTransition::Idle) {
            // The new graph can start while the old renderer is still releasing
            // the provider. Finish that call before connecting another renderer.
            if (m_consumerTransition != ConsumerTransition::Connecting)
                m_connectAfterTransition = true;
            return S_FALSE;
        }
        m_consumerTransition = ConsumerTransition::Connecting;
    }

    auto consumer = FindConsumer(graph);
    bool canConnect;
    {
        CAutoLock lock(&m_csFilter);
        canConnect = consumer && m_consumerTransition == ConsumerTransition::Connecting && graph == m_pGraph;
    }
    if (!canConnect) {
        FinishConsumerTransition();
        return S_FALSE;
    }

    // Connect can configure provider options synchronously.
    const HRESULT hr = consumer->Connect(this);
    if (FAILED(hr)) {
        XY_LOG_ERROR("Failed to connect " << XY_LOG_VAR_2_STR(consumer) << XY_LOG_VAR_2_STR(hr));
        FinishConsumerTransition();
        return hr;
    }

    const CStringW name = GetConsumerString(consumer, "name");
    const CStringW version = GetConsumerString(consumer, "version");
    {
        CAutoLock lock(&m_csFilter);
        if (m_consumerTransition == ConsumerTransition::Connecting && graph == m_pGraph) {
            m_consumer = consumer;
            m_consumerTransition = ConsumerTransition::Idle;
            m_xy_str_opt[STRING_CONNECTED_CONSUMER] = name;
            m_xy_str_opt[STRING_CONSUMER_VERSION] = version;
            m_filter_info_string.Format(L"%s (=> %s)", m_xy_str_opt[STRING_NAME].GetString(), name.GetString());
            if (!m_hSystrayThread && !m_xy_bool_opt[BOOL_HIDE_TRAY_ICON]) {
                m_tbid.graph = graph;
                m_tbid.dvs = this;
                m_hSystrayThread = ::CreateSystray(&m_tbid);
            }
            XY_LOG_INFO("Connected with " << name.GetString() << " " << version.GetString()
                << " as " << DumpProviderInfo().GetString());
            return S_OK;
        }
    }

    // The graph or renderer detached while Connect was in progress.
    if (FAILED(consumer->Disconnect()))
        XY_LOG_WARN("Failed to undo the cancelled consumer connection");
    FinishConsumerTransition();
    return S_FALSE;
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
