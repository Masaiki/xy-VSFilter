/* 
 *	Copyright (C) 2003-2006 Gabest
 *	http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *   
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *   
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA. 
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#include "stdafx.h"
#include <afxdlgs.h>
#include <atlpath.h>
#include "resource.h"
#include "../../../Subtitles/VobSubFile.h"
#include "../../../Subtitles/RTS.h"
#include "../../../Subtitles/SSF.h"
#include "../../../SubPic/PooledSubPic.h"
#include "../../../SubPic/SimpleSubPicProviderImpl.h"
#include "../../../subpic/color_conv_table.h"
#include "../../../subpic/SimpleSubPicWrapper.h"
#include "DirectVobSub.h"
#include "vfr.h"
#include "TextSubRenderer.h"
#include <VapourSynth4.h>
#include <cmath>
#include <memory>
#include <vector>

#ifndef _WIN64
#include "vd2/extras/FilterSDK/VirtualDub.h"
#else
#include "vd2/plugin/vdplugin.h"
#include "vd2/plugin/vdvideofilt.h"
#endif

using namespace DirectVobSubXyOptions;

//
// Generic interface
//

namespace Plugin
{

class CFilter : public CUnknown, public CDirectVobSub, public CAMThread, public CCritSec
{
private:
	CString m_fn;

protected:
	float m_fps;
	CCritSec m_csSubLock;
	CComPtr<ISimpleSubPicProvider> m_simple_provider;
	CComPtr<ISubPicProvider> m_pSubPicProvider;
	DWORD_PTR m_SubPicProviderId;

    CSimpleTextSubtitle::YCbCrMatrix m_script_selected_yuv;
    CSimpleTextSubtitle::YCbCrRange m_script_selected_range;

public:
    CFilter() 
        : CUnknown(NAME("CFilter"), NULL)
        , CDirectVobSub(DirectVobFilterOptions, &m_csSubLock)
        , m_fps(-1), m_SubPicProviderId(0)
    {
        m_xy_str_opt[STRING_NAME] = L"CFilter";

        CAutoLock lock(&RenderLock());
        CacheManager::GetPathDataMruCache()->SetMaxItemNum(m_xy_int_opt[INT_PATH_DATA_CACHE_MAX_ITEM_NUM]);
        CacheManager::GetScanLineData2MruCache()->SetMaxItemNum(m_xy_int_opt[INT_SCAN_LINE_DATA_CACHE_MAX_ITEM_NUM]);
        CacheManager::GetOverlayNoBlurMruCache()->SetMaxItemNum(m_xy_int_opt[INT_OVERLAY_NO_BLUR_CACHE_MAX_ITEM_NUM]);
        CacheManager::GetOverlayMruCache()->SetMaxItemNum(m_xy_int_opt[INT_OVERLAY_CACHE_MAX_ITEM_NUM]);

        XyFwGroupedDrawItemsHashKey::GetCacher()->SetMaxItemNum(m_xy_int_opt[INT_BITMAP_MRU_CACHE_ITEM_NUM]);
        CacheManager::GetBitmapMruCache()->SetMaxItemNum(m_xy_int_opt[INT_BITMAP_MRU_CACHE_ITEM_NUM]);

        CacheManager::GetClipperAlphaMaskMruCache()->SetMaxItemNum(m_xy_int_opt[INT_CLIPPER_MRU_CACHE_ITEM_NUM]);
        CacheManager::GetTextInfoCache()->SetMaxItemNum(m_xy_int_opt[INT_TEXT_INFO_CACHE_ITEM_NUM]);
        CacheManager::GetAssTagListMruCache()->SetMaxItemNum(m_xy_int_opt[INT_ASS_TAG_LIST_CACHE_ITEM_NUM]);

        
        m_script_selected_yuv = CSimpleTextSubtitle::YCbCrMatrix_AUTO;
        m_script_selected_range = CSimpleTextSubtitle::YCbCrRange_AUTO;

        CAMThread::Create();
    }
    virtual ~CFilter()
    {
        // A pending reload may need RenderLock before the worker can exit.
        CAMThread::CallWorker(0);
        CAMThread::Close();
        CAutoLock lock(&RenderLock());
        m_simple_provider.Release();
        m_pSubPicProvider.Release();
    }

    DECLARE_IUNKNOWN;
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv)
    {
        CheckPointer(ppv, E_POINTER);
        
        return QI(IDirectVobSub)
            QI(IDirectVobSub2)
            QI(IXyOptions)
            QI(IFilterVersion)
            __super::NonDelegatingQueryInterface(riid, ppv);
    }
    
	CString GetFileName() {CAutoLock cAutoLock(this); return m_fn;}
	void SetFileName(CString fn) {CAutoLock cAutoLock(this); m_fn = fn;}

    void SetYuvMatrix(SubPicDesc& dst)
    {
        ColorConvTable::YuvMatrixType yuv_matrix = ColorConvTable::BT601;
        ColorConvTable::YuvRangeType yuv_range = ColorConvTable::RANGE_TV;

        if ( m_xy_int_opt[INT_COLOR_SPACE]==CDirectVobSub::YuvMatrix_AUTO )
        {
            switch(m_script_selected_yuv)
            {
            case CSimpleTextSubtitle::YCbCrMatrix_BT601:
                yuv_matrix = ColorConvTable::BT601;
                break;
            case CSimpleTextSubtitle::YCbCrMatrix_BT709:
                yuv_matrix = ColorConvTable::BT709;
                break;
            case CSimpleTextSubtitle::YCbCrMatrix_BT2020:
                yuv_matrix = ColorConvTable::BT2020;
                break;
            case CSimpleTextSubtitle::YCbCrMatrix_AUTO:
            default:
                yuv_matrix = ColorConvTable::BT601;                
                break;
            }
        }
        else
        {
            switch(m_xy_int_opt[INT_COLOR_SPACE])
            {
            case CDirectVobSub::BT_601:
                yuv_matrix = ColorConvTable::BT601;
                break;
            case CDirectVobSub::BT_709:
                yuv_matrix = ColorConvTable::BT709;
                break;
            case CDirectVobSub::BT_2020:
                yuv_matrix = ColorConvTable::BT2020;
                break;
            case CDirectVobSub::GUESS:
                yuv_matrix = (dst.w > m_bt601Width || dst.h > m_bt601Height) ? ColorConvTable::BT709 : ColorConvTable::BT601;
                break;
            }
        }

        if( m_xy_int_opt[INT_YUV_RANGE]==CDirectVobSub::YuvRange_Auto )
        {
            switch(m_script_selected_range)
            {
            case CSimpleTextSubtitle::YCbCrRange_PC:
                yuv_range = ColorConvTable::RANGE_PC;
                break;
            case CSimpleTextSubtitle::YCbCrRange_TV:
                yuv_range = ColorConvTable::RANGE_TV;
                break;
            case CSimpleTextSubtitle::YCbCrRange_AUTO:
            default:        
                yuv_range = ColorConvTable::RANGE_TV;
                break;
            }
        }
        else
        {
            switch(m_xy_int_opt[INT_YUV_RANGE])
            {
            case CDirectVobSub::YuvRange_TV:
                yuv_range = ColorConvTable::RANGE_TV;
                break;
            case CDirectVobSub::YuvRange_PC:
                yuv_range = ColorConvTable::RANGE_PC;
                break;
            case CDirectVobSub::YuvRange_Auto:
                yuv_range = ColorConvTable::RANGE_TV;
                break;
            }
        }

        if (auto* rts = dynamic_cast<CRenderedTextSubtitle*>(m_pSubPicProvider.p)) {
            rts->m_render_settings.matrix = yuv_matrix;
            rts->m_render_settings.range = yuv_range;
            rts->m_render_settings.subpixel.SetSubpixelLevel(m_xy_int_opt[INT_SUBPIXEL_POS_LEVEL]);
        }
        ColorConvTable::SetDefaultConvType(yuv_matrix, yuv_range);
    }

    HRESULT LookupSubPic(SubPicDesc& dst, REFERENCE_TIME rt, double fps, ISimpleSubPic** output)
    {
        HRESULT hr = NOERROR;
        if(!m_pSubPicProvider)
            return E_FAIL;

        CSize size(dst.w, dst.h);

        if(!m_simple_provider)
        {
            if(!(m_simple_provider = new SimpleSubPicProvider2(dst.type, size, size, CRect(CPoint(0,0), size), this, &hr)) || FAILED(hr))
            {
                m_simple_provider = NULL;
                return FAILED(hr) ? hr : E_OUTOFMEMORY;
            }
            // SIZE_ORIGINAL_VIDEO is read-only to option clients. The host supplies it here.
            m_xy_size_opt[SIZE_ORIGINAL_VIDEO] = size;
        }

        // Another filter may have changed the shared conversion table.
        SetYuvMatrix(dst);
        if(m_SubPicProviderId != (DWORD_PTR)(ISubPicProvider*)m_pSubPicProvider)
        {
            CSize playres(0,0);
            CLSID clsid;
            CComQIPtr<IPersist> tmp = m_pSubPicProvider;
            tmp->GetClassID(&clsid);
            if(clsid == __uuidof(CRenderedTextSubtitle))
            {
                CRenderedTextSubtitle* pRTS = dynamic_cast<CRenderedTextSubtitle*>((ISubPicProvider*)m_pSubPicProvider);
                playres = pRTS->m_dstScreenSize;
            }
            m_xy_size_opt[SIZE_ASS_PLAY_RESOLUTION] = playres;

            if (fps > 0 && std::isfinite(fps)) m_simple_provider->SetFPS(fps);
            hr = m_simple_provider->SetSubPicProvider(m_pSubPicProvider);
            if (FAILED(hr)) return hr;
            m_SubPicProviderId = (DWORD_PTR)(ISubPicProvider*)m_pSubPicProvider;
        }

        return m_simple_provider->LookupSubPic(rt, output) ? S_OK : S_FALSE;
    }

    bool Render(SubPicDesc& dst, REFERENCE_TIME rt, float fps)
    {
        CAutoLock lock(&RenderLock());
        CComPtr<ISimpleSubPic> pSubPic;
        if (LookupSubPic(dst, rt, fps, &pSubPic) != S_OK) return false;

        if(dst.type == MSP_RGB32 || dst.type == MSP_RGB24 || dst.type == MSP_RGB16 || dst.type == MSP_RGB15)
            dst.h = -dst.h;
        pSubPic->AlphaBlt(&dst);

        return(true);
    }

	DWORD ThreadProc()
	{
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);

		CAtlArray<HANDLE> handles;
		handles.Add(GetRequestHandle());

		// fn names the file with an active directory notification.
		CString fn;
		CFileStatus fs;
		fs.m_mtime = 0;

		while(1)
		{
			DWORD i = WaitForMultipleObjects(handles.GetCount(), handles.GetData(), FALSE, 1000);

			if(WAIT_OBJECT_0 == i)
			{
				Reply(S_OK);
				break;
			}
			else if(i == WAIT_OBJECT_0 + 1)
			{
				if(FindNextChangeNotification(handles[i - WAIT_OBJECT_0]))
				{
					CFileStatus fs2;
					fs2.m_mtime = 0;
					CFileGetStatus(fn, fs2);

					if(fs.m_mtime < fs2.m_mtime)
					{
						fs.m_mtime = fs2.m_mtime;

						CAutoLock lock(&RenderLock());
						if (fn != GetFileName()) continue;
						if(CComQIPtr<ISubStream> pSubStream = m_pSubPicProvider)
						{
							CAutoLock cAutoLock(&m_csSubLock);
							if (SUCCEEDED(pSubStream->Reload()) && m_simple_provider)
								m_simple_provider->Invalidate();
						}
					}
				}
			}
			else if(WAIT_TIMEOUT == i)
			{
				CString fn2 = GetFileName();

				if(fn != fn2)
				{
					if (handles.GetCount() > 1) {
						FindCloseChangeNotification(handles[1]);
						handles.SetCount(1);
						fn.Empty();
					}
					if (fn2.IsEmpty()) continue;
					CPath p(fn2);
					p.RemoveFileSpec();
					HANDLE h = FindFirstChangeNotification(p, FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE); 
					if(h != INVALID_HANDLE_VALUE)
					{
						fn = fn2;
						handles.Add(h);
						CFileGetStatus(fn, fs);
					}
				}
			}
			else // if(WAIT_ABANDONED_0 == i || WAIT_FAILED == i)
			{
				break;
			}
		}

		for(size_t i = 1; i < handles.GetCount(); i++)
			FindCloseChangeNotification(handles[i]);

		return 0;
	}
};

class CVobSubFilter : virtual public CFilter
{
public:
	CVobSubFilter(CString fn = _T(""))
	{
		if(!fn.IsEmpty()) Open(fn);
	}

	bool Open(CString fn)
	{
		CAutoLock lock(&RenderLock());
		SetFileName(_T(""));
		m_pSubPicProvider = NULL;

		if(CVobSubFile* vsf = new CVobSubFile(&m_csSubLock))
		{
			m_pSubPicProvider = (ISubPicProvider*)vsf;
			if(vsf->Open(CString(fn))) SetFileName(fn);
			else m_pSubPicProvider = NULL;
		}

		return !!m_pSubPicProvider;
	}
};

// Both scripting APIs retain the registration data for the life of the plugin.
static TextSubRenderer textSubFunctions[] = {TextSub, TextSubLibass, TextSubMod};

class CTextSubFilter : virtual public CFilter
{
    const TextSubRenderer m_renderer;
    int m_CharSet;

public:
    explicit CTextSubFilter(const TextSubRenderer& renderer, CString fn = _T(""),
                            int CharSet = DEFAULT_CHARSET, float fps = -1)
        : m_renderer(renderer), m_CharSet(CharSet)
    {
        m_fps = fps;
        if (!fn.IsEmpty()) Open(fn, CharSet);
    }

    int GetCharSet() const { return m_CharSet; }

    bool Open(CString fn, int CharSet)
    {
        CAutoLock lock(&RenderLock());
        SetFileName(_T(""));
        m_pSubPicProvider.Release();

        auto* ssfRenderer = new ssf::CRenderer(&m_csSubLock);
        m_pSubPicProvider = static_cast<ISubPicProvider*>(ssfRenderer);
        if (!ssfRenderer->Open(fn)) {
            auto* rts = new CRenderedTextSubtitle(&m_csSubLock);
            m_pSubPicProvider = static_cast<ISubPicProvider*>(rts);
            m_renderer.Configure(*rts);
            if (!rts->Open(fn, CharSet)) {
                m_pSubPicProvider.Release();
                return false;
            }
            m_script_selected_yuv = rts->m_eYCbCrMatrix;
            m_script_selected_range = rts->m_eYCbCrRange;
        }
        m_CharSet = CharSet;
        SetFileName(fn);
        return true;
    }
};

#ifndef _WIN64
    //
    // old VirtualDub interface
    //

    namespace VirtualDub
    {
        class CVirtualDubFilter : virtual public CFilter
        {
        public:
            CVirtualDubFilter() {}
            virtual ~CVirtualDubFilter() {}

            virtual int RunProc(const FilterActivation* fa, const FilterFunctions* ff) {
                SubPicDesc dst;
                dst.type = MSP_RGB32;
                dst.w = fa->src.w;
                dst.h = fa->src.h;
                dst.bpp = 32;
                dst.pitch = fa->src.pitch;
                dst.bits = (BYTE*)fa->src.data;

                Render(dst, 10000i64 * fa->pfsi->lSourceFrameMS, (float)1000000 / fa->pfsi->lMicrosecsPerFrame);

                return 0;
            }

            virtual long ParamProc(FilterActivation* fa, const FilterFunctions* ff) {
                fa->dst.offset  = fa->src.offset;
                fa->dst.modulo  = fa->src.modulo;
                fa->dst.pitch   = fa->src.pitch;

                return 0;
            }

            virtual int ConfigProc(FilterActivation* fa, const FilterFunctions* ff, HWND hwnd) = 0;
            virtual void StringProc(const FilterActivation* fa, const FilterFunctions* ff, char* str) = 0;
            virtual bool FssProc(FilterActivation* fa, const FilterFunctions* ff, char* buf, int buflen) = 0;
        };

        class CVobSubVirtualDubFilter : public CVobSubFilter, public CVirtualDubFilter
        {
        public:
            CVobSubVirtualDubFilter(CString fn = _T(""))
                : CVobSubFilter(fn) {}

            int ConfigProc(FilterActivation* fa, const FilterFunctions* ff, HWND hwnd) {
                AFX_MANAGE_STATE(AfxGetStaticModuleState());

                CFileDialog fd(TRUE, NULL, GetFileName(), OFN_EXPLORER | OFN_ENABLESIZING | OFN_HIDEREADONLY,
                               _T("VobSub files (*.idx;*.sub)|*.idx;*.sub||"), CWnd::FromHandle(hwnd), 0);

                if (fd.DoModal() != IDOK) {
                    return 1;
                }

                return Open(fd.GetPathName()) ? 0 : 1;
            }

            void StringProc(const FilterActivation* fa, const FilterFunctions* ff, char* str) {
                sprintf(str, " (%s)", !GetFileName().IsEmpty() ? CStringA(GetFileName()) : " (empty)");
            }

            bool FssProc(FilterActivation* fa, const FilterFunctions* ff, char* buf, int buflen) {
                CStringA fn(GetFileName());
                fn.Replace("\\", "\\\\");
                _snprintf_s(buf, buflen, buflen, "Config(\"%s\")", fn);
                return true;
            }
        };

        class CTextSubVirtualDubFilter : public CTextSubFilter, public CVirtualDubFilter
        {
        public:
            explicit CTextSubVirtualDubFilter(const TextSubRenderer& renderer)
                : CTextSubFilter(renderer) {}

            int ConfigProc(FilterActivation* fa, const FilterFunctions* ff, HWND hwnd) {
                AFX_MANAGE_STATE(AfxGetStaticModuleState());

                const TCHAR formats[] = _T("TextSub files (*.sub;*.srt;*.smi;*.ssa;*.ass;*.xss;*.psb;*.txt)|*.sub;*.srt;*.smi;*.ssa;*.ass;*.xss;*.psb;*.txt||");
                CFileDialog fd(TRUE, NULL, GetFileName(), OFN_EXPLORER | OFN_ENABLESIZING | OFN_HIDEREADONLY | OFN_ENABLETEMPLATE | OFN_ENABLEHOOK,
                               formats, CWnd::FromHandle(hwnd), sizeof(OPENFILENAME));
                UINT_PTR CALLBACK OpenHookProc(HWND hDlg, UINT uiMsg, WPARAM wParam, LPARAM lParam);

                fd.m_pOFN->hInstance = AfxGetResourceHandle();
                fd.m_pOFN->lpTemplateName = MAKEINTRESOURCE(IDD_TEXTSUBOPENTEMPLATE);
                fd.m_pOFN->lpfnHook = (LPOFNHOOKPROC)OpenHookProc;
                fd.m_pOFN->lCustData = GetCharSet();

                if (fd.DoModal() != IDOK) {
                    return 1;
                }

                return Open(fd.GetPathName(), static_cast<int>(fd.m_pOFN->lCustData)) ? 0 : 1;
            }

            void StringProc(const FilterActivation* fa, const FilterFunctions* ff, char* str) {
                if (!GetFileName().IsEmpty()) {
                    sprintf(str, " (%s, %d)", CStringA(GetFileName()), GetCharSet());
                } else {
                    sprintf(str, " (empty)");
                }
            }

            bool FssProc(FilterActivation* fa, const FilterFunctions* ff, char* buf, int buflen) {
                CStringA fn(GetFileName());
                fn.Replace("\\", "\\\\");
                _snprintf_s(buf, buflen, buflen, "Config(\"%s\", %d)", fn, GetCharSet());
                return true;
            }
        };

        int vobsubInitProc(FilterActivation* fa, const FilterFunctions* ff)
        {
            *(CVirtualDubFilter**)fa->filter_data = DEBUG_NEW CVobSubVirtualDubFilter();
            return !(*(CVirtualDubFilter**)fa->filter_data);
        }

        int textsubInitProc(FilterActivation* fa, const FilterFunctions* ff)
        {
            const auto& renderer = *static_cast<const TextSubRenderer*>(fa->filter->private_data);
            *(CVirtualDubFilter**)fa->filter_data = DEBUG_NEW CTextSubVirtualDubFilter(renderer);
            return 0;
        }

        void baseDeinitProc(FilterActivation* fa, const FilterFunctions* ff)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            SAFE_DELETE(f);
        }

        int baseRunProc(const FilterActivation* fa, const FilterFunctions* ff)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->RunProc(fa, ff) : 1;
        }

        long baseParamProc(FilterActivation* fa, const FilterFunctions* ff)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->ParamProc(fa, ff) : 1;
        }

        int baseConfigProc(FilterActivation* fa, const FilterFunctions* ff, HWND hwnd)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->ConfigProc(fa, ff, hwnd) : 1;
        }

        void baseStringProc(const FilterActivation* fa, const FilterFunctions* ff, char* str)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            if (f) {
                f->StringProc(fa, ff, str);
            }
        }

        bool baseFssProc(FilterActivation* fa, const FilterFunctions* ff, char* buf, int buflen)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->FssProc(fa, ff, buf, buflen) : false;
        }

        void vobsubScriptConfig(IScriptInterpreter* isi, void* lpVoid, CScriptValue* argv, int argc)
        {
            FilterActivation* fa = (FilterActivation*)lpVoid;
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            if (f) {
                delete f;
            }
            f = DEBUG_NEW CVobSubVirtualDubFilter(CString(*argv[0].asString()));
            *(CVirtualDubFilter**)fa->filter_data = f;
        }

        void textsubScriptConfig(IScriptInterpreter* isi, void* lpVoid, CScriptValue* argv, int argc)
        {
            FilterActivation* fa = (FilterActivation*)lpVoid;
            auto* filter = *static_cast<CVirtualDubFilter**>(fa->filter_data);
            static_cast<CTextSubVirtualDubFilter*>(filter)->Open(CString(*argv[0].asString()), argv[1].asInt());
        }

        ScriptFunctionDef vobsub_func_defs[] = {
            { (ScriptFunctionPtr)vobsubScriptConfig, "Config", "0s" },
            { NULL },
        };

        CScriptObject vobsub_obj = {
            NULL, vobsub_func_defs
        };

        struct FilterDefinition filterDef_vobsub = {
            NULL, NULL, NULL,           // next, prev, module
            "VobSub",                   // name
            "Adds subtitles from a vob sequence.", // desc
            "Gabest",                   // maker
            NULL,                       // private_data
            sizeof(CVirtualDubFilter**), // inst_data_size
            vobsubInitProc,             // initProc
            baseDeinitProc,             // deinitProc
            baseRunProc,                // runProc
            baseParamProc,              // paramProc
            baseConfigProc,             // configProc
            baseStringProc,             // stringProc
            NULL,                       // startProc
            NULL,                       // endProc
            &vobsub_obj,                // script_obj
            baseFssProc,                // fssProc
        };

        ScriptFunctionDef textsub_func_defs[] = {
            { (ScriptFunctionPtr)textsubScriptConfig, "Config", "0si" },
            { NULL },
        };

        CScriptObject textsub_obj = {
            NULL, textsub_func_defs
        };

        struct FilterDefinition filterDef_textsub = {
            NULL, NULL, NULL,           // next, prev, module
            "TextSub",                  // name
            "Adds text subtitles using legacy VSFilter.", // desc
            "Gabest",                   // maker
            NULL,                       // private_data
            sizeof(CVirtualDubFilter**), // inst_data_size
            textsubInitProc,            // initProc
            baseDeinitProc,             // deinitProc
            baseRunProc,                // runProc
            baseParamProc,              // paramProc
            baseConfigProc,             // configProc
            baseStringProc,             // stringProc
            NULL,                       // startProc
            NULL,                       // endProc
            &textsub_obj,               // script_obj
            baseFssProc,                // fssProc
        };

    }
#else
    //
    // VirtualDub new plugin interface sdk 1.1
    //
    namespace VirtualDubNew
    {
        class CVirtualDubFilter : virtual public CFilter
        {
        public:
            CVirtualDubFilter() {}
            virtual ~CVirtualDubFilter() {}

            virtual int RunProc(const VDXFilterActivation* fa, const VDXFilterFunctions* ff) {
                SubPicDesc dst;
                dst.type = MSP_RGB32;
                dst.w = fa->src.w;
                dst.h = fa->src.h;
                dst.bpp = 32;
                dst.pitch = fa->src.pitch;
                dst.bits = (BYTE*)fa->src.data;

                Render(dst, 10000i64 * fa->pfsi->lSourceFrameMS, (float)1000000 / fa->pfsi->lMicrosecsPerFrame);

                return 0;
            }

            virtual long ParamProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff) {
                fa->dst.offset  = fa->src.offset;
                fa->dst.modulo  = fa->src.modulo;
                fa->dst.pitch   = fa->src.pitch;

                return 0;
            }

            virtual int ConfigProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, VDXHWND hwnd) = 0;
            virtual void StringProc(const VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* str) = 0;
            virtual bool FssProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* buf, int buflen) = 0;
        };

        class CVobSubVirtualDubFilter : public CVobSubFilter, public CVirtualDubFilter
        {
        public:
            CVobSubVirtualDubFilter(CString fn = _T(""))
                : CVobSubFilter(fn) {}

            int ConfigProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, VDXHWND hwnd) {
                AFX_MANAGE_STATE(AfxGetStaticModuleState());

                CFileDialog fd(TRUE, NULL, GetFileName(), OFN_EXPLORER | OFN_ENABLESIZING | OFN_HIDEREADONLY,
                               _T("VobSub files (*.idx;*.sub)|*.idx;*.sub||"), CWnd::FromHandle((HWND)hwnd), 0);

                if (fd.DoModal() != IDOK) {
                    return 1;
                }

                return Open(fd.GetPathName()) ? 0 : 1;
            }

            void StringProc(const VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* str) {
                sprintf(str, " (%s)", !GetFileName().IsEmpty() ? CStringA(GetFileName()) : " (empty)");
            }

            bool FssProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* buf, int buflen) {
                CStringA fn(GetFileName());
                fn.Replace("\\", "\\\\");
                _snprintf_s(buf, buflen, buflen, "Config(\"%s\")", fn);
                return true;
            }
        };

        class CTextSubVirtualDubFilter : public CTextSubFilter, public CVirtualDubFilter
        {
        public:
            explicit CTextSubVirtualDubFilter(const TextSubRenderer& renderer)
                : CTextSubFilter(renderer) {}

            int ConfigProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, VDXHWND hwnd) {
                AFX_MANAGE_STATE(AfxGetStaticModuleState());

                /* off encoding changing */
