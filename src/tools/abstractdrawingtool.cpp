#include "abstractdrawingtool.h"

AbstractDrawingTool::AbstractDrawingTool(QObject* parent)
  : CaptureTool(parent)
  , m_color(QColor())
  , m_thickness(1)
  , m_padding(0)
{}

QColor AbstractDrawingTool::color() const
{
    return m_color;
}
