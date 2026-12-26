/*
 * Copyright (C) 2006-2026 see Authors.txt
 *
 * XSUB packet support is derived from MPC-BE's GPLv3 CXSUBSubtitle.
 */

#pragma once

#include "../subpic/SubPicProviderImpl.h"

#include <vector>

class __declspec(uuid("86551353-62BE-4513-B14D-B5882A73823E"))
    CXSUBSubtitle : public CSubPicProviderImpl, public ISubStream
{
public:
    CXSUBSubtitle(CCritSec* pLock, const CString& name, LCID lcid, SIZE size);
    virtual ~CXSUBSubtitle();

    DECLARE_IUNKNOWN
    STDMETHODIMP NonDelegatingQueryInterface(REFIID riid, void** ppv);

    STDMETHODIMP_(POSITION) GetStartPosition(REFERENCE_TIME rt, double fps);
    STDMETHODIMP_(POSITION) GetNext(POSITION pos);
    STDMETHODIMP_(REFERENCE_TIME) GetStart(POSITION pos, double fps);
    STDMETHODIMP_(REFERENCE_TIME) GetStop(POSITION pos, double fps);
    STDMETHODIMP_(bool) IsAnimated(POSITION pos);
    STDMETHODIMP Render(SubPicDesc& spd, REFERENCE_TIME rt, double fps, RECT& bbox);
    STDMETHODIMP GetTextureSize(POSITION pos, SIZE& maxTextureSize, SIZE& virtualSize, POINT& virtualTopLeft);
    STDMETHODIMP_(bool) IsColorTypeSupported(int type);

    STDMETHODIMP GetClassID(CLSID* pClassID);
    STDMETHODIMP_(int) GetStreamCount();
    STDMETHODIMP GetStreamInfo(int i, WCHAR** ppName, LCID* pLCID);
    STDMETHODIMP_(int) GetStream();
    STDMETHODIMP SetStream(int iStream);
    STDMETHODIMP Reload();

    HRESULT ParseSample(const BYTE* data, long length);
    HRESULT NewSegment(REFERENCE_TIME start, REFERENCE_TIME stop, double rate);
    void Reset();

private:
    // Keep runs until rendering. A segment can contain thousands of sparse bitmaps.
    struct Run
    {
        WORD x, y, length;
        DWORD color;
    };

    struct Entry
    {
        REFERENCE_TIME start = 0;
        REFERENCE_TIME stop = 0;
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
        std::vector<Run> runs;
    };

    CString m_name;
    LCID m_lcid;
    SIZE m_size;
    CAtlList<Entry*> m_entries;
    CCritSec m_csCritSec;
};