#ifndef _DEBUG
                const TCHAR formats[] = _T("TextSub files (*.sub;*.srt;*.smi;*.ssa;*.ass;*.xss;*.psb;*.txt)|*.sub;*.srt;*.smi;*.ssa;*.ass;*.xss;*.psb;*.txt||");
                CFileDialog fd(TRUE, NULL, GetFileName(), OFN_EXPLORER | OFN_ENABLESIZING | OFN_HIDEREADONLY | OFN_ENABLETEMPLATE | OFN_ENABLEHOOK,
                               formats, CWnd::FromHandle((HWND)hwnd), sizeof(OPENFILENAME));
                UINT_PTR CALLBACK OpenHookProc(HWND hDlg, UINT uiMsg, WPARAM wParam, LPARAM lParam);

                fd.m_pOFN->hInstance = AfxGetResourceHandle();
                fd.m_pOFN->lpTemplateName = MAKEINTRESOURCE(IDD_TEXTSUBOPENTEMPLATE);
                fd.m_pOFN->lpfnHook = (LPOFNHOOKPROC)OpenHookProc;
                fd.m_pOFN->lCustData = GetCharSet();
#else
                const TCHAR formats[] = _T("TextSub files (*.sub;*.srt;*.smi;*.ssa;*.ass;*.xss;*.psb;*.txt)|*.sub;*.srt;*.smi;*.ssa;*.ass;*.xss;*.psb;*.txt||");
                CFileDialog fd(TRUE, NULL, GetFileName(), OFN_ENABLESIZING | OFN_HIDEREADONLY,
                               formats, CWnd::FromHandle((HWND)hwnd), sizeof(OPENFILENAME));
                fd.m_pOFN->lCustData = GetCharSet();
