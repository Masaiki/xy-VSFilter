/*
 * (C) 2006-2012 see Authors.txt
 *
 * This file is part of MPC-HC.
 *
 * MPC-HC is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * MPC-HC is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */


#include "stdafx.h"
#include "DVBSub.h"
#include "../DSUtil/GolombBuffer.h"

#if ENABLE_XY_LOG_DVB
#define TRACE_DVB(_x_)		{CString tmp;tmp.Format _x_; XY_LOG_TRACE( tmp.GetString() );}
#else
#define TRACE_DVB __noop
#endif

#define BUFFER_CHUNK_GROW 0x1000

CDVBSub::CDVBSub(void)
    : CBaseSub(ST_DVB)
{
    m_nBufferReadPos  = 0;
    m_nBufferWritePos = 0;
    m_nBufferSize     = 0;
    m_pBuffer         = NULL;
}

CDVBSub::~CDVBSub(void)
{
    Reset();
    delete [] m_pBuffer;
}

CDVBSub::DVB_PAGE* CDVBSub::FindPage(REFERENCE_TIME rt)
{
    POSITION pos = m_Pages.GetHeadPosition();

    while (pos) {
        DVB_PAGE* pPage = m_Pages.GetNext(pos);

        if (rt >= pPage->rtStart && rt < pPage->rtStop) {
            return pPage;
        }
    }

    return NULL;
}

CDVBSub::DVB_CLUT* CDVBSub::FindClut(DVB_PAGE* pPage, BYTE bClutId)
{
    if (pPage != NULL) {
        POSITION pos = pPage->CLUTs.GetHeadPosition();

        while (pos) {
            DVB_CLUT* pCLUT = pPage->CLUTs.GetNext(pos);

            if (pCLUT->id == bClutId) {
                return pCLUT;
            }
        }
    }
    return NULL;
}

CompositionObject* CDVBSub::FindObject(DVB_PAGE* pPage, short sObjectId)
{
    if (pPage != NULL) {
        POSITION pos = pPage->objects.GetHeadPosition();

        while (pos) {
            CompositionObject* pObject = pPage->objects.GetNext(pos);

            if (pObject->m_object_id_ref == sObjectId) {
                return pObject;
            }
        }
    }
    return NULL;
}

HRESULT CDVBSub::AddToBuffer(BYTE* pData, int nSize)
{
    if (nSize <= 0) {
        return S_FALSE;
    }
    const bool bFirstChunk = nSize >= 3 && !memcmp(pData, "\x20\x00\x0f", 3);

    if (m_nBufferWritePos > 0 || bFirstChunk) {
        if (bFirstChunk) {
            m_nBufferWritePos = 0;
            m_nBufferReadPos  = 0;
        }

        if (nSize > 20 * BUFFER_CHUNK_GROW - m_nBufferWritePos) {
            Reset();
            return E_INVALIDARG;
        }

        if (m_nBufferWritePos + nSize > m_nBufferSize) {
            BYTE* pPrev = m_pBuffer;
            m_nBufferSize = max(m_nBufferWritePos + nSize, m_nBufferSize + BUFFER_CHUNK_GROW);
            m_pBuffer = DEBUG_NEW BYTE[m_nBufferSize];
            if (pPrev != NULL) {
                memcpy_s(m_pBuffer, m_nBufferSize, pPrev, m_nBufferWritePos);
                delete [] pPrev;
            }
        }
        memcpy_s(m_pBuffer + m_nBufferWritePos, m_nBufferSize - m_nBufferWritePos, pData, nSize);
        m_nBufferWritePos += nSize;
        return S_OK;
    }
    return S_FALSE;
}

#define MARKER              \
    if (gb.BitRead(1) != 1) \
    {                       \
        return E_FAIL;      \
    }

