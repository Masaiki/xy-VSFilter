#pragma once
#include <ass/ass.h>
#include <memory>
#include <future>
#include "XySubRenderIntf.h"

class AssRenderPool;
using AssFrame = std::shared_future<CComPtr<IXySubRenderFrame>>;

class XySubRenderFrame;
struct XySubRenderFrameConfig;

XySubRenderFrame* CompositeLibassImages(ASS_Image* img,
                                        const XySubRenderFrameConfig& cfg,
                                        int max_bitmap_count,
                                        __int64 rt);

struct ASS_LibraryDeleter
{
    void operator()(ASS_Library *p) { if (p) ass_library_done(p); }
};

struct ASS_RendererDeleter
{
    void operator()(ASS_Renderer *p) { if (p) ass_renderer_done(p); }
};

struct ASS_TrackDeleter
{
    void operator()(ASS_Track *p) { if (p) ass_free_track(p); }
};

struct ASS_Context
{
	ASS_Context();
	~ASS_Context();
	bool m_assloaded = false;
	bool m_assfontloaded = false;
	std::unique_ptr<ASS_Library, ASS_LibraryDeleter> m_ass;
	std::unique_ptr<ASS_Renderer, ASS_RendererDeleter> m_renderer;
	std::unique_ptr<ASS_Track, ASS_TrackDeleter> m_track;
	bool LoadASSFile(CString path);
	bool LoadASSTrack(char *data, int size);
	void LoadASSFont(IPin *pPin, IFilterGraph *pGraph);
	void UnloadASS();
	void StopPreRendering();
	bool CanPreRender() const { return !!m_pool; }
	AssFrame QueueFrame(const XySubRenderFrameConfig& cfg, SIZE storage, int limit,
	                    REFERENCE_TIME rt, double fps, bool predict);
private:
	std::unique_ptr<AssRenderPool> m_pool;
};
