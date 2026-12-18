/*
 * (C) 2006-2013 see Authors.txt 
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
#include "HdmvSub.h"
#include "../DSUtil/GolombBuffer.h"

#if ENABLE_XY_LOG_HDMVSUB
#define TRACE_HDMVSUB(_x_)		{CString tmp;tmp.Format _x_; XY_LOG_TRACE( tmp.GetString() );}
#else
#define TRACE_HDMVSUB __noop
#endif


CHdmvSub::CHdmvSub(void)
    : CBaseSub(ST_HDMV)
    , m_nCurSegment(NO_SEGMENT)
    , m_pSegBuffer(NULL)
    , m_nTotalSegBuffer(0)
    , m_nSegBufferPos(0)
    , m_nSegSize(0)
    , m_pCurrentPresentationSegment(NULL)
{
}

CHdmvSub::~CHdmvSub()
{
    Reset();

    delete [] m_pSegBuffer;
}


void CHdmvSub::AllocSegment(int nSize)
{
    if (nSize > m_nTotalSegBuffer) {
        delete [] m_pSegBuffer;
        m_pSegBuffer = DEBUG_NEW BYTE[nSize];
        m_nTotalSegBuffer = nSize;
    }
    m_nSegBufferPos = 0;
    m_nSegSize = nSize;
}

POSITION CHdmvSub::GetStartPosition(REFERENCE_TIME rt, double fps /* = 0*/)
{
    return GetStartPosition(rt, fps, true);
}

POSITION CHdmvSub::GetStartPosition(REFERENCE_TIME rt, double fps, bool CleanOld)
{
    HDMV_PRESENTATION_SEGMENT* pPresentationSegment;

    if (CleanOld) {
        // Cleanup old PG
        while (m_pPresentationSegments.GetCount() > 0) {
            pPresentationSegment = m_pPresentationSegments.GetHead();
            if (pPresentationSegment->rtStop < rt) {
                TRACE_HDMVSUB( (_T("CHdmvSub:HDMV Remove Presentation segment %d  %lS => %lS (rt=%lS)\n"), pPresentationSegment->composition_descriptor.nNumber,
                              ReftimeToString(pPresentationSegment->rtStart), ReftimeToString(pPresentationSegment->rtStop), ReftimeToString(rt)) );
                m_pPresentationSegments.RemoveHead();
                delete pPresentationSegment;
            } else {
                break;
            }
        }
    }
 // log first 2 objects
 //   {
 //       POSITION pos = m_pPresentationSegments.GetHeadPosition();
 //       for (int i=0;i<2 && pos!=NULL; i++)
 //       {
 //           CompositionObject*	pObject = m_pPresentationSegments.GetNext(pos);
 //           TRACE_HDMVSUB( (_T("CHdmvSub:HDMV cur %d object %d  %lS => %lS\n"), i, pObject->GetRLEDataSize(),
 //               ReftimeToCString (pObject->m_rtStart), ReftimeToCString(pObject->m_rtStop)));
 //       }
 //   }

    POSITION	pos = m_pPresentationSegments.GetHeadPosition();

    while (pos) {
        HDMV_PRESENTATION_SEGMENT* pPresentationSegment = m_pPresentationSegments.GetAt (pos);

        if (rt >= pPresentationSegment->rtStart && rt < pPresentationSegment->rtStop) {
            break;
        }
        else if( rt < pPresentationSegment->rtStart )
        {
            pos = NULL;
            break;
        }

        m_pPresentationSegments.GetNext(pos);
    }
    return pos;
}

HRESULT CHdmvSub::ParseSample(IMediaSample* pSample)
{
    CheckPointer(pSample, E_POINTER);
    HRESULT hr;
    REFERENCE_TIME rtStart = INVALID_TIME, rtStop = INVALID_TIME;
    BYTE* pData = NULL;
    int lSampleLen;

    hr = pSample->GetPointer(&pData);
    if (FAILED(hr) || pData == NULL) {
        return hr;
    }
    lSampleLen = pSample->GetActualDataLength();

    pSample->GetTime(&rtStart, &rtStop);

    return ParseSample(pData, lSampleLen, rtStart, rtStop);
}

