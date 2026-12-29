/*
 * Copyright (C) 2006-2026 see Authors.txt
 *
 * XSUB packet support is derived from MPC-BE's GPLv3 CXSUBSubtitle.
 */

#include "stdafx.h"
#include "XSUBSubtitle.h"

#include <algorithm>
#include <limits>

namespace
{
const size_t XSUB_HEADER_SIZE = 27 + 7 * 2 + 4 * 3;

class BitReader
{
public:
    BitReader(const BYTE* data, size_t size) : m_data(data), m_bits(size * 8), m_position(0) {}

    bool Peek(unsigned count, unsigned& value) const
    {
        if (!count || count > 24 || m_position >= m_bits) return false;
        size_t position = m_position;
        value = 0;
        while (count--) {
            value <<= 1;
            if (position < m_bits) value |= (m_data[position / 8] >> (7 - position % 8)) & 1;
            ++position;
        }
        return true;
    }

    bool Read(unsigned count, unsigned& value)
    {
        if (!count || count > 24 || m_position + count > m_bits) return false;
        size_t position = m_position;
        value = 0;
        while (count--) {
            value = (value << 1) | ((m_data[position / 8] >> (7 - position % 8)) & 1);
            ++position;
        }
        m_position = position;
        return true;
    }

    void Align() { m_position = (m_position + 7) & ~size_t(7); }
    size_t BytesRead() const { return m_position / 8; }

private:
    const BYTE* m_data;
    size_t m_bits;
    size_t m_position;
};

WORD ReadLE16(const BYTE* data)
{
    return static_cast<WORD>(data[0] | (data[1] << 8));
}

bool IsDigit(BYTE value)
{
    return value >= '0' && value <= '9';
}

bool ParsePacketTime(const BYTE* data, REFERENCE_TIME& time)
{
    if (data[2] != ':' || data[5] != ':' || data[8] != '.') return false;
    static const int offsets[] = {0, 1, 3, 4, 6, 7, 9, 10, 11};
    for (int i = 0; i < countof(offsets); ++i) {
        if (!IsDigit(data[offsets[i]])) return false;
    }
    const int hours = (data[0] - '0') * 10 + (data[1] - '0');
    const int minutes = (data[3] - '0') * 10 + (data[4] - '0');
    const int seconds = (data[6] - '0') * 10 + (data[7] - '0');
    const int milliseconds = (data[9] - '0') * 100 + (data[10] - '0') * 10 + (data[11] - '0');
    if (minutes >= 60 || seconds >= 60) return false;
    time = static_cast<REFERENCE_TIME>((((hours * 60 + minutes) * 60 + seconds) * 1000 + milliseconds)) * 10000i64;
    return true;
}

template<class Emit>
bool DecodeField(BitReader& bits, int firstRow, int rows, int width, Emit emit)
{
    for (int fieldRow = 0; fieldRow < rows; ++fieldRow) {
        const int row = firstRow + fieldRow * 2;
        int x = 0;
        while (x < width) {
            unsigned peek = 0;
            if (!bits.Peek(8, peek)) return false;
            unsigned log2 = 0;
            for (unsigned value = peek; value >>= 1;) ++log2;
            const unsigned countBits = 14 - 4 * (log2 >> 1);
            unsigned count = 0, paletteIndex = 0;
            if (!bits.Read(countBits, count) || !bits.Read(2, paletteIndex)) return false;
            if (!count) count = width - x;
            count = min(count, static_cast<unsigned>(width - x));
            emit(x, row, count, paletteIndex);
            x += count;
        }
        bits.Align();
    }
    return true;
}
}

CXSUBSubtitle::CXSUBSubtitle(CCritSec* pLock, const CString& name, LCID lcid, SIZE size)
    : CSubPicProviderImpl(pLock)
    , m_name(name)
    , m_lcid(lcid)
    , m_size(size)
{
}

STDMETHODIMP CXSUBSubtitle::NonDelegatingQueryInterface(REFIID riid, void** ppv)
{
    CheckPointer(ppv, E_POINTER);
    *ppv = NULL;
    return QI(IPersist) QI(ISubStream) QI(ISubPicProvider) __super::NonDelegatingQueryInterface(riid, ppv);
}

// Both renderers cache a frame for the reported interval. A picture starting
// or ending changes the composition even when another picture remains active.
POSITION CXSUBSubtitle::FindInterval(REFERENCE_TIME rt)
{
    POSITION last = nullptr;
    bool active = false;
    POSITION pos = m_changes.GetHeadPosition();
    while (pos && m_changes.GetAt(pos).time <= rt) {
        last = pos;
        const auto& change = m_changes.GetNext(pos);
        if (change.picture->stop > rt) active = true;
    }
    return active ? last : pos;
}