HRESULT CDVBSub::ParseSample(IMediaSample* pSample, REFERENCE_TIME* sampleStart)
{
    CheckPointer(pSample, E_POINTER);
    if (sampleStart) *sampleStart = INVALID_TIME;
    HRESULT hr;
    BYTE* pData = NULL;
    int nSize;
    DVB_SEGMENT_TYPE nCurSegment;

    hr = pSample->GetPointer(&pData);
    if (FAILED(hr) || pData == NULL) {
        if (sampleStart && hr == S_OK) {
            REFERENCE_TIME timeStart = INVALID_TIME, timeStop = INVALID_TIME;
            if (SUCCEEDED(pSample->GetTime(&timeStart, &timeStop))) *sampleStart = timeStart;
        }
        return hr;
    }
    nSize = pSample->GetActualDataLength();

    if (nSize <= 0) {
        return S_FALSE;
    }
    if (nSize >= 4 && !memcmp(pData, "\x00\x00\x01\xbd", 4)) {
        if (nSize < 9) {
            return VFW_E_SAMPLE_REJECTED;
        }
        CGolombBuffer gb(pData, nSize);

        gb.SkipBytes(4);
        WORD wLength = (WORD)gb.BitRead(16);

        if (gb.BitRead(2) != 2) {
            return E_FAIL;  // type
        }

        gb.BitRead(2);      // scrambling
        gb.BitRead(1);      // priority
        gb.BitRead(1);      // alignment
        gb.BitRead(1);      // copyright
        gb.BitRead(1);      // original
        BYTE fpts = (BYTE)gb.BitRead(1);    // fpts
        BYTE fdts = (BYTE)gb.BitRead(1);    // fdts
        gb.BitRead(1);      // escr
        gb.BitRead(1);      // esrate
        gb.BitRead(1);      // dsmtrickmode
        gb.BitRead(1);      // morecopyright
        gb.BitRead(1);      // crc
        gb.BitRead(1);      // extension
        const int headerLength = gb.ReadByte();
        if (headerLength > gb.RemainingSize() || (fdts && !fpts)
                || (fpts && headerLength < (fdts ? 10 : 5)) || (wLength && wLength < headerLength + 3)) {
            return VFW_E_SAMPLE_REJECTED;
        }

        if (fpts) {
            BYTE b = (BYTE)gb.BitRead(4);
            if (!(fdts && b == 3 || !fdts && b == 2)) {
                return E_FAIL;
            }

            REFERENCE_TIME pts = 0;
            pts |= gb.BitRead(3) << 30;
            MARKER; // 32..30
            pts |= gb.BitRead(15) << 15;
            MARKER; // 29..15
            pts |= gb.BitRead(15);
            MARKER; // 14..0
            pts = 10000 * pts / 90;

            m_rtStart = pts;
            m_rtStop  = pts + 1;
        } else {
            m_rtStart = INVALID_TIME;
            m_rtStop  = INVALID_TIME;
        }

        nSize -= 9 + headerLength;
        pData += 9 + headerLength;
        HRESULT timeHr = pSample->GetTime(&m_rtStart, &m_rtStop);
        if (sampleStart && SUCCEEDED(timeHr)) *sampleStart = m_rtStart;
        pSample->GetMediaTime(&m_rtStart, &m_rtStop);
    } else {
        HRESULT timeHr = pSample->GetTime(&m_rtStart, &m_rtStop);
        if (SUCCEEDED(timeHr)) {
            if (sampleStart) *sampleStart = m_rtStart;
            pSample->SetTime(&m_rtStart, &m_rtStop);
        }
    }

    hr = AddToBuffer(pData, nSize);
    if (hr == S_OK) {
        CGolombBuffer gb(m_pBuffer + m_nBufferReadPos, m_nBufferWritePos - m_nBufferReadPos);
        int nLastPos = 0;

        while (gb.RemainingSize() >= 6) { // Ensure there is enough data to parse the entire segment header
            if (gb.ReadByte() == 0x0F) {
                TRACE_DVB((_T("DVB - ParseSample\n")));

                WORD wPageId;
                WORD wSegLength;

                nCurSegment = (DVB_SEGMENT_TYPE) gb.ReadByte();
                wPageId = gb.ReadShort();
                wSegLength = gb.ReadShort();

                if (gb.RemainingSize() < wSegLength) {
                    hr = S_FALSE;
                    break;
                }

                CGolombBuffer segment(gb.GetBufferPos(), wSegLength);
                gb.SkipBytes(wSegLength);
                switch (nCurSegment) {
                    case PAGE: {
                        CAutoPtr<DVB_PAGE> pPage;
                        if (FAILED(ParsePage(segment, wSegLength, pPage))) {
                            break;
                        }
                        if (m_pCurrentPage != NULL) {
                            TRACE_DVB((_T("DVB - Force End display"))); 
                            EnqueuePage(m_rtStart); 
                        }
                        UpdateTimeStamp(m_rtStart);

                        if (pPage->pageState == DPS_ACQUISITION || pPage->pageState == DPS_MODE_CHANGE) {
                            m_pCurrentPage = pPage;
                            m_pCurrentPage->rtStart = m_rtStart;
                            m_pCurrentPage->rtStop  = m_pCurrentPage->rtStart + m_pCurrentPage->pageTimeOut * 10000000LL;

                            TRACE_DVB((_T("DVB - Page started [pageState = %d] %s, TimeOut = %ds\n"), m_pCurrentPage->pageState, ReftimeToString(m_rtStart), m_pCurrentPage->pageTimeOut));
                        } else if (!m_Pages.IsEmpty()) {
                            m_pCurrentPage = pPage;
                            m_pCurrentPage->rtStart = m_rtStart;
                            m_pCurrentPage->rtStop  = m_pCurrentPage->rtStart + m_pCurrentPage->pageTimeOut * 10000000LL;

                            // Copy data from the previous page
                            DVB_PAGE* pPrevPage = m_Pages.GetTail();

                            // PCS supplies this page's visible list and coordinates.
                            // Region definitions persist by ID, including temporarily hidden regions.
                            m_pCurrentPage->regions = pPrevPage->regions;

                            for (POSITION pos = pPrevPage->objects.GetHeadPosition(); pos;) {
                                m_pCurrentPage->objects.AddTail(pPrevPage->objects.GetNext(pos)->Copy());
                            }

                            for (POSITION pos = pPrevPage->CLUTs.GetHeadPosition(); pos;) {
                                m_pCurrentPage->CLUTs.AddTail(DEBUG_NEW DVB_CLUT(*pPrevPage->CLUTs.GetNext(pos)));
                            }

                            TRACE_DVB((_T("DVB - Page started [update] %s, TimeOut = %ds\n"), ReftimeToString(m_rtStart), m_pCurrentPage->pageTimeOut));
                        } else {
                            TRACE_DVB((_T("DVB - Page update ignored %s\n"), ReftimeToString(m_rtStart)));
                        }
                    }
                    break;
                    case REGION:
                        ParseRegion(segment, wSegLength);
                        TRACE_DVB((_T("DVB - Region\n")));
                        break;
                    case CLUT:
                        ParseClut(segment, wSegLength);
                        TRACE_DVB((_T("DVB - Clut\n")));
                        break;
                    case OBJECT:
                        ParseObject(segment, wSegLength);
                        TRACE_DVB((_T("DVB - Object\n")));
                        break;
                    case DISPLAY:
                        ParseDisplay(segment, wSegLength);
                        TRACE_DVB((_T("DVB - Display\n")));
                        break;
                    case END_OF_DISPLAY:
                        if (m_pCurrentPage == NULL) {
                            TRACE_DVB((_T("DVB - Ignored End display %s: no current page\n"), ReftimeToString(m_rtStart)));
                        } else if (m_pCurrentPage->rtStart < m_rtStart) {
                            TRACE_DVB((_T("DVB - End display")));
                            EnqueuePage(m_rtStart);
                        } else {
                            TRACE_DVB((_T("DVB - Ignored End display %s: no information on page duration\n"), ReftimeToString(m_rtStart)));
                        }
                        break;
                    default:
                        break;
                }
                nLastPos = gb.GetPos();
            }
        }
        m_nBufferReadPos += nLastPos;
    }

    return hr;
}