HRESULT CHdmvSub::ParseSample(BYTE* pData, int lSampleLen, REFERENCE_TIME rtStart, REFERENCE_TIME rtStop)
{
    HRESULT hr = S_OK;

    if (pData && lSampleLen > 0) {
        CGolombBuffer SampleBuffer(pData, lSampleLen);

        while (!SampleBuffer.IsEOF()) {
            if (m_nCurSegment == NO_SEGMENT) {
                if (!m_headerSize) {
                    m_segmentStart = rtStart;
                }
                const int count = min(3 - m_headerSize, SampleBuffer.RemainingSize());
                SampleBuffer.ReadBuffer(m_header + m_headerSize, count);
                m_headerSize += count;
                if (m_headerSize < 3) {
                    break;
                }
                m_headerSize = 0;
                HDMV_SEGMENT_TYPE nSegType = (HDMV_SEGMENT_TYPE)m_header[0];
                const int nUnitSize = (m_header[1] << 8) | m_header[2];

                switch (nSegType) {
                case PALETTE:
                case OBJECT:
                case PRESENTATION_SEG:
                case END_OF_DISPLAY:
                case WINDOW_DEF:
                case INTERACTIVE_SEG:
                case HDMV_SUB1:
                case HDMV_SUB2:
                    m_nCurSegment = nSegType;
                    AllocSegment(nUnitSize);
                    break;
                default:
                    return VFW_E_SAMPLE_REJECTED;
                }
            }

            if (m_nCurSegment != NO_SEGMENT) {
                if (m_nSegBufferPos < m_nSegSize) {
                    int nSize = min(m_nSegSize - m_nSegBufferPos, SampleBuffer.RemainingSize());
                    SampleBuffer.ReadBuffer(m_pSegBuffer + m_nSegBufferPos, nSize);
                    m_nSegBufferPos += nSize;
                }

                if (m_nSegBufferPos >= m_nSegSize) {
                    CGolombBuffer SegmentBuffer(m_pSegBuffer, m_nSegSize);

                    switch (m_nCurSegment) {
                    case PALETTE:
                        TRACE_HDMVSUB( (_T("CHdmvSub:PALETTE            rtStart=%10I64d\n"), rtStart) );
                        ParsePalette(&SegmentBuffer, m_nSegSize);
                        break;
                    case OBJECT:
                        TRACE_HDMVSUB( (_T("CHdmvSub:OBJECT             %lS\n"), ReftimeToCString(rtStart)) );
                        ParseObject(&SegmentBuffer, m_nSegSize);
                        break;
                    case PRESENTATION_SEG:
                        TRACE_HDMVSUB( (_T("CHdmvSub:PRESENTATION_SEG   %lS (size=%d)\n"), ReftimeToCString(rtStart), m_nSegSize) );

                        ParsePresentationSegment(m_segmentStart, &SegmentBuffer);

                        break;
                    case WINDOW_DEF:
                        //TRACE_HDMVSUB( (_T("CHdmvSub:WINDOW_DEF         %lS\n"), ReftimeToCString(rtStart)) );
                        break;
                    case END_OF_DISPLAY:
                        // The next PCS determines the stop time. Leave headroom for
                        // segment offsets and midpoint calculations in the providers.
                        EnqueuePresentationSegment(_I64_MAX / 2);
                        break;
                    default:
                        TRACE_HDMVSUB( (_T("CHdmvSub:UNKNOWN Seg %d     rtStart=0x%10dd\n"), m_nCurSegment, rtStart) );
                    }

                    m_nCurSegment = NO_SEGMENT;
                }
            }
        }
    }

    return hr;
}

void CHdmvSub::ParsePresentationSegment(REFERENCE_TIME rt, CGolombBuffer* pGBuffer)
{
    if (rt == INVALID_TIME || pGBuffer->RemainingSize() < 11) {
        return;
    }

    CAutoPtr<HDMV_PRESENTATION_SEGMENT> segment(DEBUG_NEW HDMV_PRESENTATION_SEGMENT());

    segment->rtStart = rt;
    segment->rtStop  = _I64_MAX;

    ParseVideoDescriptor(pGBuffer, &segment->video_descriptor);
    ParseCompositionDescriptor(pGBuffer, &segment->composition_descriptor);
    segment->palette_update_flag = !!(pGBuffer->ReadByte() & 0x80);
    segment->CLUT.id = pGBuffer->ReadByte();
    const int objectCount = pGBuffer->ReadByte();

    TRACE_HDMVSUB( (_T("CHdmvSub::ParsePresentationSegment Size = %d, state = %#x, nObjectNumber = %d\n"), pGBuffer->GetSize(),
                  segment->composition_descriptor.bState, objectCount) );

    // Also finish streams that omit END between display sets.
    EnqueuePresentationSegment(rt);
    if (!m_pPresentationSegments.IsEmpty()) {
        auto previous = m_pPresentationSegments.GetTail();
        previous->rtStop = min(previous->rtStop, rt);
    }
    if (segment->composition_descriptor.bState != 0) {
        ClearEpoch();
    }
    // A complete PCS header ends the previous page even if its new object list is lost.
    for (int index = 0; index < objectCount; index++) {
        CAutoPtr<CompositionObject> object(DEBUG_NEW CompositionObject());
        if (!ParseCompositionObject(pGBuffer, object)) {
            return;
        }
        segment->objects.AddTail(object.Detach());
    }
    m_pCurrentPresentationSegment = segment.Detach();
}