STDMETHODIMP_(POSITION) CXSUBSubtitle::GetStartPosition(REFERENCE_TIME rt, double)
{
    CAutoLock lock(&m_csCritSec);
    // Increasing subtitle delay can move the clock back without a new segment.
    constexpr REFERENCE_TIME history = 60 * 10000000i64;
    if (rt >= history) {
        POSITION pos = m_changes.GetHeadPosition();
        while (pos && m_changes.GetAt(pos).time <= rt - history) {
            POSITION old = pos;
            if (m_changes.GetNext(pos).picture->stop <= rt - history) m_changes.RemoveAt(old);
        }
    }
    return FindInterval(rt);
}

STDMETHODIMP_(POSITION) CXSUBSubtitle::GetNext(POSITION pos)
{
    CAutoLock lock(&m_csCritSec);
    return pos ? FindInterval(GetStop(pos, 0)) : nullptr;
}

STDMETHODIMP_(REFERENCE_TIME) CXSUBSubtitle::GetStart(POSITION pos, double)
{
    CAutoLock lock(&m_csCritSec);
    return pos ? m_changes.GetAt(pos).time : _I64_MIN;
}

STDMETHODIMP_(REFERENCE_TIME) CXSUBSubtitle::GetStop(POSITION pos, double)
{
    CAutoLock lock(&m_csCritSec);
    if (!pos) return _I64_MIN;
    const REFERENCE_TIME start = m_changes.GetAt(pos).time;
    while (pos && m_changes.GetAt(pos).time == start) m_changes.GetNext(pos);
    return pos ? m_changes.GetAt(pos).time : _I64_MIN;
}

STDMETHODIMP_(bool) CXSUBSubtitle::IsAnimated(POSITION)
{
    return false;
}

STDMETHODIMP CXSUBSubtitle::Render(SubPicDesc& spd, REFERENCE_TIME rt, double, RECT& bbox)
{
    CAutoLock lock(&m_csCritSec);
    if (spd.type != MSP_RGBA || !spd.bits || spd.w <= 0 || spd.h <= 0
            || spd.w > (std::numeric_limits<int>::max)() / 4 || spd.pitch < spd.w * 4) return E_INVALIDARG;

    SetRectEmpty(&bbox);
    bool rendered = false;
    POSITION pos = m_changes.GetHeadPosition();
    while (pos) {
        const auto& change = m_changes.GetNext(pos);
        if (rt < change.time) break;
        const auto& entry = change.picture;
        if (rt >= entry->stop) continue;

        // Map shared edges, not individual run widths. Adjacent runs meet even
        // at fractional scales, and changing surfaces never alters the packet.
        const auto mapX = [&](int x) { return MulDiv(x, spd.w, m_size.cx); };
        const auto mapY = [&](int y) { return MulDiv(y, spd.h, m_size.cy); };
        const int left = mapX(entry->x);
        const int top = mapY(entry->y);
        const int right = mapX(entry->x + entry->width);
        const int bottom = mapY(entry->y + entry->height);
        if (left >= right || top >= bottom) continue;

        // ParseSample bounds every run by the source canvas, so scaled
        // half-open intervals are already inside the destination.
        for (const auto& run : entry->runs) {
            const int x0 = mapX(entry->x + run.x);
            const int x1 = mapX(entry->x + run.x + run.length);
            const int y0 = mapY(entry->y + run.y);
            const int y1 = mapY(entry->y + run.y + 1);
            for (int y = y0; y < y1; ++y) {
                DWORD* row = reinterpret_cast<DWORD*>(spd.bits + static_cast<ptrdiff_t>(spd.pitch) * y);
                std::fill(row + x0, row + x1, run.color);
            }
        }
        if (!rendered) bbox = {left, top, right, bottom};
        else {
            bbox.left = min(bbox.left, left); bbox.top = min(bbox.top, top);
            bbox.right = max(bbox.right, right); bbox.bottom = max(bbox.bottom, bottom);
        }
        rendered = true;
    }
    return rendered ? S_OK : S_FALSE;
}

STDMETHODIMP CXSUBSubtitle::GetTextureSize(POSITION, SIZE& maxTextureSize, SIZE& virtualSize, POINT& virtualTopLeft)
{
    maxTextureSize = virtualSize = m_size;
    virtualTopLeft = {0, 0};
    return S_OK;
}

STDMETHODIMP_(bool) CXSUBSubtitle::IsColorTypeSupported(int type)
{
    return type == MSP_RGBA;
}

STDMETHODIMP CXSUBSubtitle::GetClassID(CLSID* pClassID)
{
    return pClassID ? *pClassID = __uuidof(this), S_OK : E_POINTER;
}