void CDVBSub::EndOfStream()
{
    // Enqueue the last page if necessary.
    TRACE_DVB((_T("DVB - EndOfStream")));
    if (m_pCurrentPage) {
        TRACE_DVB((_T(": Enqueue last page")));
        EnqueuePage(INVALID_TIME);
    } else {
        TRACE_DVB((_T(" ignored: no page to enqueue\n")));
    }
}

void CDVBSub::Render(SubPicDesc& spd, REFERENCE_TIME rt, RECT& bbox)
{
    DVB_PAGE* pPage = FindPage(rt);

    ::SetRectEmpty(&bbox);
    if (pPage != NULL) {
        pPage->rendered = true;
        TRACE_DVB((_T("DVB - Renderer - %s - %s\n"), ReftimeToCString(pPage->rtStart), ReftimeToCString(pPage->rtStop)));
        for (int i = 0; i < pPage->regionCount; i++) {
            const auto& position = pPage->positions[i];
            const auto found = pPage->regions.find(position.id);
            if (found == pPage->regions.end()) {
                continue;
            }
            const DVB_REGION* pRegion = &found->second;
            DVB_CLUT* pCLUT = FindClut(pPage, pRegion->CLUT_id);
            if (pRegion->depth >= 1 && pRegion->depth <= 3) {
                DVB_PALETTE* palette = pCLUT ? &pCLUT->palettes[pRegion->depth - 1] : nullptr;
                for (int j = 0; j < pRegion->objectCount; j++) {
                    const DVB_OBJECT& object = pRegion->objects[j];
                    // The object is drawn inside its region, clipped to the subtitle buffer; FillSolidRect
                    // does not clip. The buffer can be smaller than the display: DirectVobSub draws on
                    // the video frame, e.g. 704x576 video under the default 720x576 display.
                    const int nX = position.horizAddr + object.object_horizontal_position;
                    const int nY = position.vertAddr  + object.object_vertical_position;
                    const int nXEnd = min(position.horizAddr + pRegion->width,  spd.w);
                    const int nYEnd = min(position.vertAddr  + pRegion->height, spd.h);
                    if (nX >= nXEnd || nY >= nYEnd) {
                        TRACE_DVB((_T("DVB - Renderer - object %d of region %d not visible in the %dx%d buffer\n"), object.object_id, position.id, spd.w, spd.h));
                        continue;
                    }
                    CompositionObject*  pObject = FindObject(pPage, object.object_id);
                    if (pObject) {
                        // The pixel decoders draw from (nX, nY) up to these bounds.
                        pObject->m_width  = nXEnd - nX;
                        pObject->m_height = nYEnd - nY;

                        CompositionObject::ColorType color_type = m_colorTypeSetting;
                        if (color_type==CompositionObject::NONE)
                        {
                            color_type = m_Display.width >= 720 ? CompositionObject::YUV_Rec709 : CompositionObject::YUV_Rec601;
                        }
                        pObject->SetPalette(palette ? palette->size : 0, palette ? palette->entries : nullptr, color_type,
                            m_yuvRangeSetting==CompositionObject::RANGE_NONE ? CompositionObject::RANGE_TV : m_yuvRangeSetting);
                        pObject->RenderDvb(spd, nX, nY, pRegion->depth, &bbox);
                        TRACE_DVB((_T(" --> %d/%d - %d/%d\n"), i + 1, pPage->regionCount, j + 1, pRegion->objectCount));
                    }
                }
            }
        }
    }
}

