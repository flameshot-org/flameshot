#ifndef ABSTRACTDRAWINGTOOL_H
#define ABSTRACTDRAWINGTOOL_H
#include "capturetool.h"

class AbstractDrawingTool : public CaptureTool
{
    Q_OBJECT
public:
    AbstractDrawingTool(QObject* parent);
    QColor color() const;

public slots:
    // On mouse release.
    virtual void drawEnd(const QPoint& p) = 0;
    // Mouse pressed and moving, called once a pixel.
    virtual void  drawMove(const QPoint& p) = 0;
    // Called when drawMove is needed with an adjustment;
    // should be overridden in case an adjustment is applicable.
    virtual void drawMoveWithAdjustment(const QPoint& p) { drawMove(p); }
    // Called when the tool is activated.
    virtual void drawStart(const CaptureContext& context) = 0;
    // Called when the color is changed in the editor.
    virtual void onColorChanged(const QColor& c) = 0;
    // Called when the size the tool size is changed by the user.
    virtual void onSizeChanged(int size) = 0;
protected :
    QColor m_color;
    int m_thickness;
    int m_padding;
};

#endif // ABSTRACTDRAWINGTOOL_H