void CHdmvSub::EnqueuePresentationSegment(REFERENCE_TIME rt)
{
    CAutoPtr<HDMV_PRESENTATION_SEGMENT> segment(m_pCurrentPresentationSegment);
    m_pCurrentPresentationSegment = NULL;
    if (!segment) {
        return;
    }

    POSITION pos = segment->objects.GetHeadPosition();
    while (pos) {
        POSITION current = pos;
        CompositionObject* object = segment->objects.GetNext(pos);
        CompositionObject* data = FindObject(object->m_object_id_ref);
        if (!data || !data->IsRLEComplete()) {
            segment->objects.RemoveAt(current);
            delete object;
            continue;
        }
        object->m_width = data->m_width;
        object->m_height = data->m_height;
        object->SetRLEData(data->GetRLEData(), data->GetRLEDataSize(), data->GetRLEDataSize());
    }
    if (!segment->objects.IsEmpty()) {
        segment->rtStop = rt;
        segment->CLUT = m_CLUTs[segment->CLUT.id];
        TRACE_HDMVSUB( (_T("CHdmvSub: Enqueue Presentation Segment %d - %lS => %lS\n"), segment->composition_descriptor.nNumber,
                      ReftimeToCString(segment->rtStart), ReftimeToCString(segment->rtStop)) );
        m_pPresentationSegments.AddTail(segment.Detach());
    }
}

void CHdmvSub::ParsePalette(CGolombBuffer* pGBuffer, unsigned short nSize)  // #497
{
    if (nSize < 2 || (nSize - 2) % sizeof(HDMV_PALETTE) != 0 || nSize - 2 > sizeof(m_CLUTs[0].palette)) {
        return;
    }
    BYTE palette_id = pGBuffer->ReadByte();
    HDMV_CLUT& CLUT = m_CLUTs[palette_id];

    CLUT.id = palette_id;
    CLUT.version_number = pGBuffer->ReadByte();

    CLUT.size = (nSize - 2) / sizeof(HDMV_PALETTE);

    for (int i = 0; i < CLUT.size; i++) {
        CLUT.palette[i].entry_id = pGBuffer->ReadByte();

        CLUT.palette[i].Y  = pGBuffer->ReadByte();
        CLUT.palette[i].Cr = pGBuffer->ReadByte();
        CLUT.palette[i].Cb = pGBuffer->ReadByte();
        CLUT.palette[i].T  = pGBuffer->ReadByte();
    }
}

void CHdmvSub::ParseObject(CGolombBuffer* pGBuffer, unsigned short nUnitSize)   // #498
{
    if (nUnitSize < 4) {
        return;
    }
    const WORD id = pGBuffer->ReadShort();
    const BYTE version = pGBuffer->ReadByte();
    const BYTE sequence = pGBuffer->ReadByte();
    CompositionObject* object = FindObject(id);
    if (sequence & 0x80) {
        if (object) {
            object->ClearRLEData();
        }
        if (nUnitSize < 11) {
            return;
        }
        const int object_data_length = (int)pGBuffer->BitRead(24);
        if (object_data_length <= 4 || nUnitSize - 11 > object_data_length - 4) {
            return;
        }
        if (!object) {
            object = AllocateObject();
            if (!object) return;
            object->m_object_id_ref = id;
        }
        object->m_version_number = version;

        object->m_width = pGBuffer->ReadShort();
        object->m_height = pGBuffer->ReadShort();

        object->SetRLEData(pGBuffer->GetBufferPos(), nUnitSize - 11, object_data_length - 4);

        TRACE_HDMVSUB( (_T("CHdmvSub:ParseObject %d (size=%ld, %dx%d)\n"), id, object_data_length, object->m_width, object->m_height) );
    } else if (object && object->GetRLEDataSize() && !object->IsRLEComplete() && version == object->m_version_number) {
        object->AppendRLEData(pGBuffer->GetBufferPos(), nUnitSize - 4);
    } else {
        return;
    }
    if (object->IsRLEComplete() != !!(sequence & 0x40)) {
        object->ClearRLEData();
    }
}

