/* 
 *	Copyright (C) 2007 Niels Martin Hansen
 *	http://aegisub.net/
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
#include "csri_wrapper.h"
#include "TextSubRenderer.h"
#include <memory>

namespace
{
struct Renderer
{
    csri_info info;
    Plugin::TextSubRenderer preset;
};

#ifdef _DEBUG
#define CSRI_NAME(name) name "_debug"
#else
#define CSRI_NAME(name) name
#endif

Renderer renderers[] = {
    {{CSRI_NAME("vsfilter_textsub"), "2.39", "VSFilter/TextSub (guliverkli2)",
      "Gabest", "Copyright (c) 2003-2008 by Gabest and others"}, Plugin::TextSub},
    {{CSRI_NAME("vsfilter_textsub_libass"), "2.39", "VSFilter/TextSub (libass)",
      "xy-VSFilter contributors", "Copyright (c) xy-VSFilter contributors"}, Plugin::TextSubLibass},
    {{CSRI_NAME("vsfilter_textsub_mod"), "2.39", "VSFilter/TextSub (VSFilterMod)",
      "xy-VSFilter contributors", "Copyright (c) xy-VSFilter contributors"}, Plugin::TextSubMod},
};
#undef CSRI_NAME

struct Instance
{
    CCritSec lock;
    CRenderedTextSubtitle text{&lock};
    CSize size{0, 0};
};

std::unique_ptr<Instance> CreateInstance(csri_rend* handle, const csri_openflag* flags)
{
    // Some direct DLL callers pass NULL for the default renderer.
    if (!handle) handle = csri_renderer_default();
    for (const auto& renderer : renderers) {
        if (handle != &renderer) continue;
        auto preset = renderer.preset;
        // Keep the old compatibility flag on the original entry only.
        if (handle == csri_renderer_default()) {
            for (auto* flag = flags; flag; flag = flag->next) {
                if (flag->name && !strcmp(flag->name, "xy.vsfilter.compat"))
                    preset.compatibility = NormalizeVsFilterCompatibilityMode(flag->data.lval);
            }
        }
        auto instance = std::make_unique<Instance>();
        preset.Configure(instance->text);
        return instance;
    }
    return nullptr;
}
}

CSRIAPI csri_inst* csri_open_file(csri_rend* renderer, const char* filename, csri_openflag* flags)
{
    CAutoLock lock(&Plugin::RenderLock());
    if (!filename || !*filename) return nullptr;
    auto instance = CreateInstance(renderer, flags);
    if (!instance || !instance->text.Open(CString(CA2W(filename, CP_UTF8)), DEFAULT_CHARSET))
        return nullptr;
    return instance.release();
}

CSRIAPI csri_inst* csri_open_mem(csri_rend* renderer, const void* data, size_t length, csri_openflag* flags)
{
    CAutoLock lock(&Plugin::RenderLock());
    if (!data || !length || length > INT_MAX) return nullptr;
    auto instance = CreateInstance(renderer, flags);
    if (!instance || !instance->text.Open((BYTE*)data, static_cast<int>(length), DEFAULT_CHARSET,
                                           _T("CSRI memory subtitles")))
        return nullptr;
    return instance.release();
}

CSRIAPI void csri_close(csri_inst* inst)
{
    CAutoLock lock(&Plugin::RenderLock());
    delete static_cast<Instance*>(inst);
}

CSRIAPI int csri_request_fmt(csri_inst* inst, const csri_fmt* fmt)
{
    CAutoLock lock(&Plugin::RenderLock());
    if (!inst || !fmt || fmt->pixfmt != CSRI_F_BGR_ || !fmt->width || !fmt->height)
        return -1;
    static_cast<Instance*>(inst)->size = CSize(fmt->width, fmt->height);
    return 0;
}

CSRIAPI void csri_render(csri_inst* inst, csri_frame* frame, double time)
{
    CAutoLock lock(&Plugin::RenderLock());
    auto* instance = static_cast<Instance*>(inst);
    if (!instance || !instance->size.cx || !frame || frame->pixfmt != CSRI_F_BGR_ || !frame->planes[0])
        return;

    SubPicDesc spd;
    spd.w = instance->size.cx;
    spd.h = instance->size.cy;
    spd.vidrect = CRect(CPoint(0, 0), instance->size);
    // MOD blends directly into BGRX. Preserve the historical surface for the other modes.
    spd.type = instance->text.m_vsfilter_compatibility_mode == VSFILTER_COMPATIBILITY_MOD
        ? MSP_RGB32 : MSP_RGBA;
    spd.bpp = 32;
    spd.bits = frame->planes[0];
    spd.pitch = static_cast<int>(frame->strides[0]);

    CRect bbox;
    instance->text.Render(spd, static_cast<REFERENCE_TIME>(time * 10000000), 25.0, bbox);
}

CSRIAPI void* csri_query_ext(csri_rend*, csri_ext_id)
{
    return nullptr;
}

CSRIAPI csri_rend* csri_renderer_byext(unsigned n_ext, csri_ext_id*)
{
    return n_ext == 0 ? csri_renderer_default() : nullptr;
}

CSRIAPI csri_info* csri_renderer_info(csri_rend* rend)
{
    if (!rend) rend = csri_renderer_default();
    for (auto& renderer : renderers)
        if (rend == &renderer) return &renderer.info;
    return nullptr;
}

CSRIAPI csri_rend* csri_renderer_byname(const char* name, const char* specific)
{
    if (!name) return nullptr;
    for (auto& renderer : renderers) {
        if (!strcmp(name, renderer.info.name) && (!specific || !strcmp(specific, renderer.info.specific)))
            return &renderer;
    }
    return nullptr;
}

CSRIAPI csri_rend* csri_renderer_default()
{
    return &renderers[0];
}

CSRIAPI csri_rend* csri_renderer_next(csri_rend* prev)
{
    for (size_t i = 1; i < _countof(renderers); ++i)
        if (prev == &renderers[i - 1]) return &renderers[i];
    return nullptr;
}
