#pragma once

#include <list>
#include "../../../subpic/color_conv_table.h"
#include "../../../subpic/ISubPic.h"
#include "../../../subtitles/SubtitleRenderBackend.h"
#include "IDirectVobSubXy.h"

class CRenderedTextSubtitle;

// The owning filter serializes access with its subtitle lock. A source may
// expose several languages (e.g. SAMI or VobSub), but has a single origin.
class SubtitleStreams
{
public:
    SubtitleStreams() = default;
    SubtitleStreams(const SubtitleStreams&) = delete;
    SubtitleStreams& operator=(const SubtitleStreams&) = delete;

    struct Source {
        CComPtr<ISubStream> stream;
        CString path; // Empty for an embedded stream.
    };

    void Clear();
    void AddExternal(ISubStream* stream, const CString& path);
    bool HasExternalSource(const CString& path) const;
    int Replace(SubtitleStreams&& next, int previousLanguage);
    void AddEmbedded(ISubStream* stream);
    void Remove(ISubStream* stream);
    const std::list<Source>& Sources() const { return m_sources; }

    int LanguageCount() const;
    HRESULT LanguageName(int language, WCHAR** name) const;
    HRESULT IsEmbedded(int language, bool* embedded) const;
    void Select(int& language, bool hidden);

    ISubStream* Current() const { return m_current ? m_current->stream.p : nullptr; }
    bool IsExternal() const { return m_current && !m_current->path.IsEmpty(); }
    CRenderedTextSubtitle* Text() const;
    SubtitleRenderBackend ActualBackend() const;
    ColorConvTable::YuvMatrixType ScriptMatrix() const;
    ColorConvTable::YuvRangeType ScriptRange() const;
    HRESULT StyleCount(int* count) const;
    HRESULT GetStyles(DirectVobSubXyOptions::SubStyle* styles, int count) const;

private:
    const Source* FindLanguage(int& index) const;
    std::list<Source> m_sources;
    // List nodes survive insertion and removal of other sources.
    const Source* m_current = nullptr;
};