STDMETHODIMP_(int) CXSUBSubtitle::GetStreamCount() { return 1; }

STDMETHODIMP CXSUBSubtitle::GetStreamInfo(int i, WCHAR** ppName, LCID* pLCID)
{
    if (i != 0) return E_INVALIDARG;
    if (ppName) {
        *ppName = static_cast<WCHAR*>(CoTaskMemAlloc((m_name.GetLength() + 1) * sizeof(WCHAR)));
        if (!*ppName) return E_OUTOFMEMORY;
        wcscpy_s(*ppName, m_name.GetLength() + 1, CStringW(m_name));
    }
    if (pLCID) *pLCID = m_lcid;
    return S_OK;
}

STDMETHODIMP_(int) CXSUBSubtitle::GetStream() { return 0; }
STDMETHODIMP CXSUBSubtitle::SetStream(int iStream) { return iStream == 0 ? S_OK : E_INVALIDARG; }
STDMETHODIMP CXSUBSubtitle::Reload() { return S_OK; }

HRESULT CXSUBSubtitle::ParseSample(const BYTE* data, long length, REFERENCE_TIME* output)
{
    CAutoLock lock(&m_csCritSec);
    if (!data) return E_POINTER;
    if (length < static_cast<long>(XSUB_HEADER_SIZE) || data[0] != '[' || data[13] != '-' || data[26] != ']') return E_INVALIDARG;

    REFERENCE_TIME start, stop;
    if (!ParsePacketTime(data + 1, start) || !ParsePacketTime(data + 14, stop) || stop <= start)
        return E_INVALIDARG;

    auto entry = std::make_shared<Entry>();
    entry->stop = stop;

    entry->width = ReadLE16(data + 27);
    entry->height = ReadLE16(data + 29);
    entry->x = ReadLE16(data + 31);
    entry->y = ReadLE16(data + 33);
    // Some encoders write inconsistent bottom-right coordinates. The origin
    // and dimensions already specify the rectangle and bound the RLE decode.
    const size_t evenBytes = ReadLE16(data + 39);
    const size_t payloadLength = static_cast<size_t>(length) - XSUB_HEADER_SIZE;
    if (m_size.cx <= 0 || m_size.cy <= 0 || entry->width <= 0 || entry->height <= 0
            || entry->width > m_size.cx - entry->x || entry->height > m_size.cy - entry->y
            || payloadLength < static_cast<size_t>(entry->height) || payloadLength > SIZE_MAX / 8)
        return E_INVALIDARG;

    DWORD palette[4] = {};
    for (int i = 1; i < 4; ++i) {
        const BYTE* color = data + 41 + i * 3;
        palette[i] = (static_cast<DWORD>(color[0]) << 16) | (static_cast<DWORD>(color[1]) << 8) | color[2];
    }
    auto emit = [&](int x, int y, unsigned count, unsigned index) {
        // Palette index 0 is transparent. Keep any earlier picture underneath.
        if (index == 0) return;
        entry->runs.push_back({static_cast<WORD>(x), static_cast<WORD>(y), static_cast<WORD>(count), palette[index]});
    };

    const int evenRows = (entry->height + 1) / 2;
    const int oddRows = entry->height / 2;
    const BYTE* payload = data + XSUB_HEADER_SIZE;
    BitReader bits(payload, payloadLength);
    if (!DecodeField(bits, 0, evenRows, entry->width, emit)) return E_INVALIDARG;

    // A declared offset can skip padding, but some muxers leave a bogus value.
    // Keep the byte-aligned reader as the fallback for tightly packed fields.
    bool oddDecoded = false;
    if (evenBytes > bits.BytesRead() && evenBytes != 0xffff && evenBytes < payloadLength) {
        const size_t evenRuns = entry->runs.size();
        BitReader odd(payload + evenBytes, payloadLength - evenBytes);
        oddDecoded = DecodeField(odd, 1, oddRows, entry->width, emit);
        if (!oddDecoded) entry->runs.resize(evenRuns);
    }
    if (!oddDecoded && !DecodeField(bits, 1, oddRows, entry->width, emit)) return E_INVALIDARG;

    for (const auto time : {start, stop}) {
        POSITION pos = m_changes.GetTailPosition();
        while (pos && m_changes.GetAt(pos).time > time) m_changes.GetPrev(pos);
        const Change change = {time, entry};
        if (pos) m_changes.InsertAfter(pos, change);
        else m_changes.AddHead(change);
    }
    if (output) *output = start;
    return S_OK;
}

HRESULT CXSUBSubtitle::NewSegment(REFERENCE_TIME, REFERENCE_TIME, double)
{
    CAutoLock lock(&m_csCritSec);
    m_changes.RemoveAll();
    return S_OK;
}