bool CHdmvSub::ParseCompositionObject(CGolombBuffer* pGBuffer, CompositionObject* pCompositionObject)
{
    if (pGBuffer->RemainingSize() < 8) {
        return false;
    }
    BYTE bTemp;
    pCompositionObject->m_object_id_ref = pGBuffer->ReadShort();
    pCompositionObject->m_window_id_ref = pGBuffer->ReadByte();
    bTemp = pGBuffer->ReadByte();
    pCompositionObject->m_object_cropped_flag = !!(bTemp & 0x80);
    pCompositionObject->m_forced_on_flag = !!(bTemp & 0x40);
    pCompositionObject->m_horizontal_position = pGBuffer->ReadShort();
    pCompositionObject->m_vertical_position = pGBuffer->ReadShort();

    if (pCompositionObject->m_object_cropped_flag) {
        if (pGBuffer->RemainingSize() < 8) {
            return false;
        }
        pCompositionObject->m_cropping_horizontal_position = pGBuffer->ReadShort();
        pCompositionObject->m_cropping_vertical_position = pGBuffer->ReadShort();
        pCompositionObject->m_cropping_width = pGBuffer->ReadShort();
        pCompositionObject->m_cropping_height = pGBuffer->ReadShort();
    }
    return true;
}

void CHdmvSub::ParseVideoDescriptor(CGolombBuffer* pGBuffer, VIDEO_DESCRIPTOR* pVideoDescriptor)
{
    pVideoDescriptor->nVideoWidth = pGBuffer->ReadShort();
    pVideoDescriptor->nVideoHeight = pGBuffer->ReadShort();
    pVideoDescriptor->bFrameRate = pGBuffer->ReadByte();
}

void CHdmvSub::ParseCompositionDescriptor(CGolombBuffer* pGBuffer, COMPOSITION_DESCRIPTOR* pCompositionDescriptor)
{
    pCompositionDescriptor->nNumber = pGBuffer->ReadShort();
    pCompositionDescriptor->bState  = pGBuffer->ReadByte() >> 6;
}

void CHdmvSub::Render(SubPicDesc& spd, REFERENCE_TIME rt, RECT& bbox)
{
    HDMV_PRESENTATION_SEGMENT* pPresentationSegment = FindPresentationSegment(rt);

    bbox.left   = LONG_MAX;
    bbox.top    = LONG_MAX;
    bbox.right  = 0;
    bbox.bottom = 0;

    if (pPresentationSegment) {
        POSITION pos = pPresentationSegment->objects.GetHeadPosition();

        TRACE_HDMVSUB( (_T("CHdmvSub:Render Presentation segment %d --> %lS - %lS\n"), pPresentationSegment->composition_descriptor.nNumber,
                      ReftimeToCString(pPresentationSegment->rtStart), ReftimeToCString(pPresentationSegment->rtStop)) );

        while (pos) {
            CompositionObject* pObject = pPresentationSegment->objects.GetNext(pos);

            if (pObject->GetRLEDataSize() && pObject->m_width > 0 && pObject->m_height > 0
                && pObject->m_horizontal_position >= 0 && pObject->m_horizontal_position < spd.w
                && pObject->m_vertical_position >= 0 && pObject->m_vertical_position < spd.h)
            {
                CompositionObject::ColorType color_type = m_colorTypeSetting;
                if (color_type==CompositionObject::NONE)
                {
                    color_type = pPresentationSegment->video_descriptor.nVideoWidth >= 720 ? 
                        CompositionObject::YUV_Rec709 : CompositionObject::YUV_Rec601;
                }
                pObject->SetPalette(pPresentationSegment->CLUT.size, pPresentationSegment->CLUT.palette, color_type, 
                    m_yuvRangeSetting==CompositionObject::RANGE_NONE ? CompositionObject::RANGE_TV : m_yuvRangeSetting);

                bbox.left   = min(pObject->m_horizontal_position, bbox.left);
                bbox.top    = min(pObject->m_vertical_position, bbox.top);
                bbox.right  = max(pObject->m_horizontal_position + pObject->m_width, bbox.right);
                bbox.bottom = max(pObject->m_vertical_position + pObject->m_height, bbox.bottom);

                ASSERT(spd.h>=0);
                bbox.left = bbox.left > 0 ? bbox.left : 0;
                bbox.top = bbox.top > 0 ? bbox.top : 0;
                bbox.right = bbox.right < spd.w ? bbox.right : spd.w;
                bbox.bottom = bbox.bottom < spd.h ? bbox.bottom : spd.h;

                pObject->InitColor(spd);
                TRACE_HDMVSUB( (_T(" --> Object %d (Pos=%dx%d, Res=%dx%d, SPDRes=%dx%d)\n"),
                              pObject->m_object_id_ref, pObject->m_horizontal_position, pObject->m_vertical_position, pObject->m_width, pObject->m_height, spd.w, spd.h) );
                pObject->RenderHdmv(spd);
            } else {
                TRACE_HDMVSUB( (_T(" --> Invalid object %d\n"), pObject->m_object_id_ref) );
            }
        }
    }
}