#endif
                if (fd.DoModal() != IDOK) {
                    return 1;
                }

                return Open(fd.GetPathName(), static_cast<int>(fd.m_pOFN->lCustData)) ? 0 : 1;
            }

            void StringProc(const VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* str) {
                if (!GetFileName().IsEmpty()) {
                    sprintf(str, " (%s, %d)", CStringA(GetFileName()), GetCharSet());
                } else {
                    sprintf(str, " (empty)");
                }
            }

            bool FssProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* buf, int buflen) {
                CStringA fn(GetFileName());
                fn.Replace("\\", "\\\\");
                _snprintf_s(buf, buflen, buflen, "Config(\"%s\", %d)", fn, GetCharSet());
                return true;
            }
        };

        int vobsubInitProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff)
        {
            return ((*(CVirtualDubFilter**)fa->filter_data = DEBUG_NEW CVobSubVirtualDubFilter()) == NULL);
        }

        int textsubInitProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff)
        {
            const auto& renderer = *static_cast<const TextSubRenderer*>(fa->filter->private_data);
            *(CVirtualDubFilter**)fa->filter_data = DEBUG_NEW CTextSubVirtualDubFilter(renderer);
            return 0;
        }

        void baseDeinitProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            SAFE_DELETE(f);
        }

        int baseRunProc(const VDXFilterActivation* fa, const VDXFilterFunctions* ff)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->RunProc(fa, ff) : 1;
        }

        long baseParamProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->ParamProc(fa, ff) : 1;
        }

        int baseConfigProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, VDXHWND hwnd)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->ConfigProc(fa, ff, hwnd) : 1;
        }

        void baseStringProc(const VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* str)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            if (f) {
                f->StringProc(fa, ff, str);
            }
        }

        bool baseFssProc(VDXFilterActivation* fa, const VDXFilterFunctions* ff, char* buf, int buflen)
        {
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            return f ? f->FssProc(fa, ff, buf, buflen) : false;
        }

        void vobsubScriptConfig(IVDXScriptInterpreter* isi, void* lpVoid, VDXScriptValue* argv, int argc)
        {
            VDXFilterActivation* fa = (VDXFilterActivation*)lpVoid;
            CVirtualDubFilter* f = *(CVirtualDubFilter**)fa->filter_data;
            if (f) {
                delete f;
            }
            f = DEBUG_NEW CVobSubVirtualDubFilter(CString(*argv[0].asString()));
            *(CVirtualDubFilter**)fa->filter_data = f;
        }

        void textsubScriptConfig(IVDXScriptInterpreter* isi, void* lpVoid, VDXScriptValue* argv, int argc)
        {
            VDXFilterActivation* fa = (VDXFilterActivation*)lpVoid;
            auto* filter = *static_cast<CVirtualDubFilter**>(fa->filter_data);
            static_cast<CTextSubVirtualDubFilter*>(filter)->Open(CString(*argv[0].asString()), argv[1].asInt());
        }

        VDXScriptFunctionDef vobsub_func_defs[] = {
            { (VDXScriptFunctionPtr)vobsubScriptConfig, "Config", "0s" },
            { NULL },
        };

        VDXScriptObject vobsub_obj = {
            NULL, vobsub_func_defs
        };

        struct VDXFilterDefinition filterDef_vobsub = {
            NULL, NULL, NULL,           // next, prev, module
            "VobSub",                   // name
            "Adds subtitles from a vob sequence.", // desc
            "Gabest",                   // maker
            NULL,                       // private_data
            sizeof(CVirtualDubFilter**), // inst_data_size
            vobsubInitProc,             // initProc
            baseDeinitProc,             // deinitProc
            baseRunProc,                // runProc
            baseParamProc,              // paramProc
            baseConfigProc,             // configProc
            baseStringProc,             // stringProc
            NULL,                       // startProc
            NULL,                       // endProc
            &vobsub_obj,                // script_obj
            baseFssProc,                // fssProc
        };

        VDXScriptFunctionDef textsub_func_defs[] = {
            { (VDXScriptFunctionPtr)textsubScriptConfig, "Config", "0si" },
            { NULL },
        };

        VDXScriptObject textsub_obj = {
            NULL, textsub_func_defs
        };

        struct VDXFilterDefinition filterDef_textsub = {
            NULL, NULL, NULL,           // next, prev, module
            "TextSub",                  // name
            "Adds text subtitles using legacy VSFilter.", // desc
            "Gabest",                   // maker
            NULL,                       // private_data
            sizeof(CVirtualDubFilter**), // inst_data_size
            textsubInitProc,            // initProc
            baseDeinitProc,             // deinitProc
            baseRunProc,                // runProc
            baseParamProc,              // paramProc
            baseConfigProc,             // configProc
            baseStringProc,             // stringProc
            NULL,                       // startProc
            NULL,                       // endProc
            &textsub_obj,               // script_obj
            baseFssProc,                // fssProc
        };

    }
