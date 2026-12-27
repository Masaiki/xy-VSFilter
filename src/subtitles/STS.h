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

#pragma once

#include <functional>

#include <atlcoll.h>
#include <baseclasses/wxutil.h>
#include "TextFile.h"
#include "GFN.h"
#include "libass_context.h"
#include <map>
#include <vector>
#include <unordered_map>
#include "XySubRenderIntf.h"
#include "SubtitleRenderBackend.h"
#include "TextRendererMode.h"
#include "VsFilterCompatibility.h"
#include "mod_style.h"
#include "SubtitleTextFormats.h"

typedef enum {TIME, FRAME} tmode; // the meaning of STSEntry::start/end

//Coordinate System 2: target scale applied

typedef int    IntCoor2;
typedef float  FloatCoor2;
typedef double DoubleCoor2;
typedef POINT  POINTCoor2;
typedef CPoint CPointCoor2;
typedef SIZE   SIZECoor2;
typedef CSize  CSizeCoor2;
typedef RECT   RECTCoor2;
typedef CRect  CRectCoor2;
typedef FwRect FwRectCoor2;

struct STSStyleBase
{
    int     charSet;
    CString fontName;
    double  fontSize;  // height
    int     fontWeight;
    bool    fItalic;
    bool    fUnderline;
    bool    fStrikeOut;

    bool operator == (const STSStyleBase& s)const;
};

LOGFONTA& operator <<= (LOGFONTA& lfa, const STSStyleBase& s);
LOGFONTW& operator <<= (LOGFONTW& lfw, const STSStyleBase& s);

struct STSStyle: public STSStyleBase
{
public:
    FwRect   marginRect;   // measured from the sides
    int      scrAlignment; // 1 - 9: as on the numpad, 0: default
    int      borderStyle;  // 0: outline, 1: opaque box
    double   outlineWidthX, outlineWidthY;
    double   shadowDepthX, shadowDepthY;
    COLORREF colors[4];    // usually: {primary, secondary, outline/background, shadow}
    BYTE     alpha[4];

    double   fontScaleX, fontScaleY; // percent
    double   fontSpacing;  // +/- pixels

    double   fBlur;
    double   fGaussianBlur;
    double   fontAngleZ, fontAngleX, fontAngleY;
    double   fontShiftX, fontShiftY;
    int      relativeTo;   // 0: window, 1: video, 2: undefined (~window)
                           // Edit: NOT supported now

    STSStyle();

    void SetDefault();

	bool operator == (const STSStyle& s)const;
    bool operator != (const STSStyle& s) const {
        return !(*this == s);
    };
	bool IsFontStyleEqual(const STSStyle& s) const;

    void operator = (const LOGFONT& lf);

    friend CString& operator <<= (CString& style, const STSStyle& s);
    friend STSStyle& operator <<= (STSStyle& s, const CString& style);
};

typedef ::boost::flyweights::flyweight<STSStyle, ::boost::flyweights::no_locking> FwSTSStyle;

//for FwSTSStyle
static inline std::size_t hash_value(const STSStyleBase& s)
{    
    std::size_t hash = CStringElementTraits<CString>::Hash(s.fontName);
    hash = (hash<<5) + (hash) + s.charSet;
    hash = (hash<<5) + (hash) + hash_value(s.fontSize);
    hash = (hash<<5) + (hash) + s.fontWeight;
    hash = (hash<<5) + (hash) + s.fItalic;          //Todo: fix me
    hash = (hash<<5) + (hash) + s.fUnderline;
    hash = (hash<<5) + (hash) + s.fStrikeOut;
    return  hash;
}

static inline std::size_t hash_value(const STSStyle& s)
{
    //Todo: fix me
    std::size_t hash = hash_value(static_cast<const STSStyleBase&>(s));
    hash = (hash<<5) + (hash) + s.colors[0];
    hash = (hash<<5) + (hash) + s.colors[2];
    hash = (hash<<5) + (hash) + hash_value(s.fontScaleX);
    hash = (hash<<5) + (hash) + hash_value(s.fontScaleY);
    hash = (hash<<5) + (hash) + hash_value(s.fontAngleX);
    hash = (hash<<5) + (hash) + hash_value(s.fontAngleY);
    hash = (hash<<5) + (hash) + hash_value(s.fontAngleZ);
    hash = (hash<<5) + (hash) + hash_value(s.fontShiftX);
    hash = (hash<<5) + (hash) + hash_value(s.fontShiftY);

    return  hash;
}

class CSTSStyleMap : public CAtlMap<CString, STSStyle*, CStringElementTraits<CString> >
{
public:
    CSTSStyleMap() {}
    virtual ~CSTSStyleMap() {Free();}
    void Free();
};