HRESULT CDVBSub::GetTextureSize(POSITION pos, SIZE& MaxTextureSize, SIZE& VideoSize, POINT& VideoTopLeft)
{
    MaxTextureSize.cx = VideoSize.cx = m_Display.width;
    MaxTextureSize.cy = VideoSize.cy = m_Display.height;

    VideoTopLeft.x  = 0;
    VideoTopLeft.y  = 0;

    return S_OK;
}

POSITION CDVBSub::GetStartPosition(REFERENCE_TIME rt, double fps /* = 0 */)
{
    DVB_PAGE* pPage;

    // Keep the last definitions available for a later normal-case update.
    while (m_Pages.GetCount() > 1) {
        pPage = m_Pages.GetHead();
        if (pPage->rtStop < rt) {
            if (!pPage->rendered) {
                TRACE_DVB((_T("DVB - remove unrendered object, %s - %s\n"), ReftimeToCString(pPage->rtStart), ReftimeToCString(pPage->rtStop)));
            }
            m_Pages.RemoveHead();
            delete pPage;
        } else {
            break;
        }
    }

    POSITION	pos = m_Pages.GetHeadPosition();

    while (pos) {
        DVB_PAGE*	pPage = m_Pages.GetAt (pos);

        if (rt >= pPage->rtStart && rt < pPage->rtStop) {
            break;
        }
        else if( rt < pPage->rtStart )
        {
            pos = NULL;
            break;
        }

        m_Pages.GetNext(pos);
    }
    return pos;
}

POSITION CDVBSub::GetNext(POSITION pos)
{
    m_Pages.GetNext(pos);
    return pos;
}

REFERENCE_TIME CDVBSub::GetStart(POSITION nPos)
{
    DVB_PAGE* pPage = m_Pages.GetAt(nPos);
    return pPage != NULL ? pPage->rtStart : INVALID_TIME;
}

REFERENCE_TIME CDVBSub::GetStop(POSITION nPos)
{
    DVB_PAGE* pPage = m_Pages.GetAt(nPos);
    return pPage != NULL ? pPage->rtStop : INVALID_TIME;
}

void CDVBSub::Reset()
{
    m_nBufferReadPos  = 0;
    m_nBufferWritePos = 0;
    m_pCurrentPage.Free();

    DVB_PAGE* pPage;
    while (m_Pages.GetCount() > 0) {
        pPage = m_Pages.RemoveHead();
        delete pPage;
    }
}