HRESULT CHdmvSub::GetTextureSize(POSITION pos, SIZE& MaxTextureSize, SIZE& VideoSize, POINT& VideoTopLeft)
{
    HDMV_PRESENTATION_SEGMENT* pPresentationSegment = m_pPresentationSegments.GetAt(pos);
    if (pPresentationSegment) {
        MaxTextureSize.cx = VideoSize.cx = pPresentationSegment->video_descriptor.nVideoWidth;
        MaxTextureSize.cy = VideoSize.cy = pPresentationSegment->video_descriptor.nVideoHeight;

        // The subs will be directly rendered into the proper position!
        VideoTopLeft.x = 0; //pObject->m_horizontal_position;
        VideoTopLeft.y = 0; //pObject->m_vertical_position;

        return S_OK;
    }

    ASSERT(FALSE);
    return E_INVALIDARG;
}

void CHdmvSub::Reset()
{
    m_headerSize = 0;
    m_nCurSegment = NO_SEGMENT;
    m_nSegBufferPos = m_nSegSize = 0;
    delete m_pCurrentPresentationSegment;
    m_pCurrentPresentationSegment = NULL;
    ClearEpoch();
    HDMV_PRESENTATION_SEGMENT* pPresentationSegment;
    while (m_pPresentationSegments.GetCount() > 0) {
        pPresentationSegment = m_pPresentationSegments.RemoveHead();
        delete pPresentationSegment;
    }
}

HRESULT CHdmvSub::SetYuvType( ColorType colorType, YuvRangeType yuvRangeType )
{
    m_colorTypeSetting = colorType;
    m_yuvRangeSetting = yuvRangeType;
    return S_OK;
}

CHdmvSub::HDMV_PRESENTATION_SEGMENT* CHdmvSub::FindPresentationSegment(REFERENCE_TIME rt)
{
    POSITION pos = m_pPresentationSegments.GetHeadPosition();

    while (pos) {
        HDMV_PRESENTATION_SEGMENT* pPresentationSegment = m_pPresentationSegments.GetNext(pos);

        if (pPresentationSegment->rtStart <= rt && pPresentationSegment->rtStop > rt) {
            return pPresentationSegment;
        }
    }

    return NULL;
}

CompositionObject* CHdmvSub::FindObject(WORD id)
{
    for (size_t i = 0; i < m_objectCount; ++i) {
        if (WORD(m_compositionObjects[i].m_object_id_ref) == id) {
            return &m_compositionObjects[i];
        }
    }
    return nullptr;
}

CompositionObject* CHdmvSub::AllocateObject()
{
    if (m_objectCount < _countof(m_compositionObjects)) {
        return &m_compositionObjects[m_objectCount++];
    }

    // Recover from streams that exceed the per-epoch object limit without
    // evicting a reference needed to assemble the current display set.
    if (!m_pCurrentPresentationSegment) return nullptr;
    auto& refs = m_pCurrentPresentationSegment->objects;
    CompositionObject* reusable = nullptr;
    for (auto& candidate : m_compositionObjects) {
        POSITION pos = refs.GetHeadPosition();
        while (pos && refs.GetAt(pos)->m_object_id_ref != candidate.m_object_id_ref) {
            refs.GetNext(pos);
        }
        if (pos) continue;
        if (!candidate.GetRLEDataSize()) return &candidate;
        if (!reusable && candidate.IsRLEComplete()) reusable = &candidate;
    }
    return reusable;
}

void CHdmvSub::ClearEpoch()
{
    for (size_t i = 0; i < m_objectCount; ++i) {
        m_compositionObjects[i].ClearRLEData();
    }
    m_objectCount = 0;
    for (auto& palette : m_CLUTs) {
        palette.size = 0;
    }
}