typedef struct
{
    CStringW str;
    bool     fUnicode;
    CString  style, actor, effect;
    CRect    marginRect;
    int      layer;
    int      start, end;
    int      readorder;
    int      samiClass = -1; // Unclassified paragraphs are shared across languages.

    bool AppliesToStream(int stream) const { return samiClass < 0 || samiClass == stream; }
} STSEntry;

class STSSegment
{
public:
    int start, end;
    bool animated; //if this segment has animate effect
    CAtlArray<int> subs;

    STSSegment()                             {animated=false;}
    STSSegment(int s, int e)                 {start = s; end = e; animated = false;}
    STSSegment(const STSSegment& stss)       {*this = stss;}
    void operator = (const STSSegment& stss) {start = stss.start; end = stss.end; animated = stss.animated; subs.Copy(stss.subs);}
};

// Keep Matroska payloads verbatim. Only the destination parser knows the
// header's field order.
struct AssPacket
{
    CStringA data;
    REFERENCE_TIME start, stop;

    long long StartMs() const { return start / 10000; }
    long long EndMs() const { return StartMs() + DurationMs(); }
    long long DurationMs() const { return (stop - start) / 10000; }
};

// A segment is the lifetime of streamed events. ReadOrder controls ordering,
// not identity. Each backend parses the same bytes on delivery and replay.
struct EmbeddedAssTrack
{
    CStringA header;
    bool ass2 = false;
    // Borrowed from the input connection for embedded font lookup.
    IPin* pin = nullptr;
    IFilterGraph* graph = nullptr;

    void Append(AssPacket packet);
    void ResetEvents();
    void Prune(long long deadline);
    const std::vector<AssPacket>& Packets() const { return m_packets; }
    long long HeaderDeadline() const { return m_header_deadline; }

private:
    std::vector<AssPacket> m_packets;
    long long m_next_end = LLONG_MAX;
    // CodecPrivate may contain Dialogue lines. They must not reappear when
    // reparsing the header, even if playback moves back or pruning stops.
    long long m_header_deadline = LLONG_MIN;
};

class CSimpleTextSubtitle
{
    friend class CSubtitleEditorDlg;

protected:
    CAtlArray<STSEntry>   m_entries;
    CAtlArray<STSSegment> m_segments;
    std::vector<CStringW> m_samiClasses;
    int m_samiStream = 0;
    virtual void OnChanged() {}

public:
    bool           m_simple;
    CString        m_name;
    LCID           m_lcid;
    tmode          m_mode;
    CTextFile::enc m_encoding;
    CString        m_path;
    CString        m_mod_resource_path;
    ModImageCache  m_mod_image_cache;
    SubtitleTextFormat m_textFormat;
    WebVTTContext  m_webVTTContext;

    CSize          m_dstScreenSize;
    CSize          m_layoutRes;
    bool HasLayoutRes() const { return m_layoutRes.cx > 0 && m_layoutRes.cy > 0; }
    int            m_defaultWrapStyle;
    int            m_collisions;
    bool           m_fScaledBAS;

    CSTSStyleMap   m_styles;

    bool           m_fForcedDefaultStyle;
    STSStyle       m_defaultStyle;

    enum EPARCompensationType
    {
        EPCTDisabled     = 0,
        EPCTDownscale    = 1,
        EPCTUpscale      = 2,
        EPCTAccurateSize = 3
    };

    EPARCompensationType m_ePARCompensationType;
    double               m_dPARCompensation;

    enum YCbCrMatrix
    {
        YCbCrMatrix_BT601,
        YCbCrMatrix_BT709,
        YCbCrMatrix_BT2020,
        YCbCrMatrix_AUTO
    };
    enum YCbCrRange
    {
        YCbCrRange_PC,
        YCbCrRange_TV,
        YCbCrRange_AUTO
    };
    YCbCrMatrix    m_eYCbCrMatrix;
    YCbCrRange     m_eYCbCrRange;
public:
    std::function<void(const CString&)> m_warning_callback;

    CSimpleTextSubtitle();
    virtual ~CSimpleTextSubtitle();

    virtual void Copy(CSimpleTextSubtitle& sts);
    virtual void Empty();

    bool IsEmpty();

    void Sort(bool fRestoreReadorder = false);
    void RemoveAllEntries();
    void CreateSegments();

    // Only interactive callers should display parse errors.
    bool Open(CString fn, int CharSet, CString name = _T(""), CString* error = nullptr);
    bool Open(CTextFile* f            , int CharSet, CString name);
    bool Open(BYTE     * data, int len, int CharSet, CString name);
    void EnsureLegacyEventsLoaded();
    bool SaveAs(CString fn, exttype et, double fps = -1, CTextFile::enc = CTextFile::DEFAULT_ENCODING);

