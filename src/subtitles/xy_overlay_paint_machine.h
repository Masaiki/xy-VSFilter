#ifndef __XY_OVERLAY_PAINT_MACHINE_47C522B7_4317_441C_A536_5F667DCB0141_H__
#define __XY_OVERLAY_PAINT_MACHINE_47C522B7_4317_441C_A536_5F667DCB0141_H__

#include "RTS.h"
#include <memory>

class OverlayPaintMachine;
typedef std::shared_ptr<OverlayPaintMachine> SharedPtrOverlayPaintMachine;

class OverlayKey;
typedef std::shared_ptr<OverlayKey> SharedPtrOverlayKey;

// One coverage plane per distinct word and placement. Normal outlines can
// share the body's machine because both planes are stored in one overlay.
class OverlayPaintMachine
{
public:
    OverlayPaintMachine(const SharedPtrCWord& word, CPoint pos, CPoint relativeOrigin,
        const SubpixelPositionControler& control);
    static void CreatePaintMachines(const SharedPtrCWord& word, CPoint shadowPos, CPoint outlinePos,
        CPoint bodyPos, CPoint origin, const SubpixelPositionControler& control,
        SharedPtrOverlayPaintMachine* shadow,
        SharedPtrOverlayPaintMachine* outline, SharedPtrOverlayPaintMachine& body);
    static SharedPtrOverlay PaintBody(const SharedPtrCWord& word, CPoint pos, CPoint origin,
        const SubpixelPositionControler& control = {});

    void PrepareFixedPolygon(CSubtitle& sub);
    void RasterizePolygon(CWord::PolygonBatch& batch);
    const SharedPtrOverlay& Paint();
    CRectCoor2 CalcDirtyRect();
    const SharedPtrOverlayKey& GetHashKey() const { return m_key; }

private:
    static SharedPtrOverlay LookupOrPaint(CWord& word, const OverlayKey& key,
        const SubpixelPositionControler& control);
    const SubpixelPositionControler m_control;
    SharedPtrCWord m_word;
    CPoint m_pos;
    SharedPtrOverlayKey m_key;
    SharedPtrOverlay m_overlay;
};

#endif // __XY_OVERLAY_PAINT_MACHINE_47C522B7_4317_441C_A536_5F667DCB0141_H__