HRESULT CDVBSub::SetYuvType( ColorType colorType, YuvRangeType yuvRangeType )
{
    m_colorTypeSetting = colorType;
    m_yuvRangeSetting = yuvRangeType;
    return S_OK;
}

HRESULT CDVBSub::ParsePage(CGolombBuffer& gb, WORD wSegLength, CAutoPtr<DVB_PAGE>& pPage)
{
    if (wSegLength < 2 || (wSegLength - 2) % 6) {
        return E_INVALIDARG;
    }

    pPage.Attach(DEBUG_NEW DVB_PAGE());
    pPage->pageTimeOut = gb.ReadByte();
    pPage->pageVersionNumber = (BYTE)gb.BitRead(4);
    pPage->pageState = (BYTE)gb.BitRead(2);
    pPage->regionCount = 0;
    gb.BitRead(2);  // Reserved
    while (!gb.IsEOF() && pPage->regionCount < MAX_REGIONS) {
        DVB_REGION_POSITION& region = pPage->positions[pPage->regionCount++];
        region.id = gb.ReadByte();
        gb.ReadByte();
        region.horizAddr = gb.ReadShort();
        region.vertAddr = gb.ReadShort();
    }

    return S_OK;
}

HRESULT CDVBSub::ParseDisplay(CGolombBuffer& gb, WORD wSegLength)
{
    if (wSegLength < 5 || ((*gb.GetBufferPos() & 8) && wSegLength < 13)) {
        return E_INVALIDARG;
    }
    m_Display.version_number = (BYTE)gb.BitRead(4);
    m_Display.display_window_flag = (BYTE)gb.BitRead(1);
    gb.BitRead(3);  // reserved
    m_Display.width = int(WORD(gb.ReadShort())) + 1;
    m_Display.height = int(WORD(gb.ReadShort())) + 1;
    if (m_Display.display_window_flag) {
        m_Display.horizontal_position_minimun = gb.ReadShort();
        m_Display.horizontal_position_maximum = gb.ReadShort();
        m_Display.vertical_position_minimun = gb.ReadShort();
        m_Display.vertical_position_maximum = gb.ReadShort();
    }

    return S_OK;
}

HRESULT CDVBSub::ParseRegion(CGolombBuffer& gb, WORD wSegLength)
{
    if (wSegLength < 10) {
        return E_INVALIDARG;
    }
    if (!m_pCurrentPage) {
        return S_FALSE;
    }
    const BYTE id = gb.ReadByte();
    DVB_REGION region;
    region.version_number = (BYTE)gb.BitRead(4);
    region.fill_flag = (BYTE)gb.BitRead(1);
    gb.BitRead(3);  // Reserved
    region.width  = gb.ReadShort();
    region.height = gb.ReadShort();
    region.level_of_compatibility = (BYTE)gb.BitRead(3);
    region.depth = (BYTE)gb.BitRead(3);
    gb.BitRead(2);  // Reserved
    region.CLUT_id = gb.ReadByte();
    region._8_bit_pixel_code = gb.ReadByte();
    region._4_bit_pixel_code = (BYTE)gb.BitRead(4);
    region._2_bit_pixel_code = (BYTE)gb.BitRead(2);
    gb.BitRead(2);  // Reserved

    region.objectCount = 0;
    while (!gb.IsEOF() && region.objectCount < MAX_OBJECTS) {
        if (gb.RemainingSize() < 6) {
            return E_INVALIDARG;
        }
        DVB_OBJECT& object = region.objects[region.objectCount++];
        object.object_id = gb.ReadShort();
        object.object_type = (BYTE)gb.BitRead(2);
        object.object_provider_flag = (BYTE)gb.BitRead(2);
        object.object_horizontal_position = (short)gb.BitRead(12);
        gb.BitRead(4);
        object.object_vertical_position = (short)gb.BitRead(12);
        if (object.object_type == 1 || object.object_type == 2) {
            if (gb.RemainingSize() < 2) {
                return E_INVALIDARG;
            }
            object.foreground_pixel_code = gb.ReadByte();
            object.background_pixel_code = gb.ReadByte();
        }
    }
    m_pCurrentPage->regions[id] = region;
    return S_OK;
}