    void Add(CStringW str, bool fUnicode, int start, int end, CString style = CString(_T("Default")), 
        const CString& actor  = CString(_T("")), 
        const CString& effect = CString(_T("")), 
        const CRect& marginRect = CRect(0,0,0,0), int layer = 0, int readorder = -1);
    //void Add(CStringW str, bool fUnicode, int start, int end, const CString& style, const CString& actor, const CString& effect, const CRect& marginRect, int layer, int readorder);
    //void Add(CStringW str, bool fUnicode, int start, int end);

    //add an STSEntry obj to the array
    //NO addition segments added
    //remember to call sort when all STSEntrys are ready
    void AddSTSEntryOnly(CStringW str, bool fUnicode, int start, int end, CString style = _T("Default"), const CString& actor = _T(""), const CString& effect = _T(""), const CRect& marginRect = CRect(0,0,0,0), int layer = 0, int readorder = -1);

    STSStyle* CreateDefaultStyle(int CharSet);
    void ChangeUnknownStylesToDefault();
    void AddStyle(CString name, STSStyle* style); // style will be stored and freed in Empty() later

    bool SetDefaultStyle(STSStyle& s);
    bool GetDefaultStyle(STSStyle& s);

    void SetForceDefaultStyle(bool value);

    void ConvertToTimeBased (double fps);
    void ConvertToFrameBased(double fps);

    int  TranslateStart(int i, double fps);
    int  TranslateEnd  (int i, double fps);
    int  SearchSub     (int t, double fps);

    int  TranslateSegmentStart   (int i, double fps);
    int  TranslateSegmentEnd     (int i, double fps);

    //find the first STSSegment with stop time > @t
    //@iSegment: return the index, 0 based, of the STSSegment found, return STSSegments count if all STSSegments' stop time are NOT bigger than @t
    //@nSegment: return the STSSegments count
    //@return: the ptr to the STSSegment found, return NULL if such STSSegment not exist
    const STSSegment* SearchSubs(int t, double fps, /*[out]*/ int* iSegment = NULL, int* nSegments = NULL);

    //find STSSegment with a duration containing @t, i.e. with a start time <= @t and a stop time > @t
    //@iSegment: return the index, 0 based, of the STSSegment found. Return -1 if such STSSegment not exist
    //@nSegment: return the STSSegments count
    //@return: the ptr to the STSSegment found, return NULL if such STSSegment not exist
    STSSegment* SearchSubs2(int t, double fps, /*[out]*/ int* iSegment=NULL, int* nSegments=NULL);

    // Materializes deferred ASS events on indexed segment access.
    const STSSegment* GetSegment(int iSegment);

    STSStyle* GetStyle(int i);
    bool      GetStyle(int i, STSStyle* const stss);
    int       GetCharSet(int i);
    bool      IsEntryUnicode(int i);
    void      ConvertUnicode(int i, bool fUnicode);

    CStringW GetStrW (int i, bool fSSA = false);
    CStringW GetStrWA(int i, bool fSSA = false);

#  define GetStr GetStrW

    void SetStr(int i, CStringW str, bool fUnicode);

    friend bool OpenSami(CTextFile* file, CSimpleTextSubtitle& ret, int CharSet);
    friend bool OpenMicroDVD(CTextFile* file, CSimpleTextSubtitle& ret, int CharSet);
private:
    void ClearParsedContent();
    bool Open(CTextFile* f, int CharSet, CString name, bool defer_events, CString* error);
    bool CopyStyles(const CSTSStyleMap& styles, bool fAppend = false);
    bool m_legacy_events_deferred;
    bool m_opening_from_memory;

protected:
    int m_source_charset = DEFAULT_CHARSET;

    // Declared before the context so its non-owning view survives until teardown.
    EmbeddedAssTrack m_embedded;

public:
    bool HasEmbeddedAss() const { return !m_embedded.header.IsEmpty(); }
    bool HasAssSource() const { return HasEmbeddedAss() || m_ass_context.HasFileSource(); }
    ASS_Context m_ass_context{m_defaultStyle};
    SubtitleRenderBackend m_render_backend;
    TextRendererMode m_text_renderer_mode;
    VsFilterCompatibilityMode m_vsfilter_compatibility_mode;
    std::map<CStringW, STSStyle> m_original_styles;
};

extern BYTE   CharSetList[];
extern TCHAR* CharSetNames[];
extern int    CharSetLen;

class CHtmlColorMap : public CAtlMap<CString, DWORD, CStringElementTraits<CString> > {public: CHtmlColorMap();};
extern CHtmlColorMap g_colors;
COLORREF ParseHtmlColor(CStringW value);
