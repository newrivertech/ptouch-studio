#include "PreviewWidget.h"

#include <QPainter>
#include <QPalette>

#include <algorithm>

namespace ptouch {

namespace {
constexpr double MaxScale = 14.0;   // screen pixels per point of tape
}

PreviewWidget::PreviewWidget(QWidget *parent) : QWidget(parent)
{
    setMinimumHeight(170);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void PreviewWidget::setLabel(const Spec &spec, const Layout &layout)
{
    m_spec = spec;
    m_layout = layout;
    m_valid = true;
    update();
}

void PreviewWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    // A bench for the tape to lie on: the window's own colour a shade deeper,
    // so it follows the desktop theme and still sets the label apart from the
    // controls beside it.
    const QColor window = palette().window().color();
    const bool dark = window.lightness() < 128;
    p.fillRect(rect(), palette().window());
    p.setPen(QPen(palette().color(QPalette::Mid)));
    p.setBrush(dark ? window.darker(135) : window.darker(109));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    if (!m_valid)
        return;

    const double pad = 20;
    const double availableWidth = width() - 2 * pad;
    const double availableHeight = height() - 2 * pad;
    // Narrow tape is a few points wide: let it grow further than wide tape
    // before the picture stops following the window.
    const double scale = std::min({availableWidth / std::max(m_layout.lengthPt, 1.0),
                                   availableHeight / std::max(m_spec.tapePt(), 1.0),
                                   MaxScale});
    const double w = m_layout.lengthPt * scale;
    const double h = m_spec.tapePt() * scale;
    const double ox = (width() - w) / 2;
    const double oy = (height() - h) / 2;

    p.save();
    p.translate(ox, oy);

    // A soft shadow lifts the tape off the background
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, dark ? 90 : 40));
    p.drawRoundedRect(QRectF(2, 3, w, h), 2, 2);

    p.setBrush(QColor(252, 252, 250));
    p.drawRect(QRectF(0, 0, w, h));

    // Zones the print head cannot reach
    const double edge = (m_spec.tapePt() - m_spec.printablePt()) / 2 * scale;
    // The page is laid out for the print head; on a tube the printable strip
    // sits off the page's middle so that it lands in the middle of the tube.
    // The picture shows the tube, so that offset is taken back out here.
    const double offCentre = m_spec.printableTopPt() - (m_spec.pagePt() - m_spec.printablePt()) / 2;
    const double pageTop = ((m_spec.tapePt() - m_spec.pagePt()) / 2 - offCentre) * scale;
    p.setBrush(QColor(224, 231, 238));
    p.drawRect(QRectF(0, 0, w, edge));
    p.drawRect(QRectF(0, h - edge, w, edge));

    p.setPen(QPen(QColor(150, 158, 165)));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(0, 0, w, h));

    p.save();
    p.translate(0, pageTop);      // the page sits centred on the tape
    p.scale(scale, scale);
    if (m_spec.mirror) {
        p.translate(m_layout.lengthPt, 0);
        p.scale(-1, 1);
    }
    // 300 dpi is plenty for the preview and matches what the printer resolves.
    ptouch::paintLabel(p, m_spec, m_layout, 300);
    p.restore();
    p.restore();
}

} // namespace ptouch