HRESULT CDVBSub::ParseClut(CGolombBuffer& gb, WORD wSegLength)
{
    if (!m_pCurrentPage || wSegLength < 2) {
        return E_INVALIDARG;
    }
    // Update only the signalled entries. Keep the previous table intact on a short read.
    const BYTE id = gb.ReadByte();
    DVB_CLUT* target = FindClut(m_pCurrentPage, id);
    DVB_CLUT clut = target ? *target : DVB_CLUT{};
    bool defined[3][256] = {};
    clut.id = id;
    clut.version_number = gb.ReadByte() >> 4;
    while (!gb.IsEOF()) {
        if (gb.RemainingSize() < 2) {
            return E_INVALIDARG;
        }
        HDMV_PALETTE entry;
        entry.entry_id = gb.ReadByte();
        const BYTE flags = gb.ReadByte();
        const bool fullRange = (flags & 1) != 0;
        if (gb.RemainingSize() < (fullRange ? 4 : 2)) {
            return E_INVALIDARG;
        }
        if (fullRange) {
            entry.Y = gb.ReadByte();
            entry.Cr = gb.ReadByte();
            entry.Cb = gb.ReadByte();
            entry.T = 0xff - gb.ReadByte();
        } else {
            entry.Y = (BYTE)gb.BitRead(6) << 2;
            entry.Cr = (BYTE)gb.BitRead(4) << 4;
            entry.Cb = (BYTE)gb.BitRead(4) << 4;
            entry.T = 0xff - ((BYTE)gb.BitRead(2) << 6);
        }
        if (!entry.Y) {
            entry.Cr = entry.Cb = entry.T = 0;
        }
        for (int family = 0; family < 3; ++family) {
            if ((flags & (0x80 >> family)) && !defined[family][entry.entry_id]) {
                DVB_PALETTE& palette = clut.palettes[family];
                int slot = 0;
                while (slot < palette.size && palette.entries[slot].entry_id != entry.entry_id) ++slot;
                if (slot == palette.size) ++palette.size;
                palette.entries[slot] = entry;
                defined[family][entry.entry_id] = true;
            }
        }
    }
    if (target) {
        *target = clut;
    } else {
        m_pCurrentPage->CLUTs.AddTail(DEBUG_NEW DVB_CLUT(clut));
    }
    return S_OK;
}

HRESULT CDVBSub::ParseObject(CGolombBuffer& gb, WORD wSegLength)
{
    if (!m_pCurrentPage || wSegLength < 3) {
        return E_INVALIDARG;
    }
    const short id = gb.ReadShort();
    const BYTE flags = gb.ReadByte();
    if (flags & 0x0c) {
        return E_NOTIMPL;
    }
    if (gb.RemainingSize() < 4) {
        return E_INVALIDARG;
    }
    const BYTE* data = gb.GetBufferPos();
    const WORD topLength = gb.ReadShort();
    const WORD bottomLength = gb.ReadShort();
    if (topLength + bottomLength > gb.RemainingSize()) {
        return E_INVALIDARG;
    }
    CompositionObject* object = FindObject(m_pCurrentPage, id);
    if (!object) {
        object = DEBUG_NEW CompositionObject();
        object->m_object_id_ref = id;
        m_pCurrentPage->objects.AddTail(object);
    }
    object->m_version_number = flags >> 4;
    object->SetRLEData(data, wSegLength - 3, wSegLength - 3);
    return S_OK;
}

HRESULT CDVBSub::EnqueuePage(REFERENCE_TIME rtStop)
{
    if (m_pCurrentPage->rtStart < rtStop && m_pCurrentPage->rtStop > rtStop) {
        m_pCurrentPage->rtStop = rtStop;
    }
    TRACE_DVB((_T(" %s (%s - %s)\n"), ReftimeToString(rtStop), ReftimeToString(m_pCurrentPage->rtStart), ReftimeToString(m_pCurrentPage->rtStop)));
    m_Pages.AddTail(m_pCurrentPage.Detach());

    return S_OK;
}

HRESULT CDVBSub::UpdateTimeStamp(REFERENCE_TIME rtStop)
{
    HRESULT hr = S_FALSE;
    POSITION pos = m_Pages.GetTailPosition();
    while (pos) {
        DVB_PAGE* pPage = m_Pages.GetPrev(pos);
        if (pPage->rtStop > rtStop) {
            TRACE_DVB((_T("DVB - Updated end of display %s - %s --> %s - %s\n"), ReftimeToString(pPage->rtStart), ReftimeToString(pPage->rtStop),
                ReftimeToString(pPage->rtStart), ReftimeToString(rtStop)));
            pPage->rtStop = rtStop;
            hr = S_OK;
        } else {
            break;
        }
    }

    return hr;
}