#endif

    namespace VirtualDub
    {
#ifdef _WIN64
        using VirtualDubNew::filterDef_vobsub;
        using VirtualDubNew::filterDef_textsub;
        using FilterDefinition = VDXFilterDefinition;
        using FilterModule = VDXFilterModule;
        using FilterFunctions = VDXFilterFunctions;
#endif
        static FilterDefinition textDefinitions[_countof(textSubFunctions)];
        static FilterDefinition* registered[1 + _countof(textSubFunctions)];
        static size_t registeredCount;

        extern "C" __declspec(dllexport) void __cdecl VirtualdubFilterModuleDeinit(FilterModule*, const FilterFunctions* ff)
        {
            while (registeredCount)
                ff->removeFilter(registered[--registeredCount]);
        }

        extern "C" __declspec(dllexport) int __cdecl VirtualdubFilterModuleInit2(FilterModule* fm, const FilterFunctions* ff, int& vdfd_ver, int& vdfd_compat)
        {
            registered[0] = ff->addFilter(fm, &filterDef_vobsub, sizeof(FilterDefinition));
            if (!registered[0]) return 1;
            registeredCount = 1;
            for (size_t i = 0; i < _countof(textSubFunctions); ++i) {
                auto& def = textDefinitions[i];
                def = filterDef_textsub;
                def.name = textSubFunctions[i].name;
                if (textSubFunctions[i].backend == SUBTITLE_RENDER_BACKEND_LIBASS)
                    def.desc = "Adds text subtitles using libass for ASS/SSA.";
                else if (textSubFunctions[i].compatibility == VSFILTER_COMPATIBILITY_MOD)
                    def.desc = "Adds text subtitles with VSFilterMod extensions.";
                def.private_data = &textSubFunctions[i];
                auto* added = ff->addFilter(fm, &def, sizeof(def));
                if (!added) {
                    VirtualdubFilterModuleDeinit(fm, ff);
                    return 1;
                }
                registered[registeredCount++] = added;
            }
            vdfd_ver = VIRTUALDUB_FILTERDEF_VERSION;
            vdfd_compat = VIRTUALDUB_FILTERDEF_COMPATIBLE;
            return 0;
        }
    }

    //
    // Avisynth interface
    //

    namespace AviSynth1
    {
#include "avisynth/avisynth1.h"

        class CAvisynthFilter : public GenericVideoFilter, virtual public CFilter
        {
            // Prefetch workers do not inherit the script's local variables.
            const bool m_rgba;

        public:
            CAvisynthFilter(PClip c, IScriptEnvironment* env, bool mask = false)
                : GenericVideoFilter(c), m_rgba(mask || (vi.IsRGB32() && env->GetVar("RGBA").AsBool())) {}

            PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) {
                PVideoFrame frame = child->GetFrame(n, env);

                env->MakeWritable(&frame);

                SubPicDesc dst;
                dst.w = vi.width;
                dst.h = vi.height;
                dst.pitch = frame->GetPitch();
                dst.bits = (BYTE*)frame->GetWritePtr();
                dst.bpp = vi.BitsPerPixel();
                dst.type =
                    vi.IsRGB32() ? (m_rgba ? MSP_RGBA : MSP_RGB32) :
                        vi.IsRGB24() ? MSP_RGB24 :
                        vi.IsYUY2() ? MSP_YUY2 :
                        -1;

                float fps = m_fps > 0 ? m_fps : (float)vi.fps_numerator / vi.fps_denominator;

                Render(dst, (REFERENCE_TIME)(10000000i64 * n / fps), fps);

                return frame;
            }
        };

        class CVobSubAvisynthFilter : public CVobSubFilter, public CAvisynthFilter
        {
        public:
            CVobSubAvisynthFilter(PClip c, const char* fn, IScriptEnvironment* env)
                : CVobSubFilter(CString(fn))
                , CAvisynthFilter(c, env) {
                if (!m_pSubPicProvider) {
                    env->ThrowError("VobSub: Can't open \"%s\"", fn);
                }
            }
        };

        AVSValue __cdecl VobSubCreateS(AVSValue args, void* user_data, IScriptEnvironment* env)
        {
            return (DEBUG_NEW CVobSubAvisynthFilter(args[0].AsClip(), args[1].AsString(), env));
        }

        class CTextSubAvisynthFilter : public CTextSubFilter, public CAvisynthFilter
        {
        public:
            CTextSubAvisynthFilter(PClip c, IScriptEnvironment* env, const char* fn,
                                   const TextSubRenderer& renderer, int CharSet, float fps, bool mask = false)
                : CTextSubFilter(renderer, CString(fn), CharSet, fps)
                , CAvisynthFilter(c, env, mask) {
                if (!m_pSubPicProvider) {
                    env->ThrowError("%s: Can't open \"%s\"", mask ? renderer.maskName : renderer.name, fn);
                }
            }
        };

        AVSValue __cdecl TextSubCreate(AVSValue args, void* user_data, IScriptEnvironment* env)
        {
            const auto& renderer = *static_cast<const TextSubRenderer*>(user_data);
            const int charset = args.ArraySize() >= 3 ? args[2].AsInt() : DEFAULT_CHARSET;
            const float fps = args.ArraySize() >= 4 ? static_cast<float>(args[3].AsFloat()) : -1;
            return DEBUG_NEW CTextSubAvisynthFilter(args[0].AsClip(), env, args[1].AsString(), renderer, charset, fps);
        }

        AVSValue __cdecl MaskSubCreateSIIFI(AVSValue args, void* user_data, IScriptEnvironment* env)
        {
            const auto& renderer = *static_cast<const TextSubRenderer*>(user_data);
            AVSValue rgb32("RGB32");
            AVSValue  tab[5] = {
                args[1],
                args[2],
                args[3],
                args[4],
                rgb32
            };
            AVSValue value(tab, 5);
            const char* nom[5] = {
                "width",
                "height",
                "fps",
                "length",
                "pixel_type"
            };
            AVSValue clip(env->Invoke("Blackness", value, nom));
            return (DEBUG_NEW CTextSubAvisynthFilter(clip.AsClip(), env, args[0].AsString(), renderer, DEFAULT_CHARSET, -1, true));
        }

        extern "C" __declspec(dllexport) const char* __stdcall AvisynthPluginInit(IScriptEnvironment* env)
        {
            env->AddFunction("VobSub", "cs", VobSubCreateS, 0);
            for (auto& renderer : textSubFunctions) {
                env->AddFunction(renderer.name, "cs", TextSubCreate, &renderer);
                env->AddFunction(renderer.name, "csi", TextSubCreate, &renderer);
                env->AddFunction(renderer.name, "csif", TextSubCreate, &renderer);
                env->AddFunction(renderer.maskName, "siifi", MaskSubCreateSIIFI, &renderer);
            }
            env->SetVar(env->SaveString("RGBA"), false);
            return NULL;
        }
    }

    namespace AviSynth25
    {
#include "avisynth/avisynth25.h"

        static bool s_fSwapUV = false;

        class CAvisynthFilter : public GenericVideoFilter, virtual public CFilter
        {
            // Prefetch workers do not inherit the script's local variables.
            const bool m_rgba;

        public:
            std::unique_ptr<VFRTranslator> vfr;

            CAvisynthFilter(PClip c, IScriptEnvironment* env, std::unique_ptr<VFRTranslator> times = nullptr, bool mask = false)
                : GenericVideoFilter(c), m_rgba(mask || (vi.IsRGB32() && env->GetVar("RGBA").AsBool())), vfr(std::move(times)) {}

            PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) {
                PVideoFrame frame = child->GetFrame(n, env);

                env->MakeWritable(&frame);

                SubPicDesc dst;
                dst.w = vi.width;
                dst.h = vi.height;
                dst.pitch = frame->GetPitch();
                dst.pitchUV = frame->GetPitch(PLANAR_U);
                dst.bits = (BYTE*)frame->GetWritePtr();
                dst.bitsU = frame->GetWritePtr(PLANAR_U);
                dst.bitsV = frame->GetWritePtr(PLANAR_V);
                dst.bpp = dst.pitch / dst.w * 8; //vi.BitsPerPixel();
                dst.type =
                    vi.IsRGB32() ? (m_rgba ? MSP_RGBA : MSP_RGB32)  :
                        vi.IsRGB24() ? MSP_RGB24 :
                        vi.IsYUY2() ? MSP_YUY2 :
                /*vi.IsYV12()*/ vi.pixel_type == VideoInfo::CS_YV12 ? (s_fSwapUV ? MSP_IYUV : MSP_YV12) :
                /*vi.IsIYUV()*/ vi.pixel_type == VideoInfo::CS_IYUV ? (s_fSwapUV ? MSP_YV12 : MSP_IYUV) :
                        -1;

                float fps = m_fps > 0 ? m_fps : (float)vi.fps_numerator / vi.fps_denominator;

                REFERENCE_TIME timestamp;

                if (!vfr) {
                    timestamp = (REFERENCE_TIME)(10000000i64 * n / fps);
                } else {
                    timestamp = (REFERENCE_TIME)(10000000 * vfr->TimeStampFromFrameNumber(n));
                }

                Render(dst, timestamp, fps);

                return frame;
            }
        };

        class CVobSubAvisynthFilter : public CVobSubFilter, public CAvisynthFilter
        {
        public:
            CVobSubAvisynthFilter(PClip c, const char* fn, IScriptEnvironment* env)
                : CVobSubFilter(CString(fn))
                , CAvisynthFilter(c, env) {
                if (!m_pSubPicProvider) {
                    env->ThrowError("VobSub: Can't open \"%s\"", fn);
                }
            }
        };

        AVSValue __cdecl VobSubCreateS(AVSValue args, void* user_data, IScriptEnvironment* env)
        {
            return (DEBUG_NEW CVobSubAvisynthFilter(args[0].AsClip(), args[1].AsString(), env));
        }

        class CTextSubAvisynthFilter : public CTextSubFilter, public CAvisynthFilter
        {
        public:
            CTextSubAvisynthFilter(PClip c, IScriptEnvironment* env, const char* fn,
                                   const TextSubRenderer& renderer, int CharSet, float fps,
                                   std::unique_ptr<VFRTranslator> vfr, bool mask = false)
                : CTextSubFilter(renderer, CString(fn), CharSet, fps)
                , CAvisynthFilter(c, env, std::move(vfr), mask) {
                if (!m_pSubPicProvider) {
                    env->ThrowError("%s: Can't open \"%s\"", mask ? renderer.maskName : renderer.name, fn);
                }
            }
        };

        AVSValue __cdecl TextSubCreateGeneral(AVSValue args, void* user_data, IScriptEnvironment* env)
        {
            const auto& renderer = *static_cast<const TextSubRenderer*>(user_data);
            if (!args[1].Defined()) {
                env->ThrowError("%s: You must specify a subtitle file to use", renderer.name);
            }
            std::unique_ptr<VFRTranslator> vfr;
            if (args[4].Defined()) {
                vfr = GetVFRTranslator(CString(args[4].AsString()));
                if (!vfr) env->ThrowError("%s: Cannot read timecodes", renderer.name);
            }

            return (DEBUG_NEW CTextSubAvisynthFilter(
                        args[0].AsClip(),
                        env,
                        args[1].AsString(),
                        renderer,
                        args[2].AsInt(DEFAULT_CHARSET),
                        (float)args[3].AsFloat(-1),
                        std::move(vfr)));
        }

        AVSValue __cdecl TextSubSwapUV(AVSValue args, void* user_data, IScriptEnvironment* env)
        {
            s_fSwapUV = args[0].AsBool(false);
            return AVSValue();
        }

        AVSValue __cdecl MaskSubCreate(AVSValue args, void* user_data, IScriptEnvironment* env)/*SIIFI*/
        {
            const auto& renderer = *static_cast<const TextSubRenderer*>(user_data);
            if (!args[0].Defined()) {
                env->ThrowError("%s: You must specify a subtitle file to use", renderer.maskName);
            }
            if (!args[3].Defined() && !args[6].Defined()) {
                env->ThrowError("%s: You must specify either FPS or a VFR timecodes file", renderer.maskName);
            }
            std::unique_ptr<VFRTranslator> vfr;
            if (args[6].Defined()) {
                vfr = GetVFRTranslator(CString(args[6].AsString()));
                if (!vfr) env->ThrowError("%s: Cannot read timecodes", renderer.maskName);
            }

            AVSValue rgb32("RGB32");
            AVSValue fps(args[3].AsFloat(25));
            AVSValue tab[5] = {
                args[1],
                args[2],
                fps,
                args[4],
                rgb32
            };
            AVSValue value(tab, 5);
            const char* nom[5] = {
                "width",
                "height",
                "fps",
                "length",
                "pixel_type"
            };
            AVSValue clip(env->Invoke("Blackness", value, nom));
            return (DEBUG_NEW CTextSubAvisynthFilter(
                        clip.AsClip(),
                        env,
                        args[0].AsString(),
                        renderer,
                        args[5].AsInt(DEFAULT_CHARSET),
                        (float)args[3].AsFloat(-1),
                        std::move(vfr), true));
        }

        extern "C" __declspec(dllexport) const char* __stdcall AvisynthPluginInit2(IScriptEnvironment* env)
        {
            env->AddFunction("VobSub", "cs", VobSubCreateS, 0);
            for (auto& renderer : textSubFunctions) {
                env->AddFunction(renderer.name, "c[file]s[charset]i[fps]f[vfr]s", TextSubCreateGeneral, &renderer);
                env->AddFunction(renderer.maskName, "[file]s[width]i[height]i[fps]f[length]i[charset]i[vfr]s", MaskSubCreate, &renderer);
            }
            env->AddFunction("TextSubSwapUV", "b", TextSubSwapUV, 0);
            env->SetVar(env->SaveString("RGBA"), false);
            return NULL;
        }
    }

    namespace VapourSynth
    {
        struct Filter
        {
            VSNode* clip;
            double fps;
            std::unique_ptr<CFilter> subtitles;
            std::unique_ptr<VFRTranslator> vfr;
            std::vector<BYTE> packed;
        };

        HRESULT BlendRgb(ISimpleSubPic& subtitle, SubPicDesc& dst, VSFrame* frame,
                         std::vector<BYTE>& bgr, const VSAPI* api)
        {
            // VapourSynth stores separate R/G/B planes. AlphaBlt expects packed BGR.
            dst.bits = bgr.data();
            dst.pitch = dst.w * 3;
            dst.bpp = 24;
            for (int plane = 0; plane < 3; ++plane) {
                const auto* src = api->getReadPtr(frame, plane);
                const auto stride = api->getStride(frame, plane);
                for (int y = 0; y < dst.h; ++y) {
                    auto* row = dst.bits + y * dst.pitch;
                    for (int x = 0; x < dst.w; ++x)
                        row[3 * x + 2 - plane] = src[y * stride + x];
                }
            }
            HRESULT hr = subtitle.AlphaBlt(&dst);
            if (FAILED(hr)) return hr;
            for (int plane = 0; plane < 3; ++plane) {
                auto* dest = api->getWritePtr(frame, plane);
                const auto stride = api->getStride(frame, plane);
                for (int y = 0; y < dst.h; ++y) {
                    const auto* row = dst.bits + y * dst.pitch;
                    for (int x = 0; x < dst.w; ++x)
                        dest[y * stride + x] = row[3 * x + 2 - plane];
                }
            }
            return hr;
        }

        HRESULT BlendYuv16(ISimpleSubPic& subtitle, SubPicDesc& dst, VSFrame* frame,
                           std::vector<BYTE>& packed, const VSAPI* api)
        {
            // P016 has a full Y plane followed by interleaved 16-bit U/V samples.
            dst.bits = packed.data();
            dst.pitch = dst.w * 2;
            dst.bpp = 16;
            auto* uv = reinterpret_cast<uint16_t*>(dst.bits + dst.pitch * dst.h);
            auto* luma = api->getWritePtr(frame, 0);
            auto* u = reinterpret_cast<uint16_t*>(api->getWritePtr(frame, 1));
            auto* v = reinterpret_cast<uint16_t*>(api->getWritePtr(frame, 2));
            const auto pitchY = api->getStride(frame, 0);
            const auto pitchU = api->getStride(frame, 1) / 2;
            const auto pitchV = api->getStride(frame, 2) / 2;
            for (int y = 0; y < dst.h; ++y)
                memcpy(dst.bits + y * dst.pitch, luma + y * pitchY, dst.pitch);
            for (int y = 0; y < dst.h / 2; ++y) {
                for (int x = 0; x < dst.w / 2; ++x) {
                    uv[y * dst.w + 2 * x] = u[y * pitchU + x];
                    uv[y * dst.w + 2 * x + 1] = v[y * pitchV + x];
                }
            }
            HRESULT hr = subtitle.AlphaBlt(&dst);
            if (FAILED(hr)) return hr;
            for (int y = 0; y < dst.h; ++y)
                memcpy(luma + y * pitchY, dst.bits + y * dst.pitch, dst.pitch);
            for (int y = 0; y < dst.h / 2; ++y) {
                for (int x = 0; x < dst.w / 2; ++x) {
                    u[y * pitchU + x] = uv[y * dst.w + 2 * x];
                    v[y * pitchV + x] = uv[y * dst.w + 2 * x + 1];
                }
            }
            return hr;
        }

        const VSFrame* VS_CC GetFrame(int n, int reason, void* instance, void**, VSFrameContext* ctx,
                                     VSCore* core, const VSAPI* api)
        {
            auto& filter = *static_cast<Filter*>(instance);
            if (reason == arInitial)
                api->requestFrameFilter(n, filter.clip, ctx);
            if (reason != arAllFramesReady) return nullptr;

            const auto* vi = api->getVideoInfo(filter.clip);
            SubPicDesc dst;
            dst.w = vi->width;
            dst.h = vi->height;
            dst.type = vi->format.colorFamily == cfRGB ? MSP_RGB24 :
                       vi->format.bitsPerSample == 16 ? MSP_P016 : MSP_IYUV;
            dst.vidrect = CRect(0, 0, dst.w, dst.h);
            const double seconds = filter.vfr ? filter.vfr->TimeStampFromFrameNumber(n) : n / filter.fps;
            const double ticks = seconds * 10000000.0;
            if (!std::isfinite(ticks) || ticks < double(INT64_MIN) || ticks >= double(INT64_MAX)) {
                api->setFilterError("xyvsf: invalid subtitle timestamp", ctx);
                return nullptr;
            }
            const auto rt = static_cast<REFERENCE_TIME>(ticks);

            CAutoLock lock(&RenderLock());
            CComPtr<ISimpleSubPic> subtitle;
            const HRESULT hr = filter.subtitles->LookupSubPic(dst, rt, filter.fps, &subtitle);
            if (FAILED(hr)) {
                api->setFilterError("xyvsf: failed to initialize subtitle rendering", ctx);
                return nullptr;
            }
            const VSFrame* src = api->getFrameFilter(n, filter.clip, ctx);
            if (!subtitle) return src;
            VSFrame* frame = api->copyFrame(src, core);
            api->freeFrame(src);

            HRESULT result;
            if (dst.type == MSP_RGB24) {
                result = BlendRgb(*subtitle, dst, frame, filter.packed, api);
            } else if (dst.type == MSP_P016) {
                result = BlendYuv16(*subtitle, dst, frame, filter.packed, api);
            } else {
                dst.bpp = 8;
                dst.pitch = static_cast<int>(api->getStride(frame, 0));
                dst.pitchUV = static_cast<int>(api->getStride(frame, 1));
                dst.bits = api->getWritePtr(frame, 0);
                dst.bitsU = api->getWritePtr(frame, 1);
                dst.bitsV = api->getWritePtr(frame, 2);
                result = subtitle->AlphaBlt(&dst);
            }
            if (FAILED(result)) {
                api->freeFrame(frame);
                api->setFilterError("xyvsf: failed to blend subtitle", ctx);
                return nullptr;
            }
            return frame;
        }

        void VS_CC Free(void* instance, VSCore*, const VSAPI* api)
        {
            auto* filter = static_cast<Filter*>(instance);
            api->freeNode(filter->clip);
            delete filter;
        }

        void VS_CC Create(const VSMap* in, VSMap* out, void* userData, VSCore* core, const VSAPI* api)
        try {
            // Only the text functions supply a renderer preset. VobSub reads bitmap subtitles.
            const auto* renderer = static_cast<const TextSubRenderer*>(userData);
            std::unique_ptr<VSNode, decltype(api->freeNode)> clip(api->mapGetNode(in, "clip", 0, nullptr), api->freeNode);
            const auto* vi = api->getVideoInfo(clip.get());
            const auto& fmt = vi->format;
            const bool yuv420 = fmt.colorFamily == cfYUV && fmt.subSamplingW == 1 && fmt.subSamplingH == 1;
            const bool rgb24 = fmt.colorFamily == cfRGB && fmt.bitsPerSample == 8;
            if (!vi->width || !vi->height || fmt.sampleType != stInteger ||
                !(rgb24 || (yuv420 && (fmt.bitsPerSample == 8 || fmt.bitsPerSample == 16)))) {
                api->mapSetError(out, "xyvsf: expected constant-size YUV420P8, YUV420P16 or RGB24 video");
                return;
            }

            int error;
            std::unique_ptr<VFRTranslator> vfr;
            const char* timecodes = api->mapGetData(in, "vfr", 0, &error);
            if (!error) {
                if (strlen(timecodes) != size_t(api->mapGetDataSize(in, "vfr", 0, nullptr))) {
                    api->mapSetError(out, "xyvsf: invalid timecodes path");
                    return;
                }
                vfr = GetVFRTranslator(CA2W(timecodes, CP_UTF8));
                if (!vfr) {
                    api->mapSetError(out, "xyvsf: cannot read timecodes");
                    return;
                }
            }
            double fps = api->mapGetFloat(in, "fps", 0, &error);
            if (error) {
                fps = vi->fpsDen ? double(vi->fpsNum) / vi->fpsDen : 0;
                // Timecodes supply timestamps. Frame-based subtitle formats still need a nominal rate.
                if (!fps && vfr) fps = 25;
            }
            if (!std::isfinite(fps) || fps <= 0) {
                api->mapSetError(out, renderer ? "xyvsf: specify a positive fps or provide vfr timecodes"
                                               : "xyvsf: VobSub requires a constant frame rate");
                return;
            }
            auto charset = api->mapGetInt(in, "charset", 0, &error);
            if (error) charset = DEFAULT_CHARSET;
            if (charset < 0 || charset > 255) {
                api->mapSetError(out, "xyvsf: charset must be a Windows character set from 0 to 255");
                return;
            }
            const char* file = api->mapGetData(in, "file", 0, nullptr);
            if (!*file || strlen(file) != size_t(api->mapGetDataSize(in, "file", 0, nullptr))) {
                api->mapSetError(out, "xyvsf: expected a subtitle file path");
                return;
            }

            auto filter = std::make_unique<Filter>();
            filter->fps = fps;
            filter->vfr = std::move(vfr);
            const CString path(CA2W(file, CP_UTF8));
            if (renderer)
                filter->subtitles = std::make_unique<CTextSubFilter>(*renderer, path, static_cast<int>(charset));
            else
                filter->subtitles = std::make_unique<CVobSubFilter>(path);
            if (filter->subtitles->GetFileName().IsEmpty()) {
                api->mapSetError(out, "xyvsf: cannot open subtitle file");
                return;
            }
            if (rgb24 || fmt.bitsPerSample == 16) {
                if (int64_t(vi->width) * vi->height > INT_MAX / 3) {
                    api->mapSetError(out, "xyvsf: frame exceeds the packed buffer limit");
                    return;
                }
                filter->packed.resize(size_t(vi->width) * vi->height * 3);
            }

            const VSFilterDependency dependency = {clip.get(), rpStrictSpatial};
            filter->clip = clip.release();
            api->createVideoFilter(out, renderer ? renderer->name : "VobSub", vi, GetFrame, Free, fmParallelRequests,
                                   &dependency, 1, filter.release(), core);
        } catch (const std::bad_alloc&) {
            api->mapSetError(out, "xyvsf: cannot allocate subtitle filter or frame buffer");
        }

        VS_EXTERNAL_API(void) VapourSynthPluginInit2(VSPlugin* plugin, const VSPLUGINAPI* api)
        {
            api->configPlugin("com.xy.vsfilter", "xyvsf", "xy-VSFilter",
                              VS_MAKE_VERSION(1, 0), VAPOURSYNTH_API_VERSION, 0, plugin);
            for (auto& renderer : textSubFunctions)
                api->registerFunction(renderer.name, "clip:vnode;file:data;charset:int:opt;fps:float:opt;vfr:data:opt;",
                                      "clip:vnode;", Create, &renderer, plugin);
            api->registerFunction("VobSub", "clip:vnode;file:data;", "clip:vnode;", Create, nullptr, plugin);
        }
    }

}

UINT_PTR CALLBACK OpenHookProc(HWND hDlg, UINT uiMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uiMsg) {
        case WM_NOTIFY: {
            OPENFILENAME* ofn = ((OFNOTIFY*)lParam)->lpOFN;

            if (((NMHDR*)lParam)->code == CDN_FILEOK) {
                ofn->lCustData = (LPARAM)CharSetList[SendMessage(GetDlgItem(hDlg, IDC_COMBO1), CB_GETCURSEL, 0, 0)];
            }

            break;
        }

        case WM_INITDIALOG: {
            SetWindowLongPtr(hDlg, GWLP_USERDATA, lParam);

            for (ptrdiff_t i = 0; i < CharSetLen; i++) {
                CString s;
                s.Format(_T("%s (%d)"), CharSetNames[i], CharSetList[i]);
                SendMessage(GetDlgItem(hDlg, IDC_COMBO1), CB_ADDSTRING, 0, (LPARAM)(LPCTSTR)s);
                if (CharSetList[i] == (int)((OPENFILENAME*)lParam)->lCustData) {
                    SendMessage(GetDlgItem(hDlg, IDC_COMBO1), CB_SETCURSEL, i, 0);
                }
            }

            break;
        }

        default:
            break;
    }

    return FALSE;
}
