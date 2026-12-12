#include "PreviewWidget.h"

#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QScrollArea>
#include <QScrollBar>
#include <QTransform>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace ptouch {

namespace {
constexpr double Pad = 24;            // bench around the strip, px
constexpr double RulerHeight = 22;    // above the tape
constexpr double NoteHeight = 20;     // below it: "leader 23 mm"
constexpr double MaxFit = 14.0 * 72.0 / 25.4;   // px per mm: as far as Fit enlarges
constexpr double MinTapePx = 28;      // a strip too long to fit keeps this height and scrolls
constexpr double MinScale = 0.6, MaxScale = 60.0;
constexpr double MmPerPt = 25.4 / 72.0;

QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor(int(a.red() + (b.red() - a.red()) * t),
                  int(a.green() + (b.green() - a.green()) * t),
                  int(a.blue() + (b.blue() - a.blue()) * t));
}
} // namespace

QColor tapeColourFor(int code)
{
    switch (code) {
    case 0x01: case 0x20: case 0x70: case 0x90: return QColor(0xfc, 0xfc, 0xfa);   // white
    case 0x03: case 0x09: case 0x21:            return QColor(0xe6, 0xee, 0xf2);   // clear
    case 0x04: case 0x31:                       return QColor(0xd9, 0x36, 0x2b);   // red
    case 0x05: case 0x30:                       return QColor(0x2f, 0x62, 0xc4);   // blue
    case 0x06: case 0x91:                       return QColor(0xf7, 0xd1, 0x17);   // yellow
    case 0x07:                                  return QColor(0x2f, 0x9e, 0x56);   // green
    case 0x08:                                  return QColor(0x1d, 0x1d, 0x1f);   // black
    case 0x22: case 0x24:                       return QColor(0xc9, 0xcc, 0xd1);   // silver
    case 0x23:                                  return QColor(0xd4, 0xb2, 0x5a);   // gold
    case 0x40:                                  return QColor(0xff, 0x8a, 0x1f);   // fluorescent orange
    case 0x41: case 0x60:                       return QColor(0xf2, 0xf0, 0x3a);   // fluorescent yellow
    case 0x50: case 0x61:                       return QColor(0xe8, 0x7f, 0xa6);   // pink
    case 0x51:                                  return QColor(0xc4, 0xc6, 0xc8);   // light grey
    case 0x52:                                  return QColor(0xa6, 0xd6, 0x4f);   // lime
    case 0x62:                                  return QColor(0x5f, 0x9f, 0xe0);   // blue, fabric
    default:                                    return QColor();
    }
}

QColor inkColourFor(int code)
{
    switch (code) {
    case 0x01: return QColor(0xfa, 0xfa, 0xfa);   // white
    case 0x04: return QColor(0xc6, 0x28, 0x1f);   // red
    case 0x05: case 0x62: return QColor(0x1f, 0x4f, 0xb0);   // blue
    case 0x08: return QColor(0x10, 0x10, 0x10);   // black
    case 0x0a: return QColor(0xb8, 0x93, 0x2c);   // gold
    default:   return QColor();
    }
}

PreviewWidget::PreviewWidget(QWidget *parent) : QWidget(parent)
{
    setMinimumHeight(170);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_canvas = new QWidget;
    m_canvas->installEventFilter(this);
    m_canvas->setCursor(Qt::ArrowCursor);
    m_scroll = new QScrollArea;
    m_scroll->setWidget(m_canvas);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setAlignment(Qt::AlignCenter);
    m_scroll->viewport()->installEventFilter(this);
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->addWidget(m_scroll);
}

void PreviewWidget::setJob(const Batch &batch, int current)
{
    const bool moved = current != m_current;
    m_batch = batch;
    m_strip = stripGeometry(batch);
    m_current = current;
    m_images.clear();
    relayout();
    if (moved && batch.size() > 1) {
        // Bring the label being worked on into view.
        for (int i = 0; i < m_strip.parts.size(); ++i)
            if (m_strip.parts.at(i).label == current) {
                const QRectF r = labelRect(i);
                m_scroll->ensureVisible(int(r.center().x()), int(r.center().y()),
                                        int(r.width() / 2 + Pad), 0);
                break;
            }
    }
    m_canvas->update();
}

void PreviewWidget::setColours(const QColor &tape, const QColor &ink)
{
    if (tape == m_tape && ink == m_ink)
        return;
    m_tape = tape;
    m_ink = ink;
    m_canvas->update();
}

void PreviewWidget::setLoadedWidth(double mm)
{
    if (qFuzzyCompare(mm + 1, m_loadedMm + 1))
        return;
    m_loadedMm = mm;
    m_canvas->update();
}

QSizeF PreviewWidget::viewport() const
{
    // The scroll area's own size, not its viewport's: that one shrinks when a
    // scroll bar appears, and a scale that depends on it would flip-flop.
    return QSizeF(std::max(60, m_scroll->width() - 2), std::max(60, m_scroll->height() - 2));
}

double PreviewWidget::fitScale() const
{
    if (m_strip.parts.isEmpty() || m_batch.specs.isEmpty())
        return 4.0;
    const QSizeF view = viewport();
    const double tapeMm = m_batch.specs.first().tapePt() * MmPerPt;
    const double byWidth = (view.width() - 2 * Pad) / std::max(1.0, m_strip.totalMm);
    const double byHeight = (view.height() - 2 * Pad - RulerHeight - NoteHeight
                             - m_scroll->horizontalScrollBar()->sizeHint().height())
                            / std::max(0.5, tapeMm);
    const double whole = std::min({byWidth, byHeight, MaxFit});
    // A long run squeezed into the window is a line of specks: keep the tape
    // tall enough to read and let the strip run on to be scrolled.
    const double readable = std::min({MinTapePx / std::max(0.5, tapeMm), byHeight, MaxFit});
    return std::max(whole, readable);
}

double PreviewWidget::pixelsPerMm() const
{
    switch (m_zoom) {
    case Zoom::Actual: return logicalDpiX() / 25.4;
    case Zoom::Custom: return m_custom;
    case Zoom::Fit:    break;
    }
    return fitScale();
}

void PreviewWidget::zoomFit()    { m_zoom = Zoom::Fit; relayout(); m_canvas->update(); }
void PreviewWidget::zoomActual() { m_zoom = Zoom::Actual; m_images.clear(); relayout(); m_canvas->update(); }

void PreviewWidget::zoomIn()
{
    m_custom = std::min(MaxScale, pixelsPerMm() * 1.25);
    m_zoom = Zoom::Custom;
    m_images.clear();
    relayout();
    m_canvas->update();
}

void PreviewWidget::zoomOut()
{
    m_custom = std::max(MinScale, pixelsPerMm() / 1.25);
    m_zoom = Zoom::Custom;
    m_images.clear();
    relayout();
    m_canvas->update();
}

void PreviewWidget::relayout()
{
    const QSizeF view = viewport();
    const double s = pixelsPerMm();
    const double tapeMm = m_batch.specs.isEmpty() ? 12.0 : m_batch.specs.first().tapePt() * MmPerPt;
    const double w = m_strip.totalMm * s + 2 * Pad;
    const double h = tapeMm * s + 2 * Pad + RulerHeight + NoteHeight;
    const bool wide = w > view.width() + 0.5;
    const bool tall = h > view.height() + 0.5;
    const int bar = m_scroll->horizontalScrollBar()->sizeHint().height();
    // Said outright: left to itself the area shows a bar for a strip that fits.
    m_scroll->setHorizontalScrollBarPolicy(wide ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
    m_scroll->setVerticalScrollBarPolicy(tall ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
    m_canvas->resize(int(std::ceil(wide ? w : view.width())),
                     int(std::ceil(tall ? h : view.height() - (wide ? bar : 0))));
}

void PreviewWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_zoom == Zoom::Fit)
        m_images.clear();
    relayout();
}

double PreviewWidget::originX() const
{
    const double w = m_strip.totalMm * pixelsPerMm();
    return std::max(Pad, (m_canvas->width() - w) / 2);
}

double PreviewWidget::tapeTop() const
{
    const double tapeMm = m_batch.specs.isEmpty() ? 12.0 : m_batch.specs.first().tapePt() * MmPerPt;
    const double h = tapeMm * pixelsPerMm();
    return std::max(Pad + RulerHeight, (m_canvas->height() - h + RulerHeight - NoteHeight) / 2);
}

QRectF PreviewWidget::labelRect(int part) const
{
    if (part < 0 || part >= m_strip.parts.size() || m_batch.specs.isEmpty())
        return QRectF();
    const double s = pixelsPerMm();
    const StripPart &p = m_strip.parts.at(part);
    return QRectF(originX() + p.startMm * s, tapeTop(), p.lengthMm * s,
                  m_batch.specs.first().tapePt() * MmPerPt * s);
}

int PreviewWidget::labelAt(const QPointF &pos) const
{
    for (int i = 0; i < m_strip.parts.size(); ++i)
        if (m_strip.parts.at(i).kind == StripPart::Kind::Label && labelRect(i).contains(pos))
            return m_strip.parts.at(i).label;
    return -1;
}

// The label as the head will burn it: an image whose darkness becomes the
// alpha of the ink, so that it can be laid on tape of any colour.
const QImage &PreviewWidget::labelImage(int index, double pxPerMm)
{
    if (!qFuzzyCompare(pxPerMm, m_imageScale)) {
        m_images.clear();
        m_imageScale = pxPerMm;
    }
    auto it = m_images.find(index);
    if (it != m_images.end())
        return it.value();
    const Spec &spec = m_batch.specs.at(index);
    const Layout &layout = m_batch.layouts.at(index);
    const int dpi = std::clamp(int(std::lround(pxPerMm * 25.4 * devicePixelRatioF())), 30, 720);
    QImage grey = renderToImage(spec, layout, dpi).convertToFormat(QImage::Format_Grayscale8);
    if (spec.mirror)
        grey = grey.transformed(QTransform().scale(-1, 1));
    QImage ink(grey.size(), QImage::Format_ARGB32_Premultiplied);
    const QColor colour = m_ink.isValid() ? m_ink : QColor(0x10, 0x10, 0x10);
    for (int y = 0; y < grey.height(); ++y) {
        const uchar *in = grey.constScanLine(y);
        QRgb *out = reinterpret_cast<QRgb *>(ink.scanLine(y));
        for (int x = 0; x < grey.width(); ++x) {
            const int a = 255 - in[x];
            out[x] = qPremultiply(qRgba(colour.red(), colour.green(), colour.blue(), a));
        }
    }
    return *m_images.insert(index, ink);
}

bool PreviewWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_canvas && event->type() == QEvent::Paint) {
        QPainter p(m_canvas);
        paintCanvas(p, static_cast<QPaintEvent *>(event)->rect());
        return true;
    }
    if (watched == m_canvas && event->type() == QEvent::MouseButtonRelease) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const int label = labelAt(mouse->position());
        if (mouse->button() == Qt::LeftButton && label >= 0 && m_batch.size() > 1)
            emit labelClicked(label);
        return true;
    }
    if (event->type() == QEvent::Wheel) {
        auto *wheel = static_cast<QWheelEvent *>(event);
        if (wheel->modifiers() & Qt::ControlModifier) {
            if (wheel->angleDelta().y() > 0)
                zoomIn();
            else if (wheel->angleDelta().y() < 0)
                zoomOut();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PreviewWidget::paintCanvas(QPainter &p, const QRect &clip)
{
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);

    // The bench: the window's own colour a shade deeper, so it follows the
    // desktop theme and still sets the tape apart from the controls.
    const QPalette pal = palette();
    const QColor window = pal.window().color();
    const bool dark = window.lightness() < 128;
    const QColor bench = dark ? window.darker(135) : window.darker(109);
    p.fillRect(clip, bench);
    if (m_strip.parts.isEmpty() || m_batch.specs.isEmpty())
        return;

    const Spec &first = m_batch.specs.first();
    const double s = pixelsPerMm();
    const double x0 = originX();
    const double top = tapeTop();
    const double tapeH = first.tapePt() * MmPerPt * s;
    const double totalW = m_strip.totalMm * s;
    const QColor tape = m_tape.isValid() ? m_tape : QColor(0xfc, 0xfc, 0xfa);
    const bool tapeDark = tape.lightness() < 110;
    const QColor line = dark ? QColor(0xd0, 0xd4, 0xd8) : QColor(0x50, 0x56, 0x5c);
    const QColor faint = mix(bench, line, 0.55);
    QFont small = font();
    small.setPointSizeF(std::max(7.5, small.pointSizeF() - 1.5));
    p.setFont(small);

    // --- ruler: millimetres from where the tape starts leaving the printer
    {
        const double y = top - 8;
        p.setPen(QPen(faint, 1));
        p.drawLine(QPointF(x0, y), QPointF(x0 + totalW, y));
        const int step = s >= 5 ? 1 : s >= 1.6 ? 5 : 10;
        const int numbered = s >= 3.2 ? 10 : s >= 1.2 ? 20 : 50;
        for (int mm = 0; mm <= int(std::floor(m_strip.totalMm + 1e-6)); mm += step) {
            const double x = x0 + mm * s;
            if (x < clip.left() - 40 || x > clip.right() + 40)
                continue;
            const double len = mm % 10 == 0 ? 7 : mm % 5 == 0 ? 5 : 3;
            p.setPen(QPen(mm % 10 == 0 ? line : faint, 1));
            p.drawLine(QPointF(x, y), QPointF(x, y - len));
            if (mm % numbered == 0) {
                p.setPen(line);
                p.drawText(QRectF(x - 20, y - RulerHeight + 1, 40, 12), Qt::AlignHCenter | Qt::AlignBottom,
                           QString::number(mm));
            }
        }
        p.setPen(faint);
        p.drawText(QRectF(x0 + totalW + 6, y - 12, 30, 12), Qt::AlignLeft | Qt::AlignVCenter, tr("mm"));
    }

    // --- the tape, part by part
    const double offCentre = first.printableTopPt() - (first.pagePt() - first.printablePt()) / 2;
    const double pageTop = top + ((first.tapePt() - first.pagePt()) / 2 - offCentre) * MmPerPt * s;
    const double edge = (first.tapePt() - first.printablePt()) / 2 * MmPerPt * s;

    // A soft shadow lifts it off the bench.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, dark ? 90 : 38));
    p.drawRoundedRect(QRectF(x0 + 2, top + 3, totalW, tapeH), 2, 2);

    for (int i = 0; i < m_strip.parts.size(); ++i) {
        const StripPart &part = m_strip.parts.at(i);
        const QRectF r(x0 + part.startMm * s, top, part.lengthMm * s, tapeH);
        if (r.right() < clip.left() - 4 || r.left() > clip.right() + 4)
            continue;
        p.setPen(Qt::NoPen);
        p.setBrush(tape);
        p.drawRect(r);
        if (part.kind == StripPart::Kind::Label) {
            // Where the head cannot reach: hatched, quietly.
            if (edge > 1.5) {
                QBrush hatch(mix(tape, tapeDark ? Qt::white : Qt::black, 0.16), Qt::BDiagPattern);
                p.setBrush(hatch);
                p.drawRect(QRectF(r.left(), top, r.width(), edge));
                p.drawRect(QRectF(r.left(), top + tapeH - edge, r.width(), edge));
            }
            const QImage &image = labelImage(part.label, s);
            p.drawImage(QRectF(r.left(), pageTop, r.width(), first.pagePt() * MmPerPt * s), image);
        } else {
            // Blank tape that comes with the job: hatched, so it reads as
            // "nothing printed here", and named below.
            QBrush hatch(mix(tape, tapeDark ? Qt::white : Qt::black, 0.22), Qt::FDiagPattern);
            p.setBrush(hatch);
            p.drawRect(r);
            QString note;
            if (part.kind == StripPart::Kind::Tail)
                note = tr("blank %1 mm").arg(part.lengthMm, 0, 'f', 0);
            else if (!m_strip.leaderKnown)
                note = tr("leader, 13–24 mm");
            else if (m_strip.leaderWaste)
                note = tr("leader %1 mm, cut off").arg(part.lengthMm, 0, 'f', 0);
            else
                note = tr("leader %1 mm").arg(part.lengthMm, 0, 'f', 0);
            p.setPen(line);
            p.drawText(QRectF(r.left() - 30, top + tapeH + 4, r.width() + 60, NoteHeight - 4),
                       Qt::AlignHCenter | Qt::AlignTop, note);
        }
    }
    // The outline of the whole strip.
    p.setPen(QPen(mix(tape, Qt::black, 0.35), 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(x0, top, totalW, tapeH));

    // --- the label being worked on, where there are several
    if (m_batch.size() > 1) {
        for (int i = 0; i < m_strip.parts.size(); ++i) {
            if (m_strip.parts.at(i).label != m_current)
                continue;
            p.setPen(QPen(pal.color(QPalette::Highlight), 2));
            p.drawRect(labelRect(i).adjusted(1, 1, -1, -1));
            break;
        }
    }

    // --- cuts: a full cut reaches past the tape and carries scissors, a half
    // cut is a dotted line across it
    const QColor cutColour = dark ? QColor(0xff, 0x9b, 0x8f) : QColor(0xb3, 0x26, 0x1e);
    for (const StripCut &cut : m_strip.cuts) {
        const double x = x0 + cut.atMm * s;
        if (x < clip.left() - 30 || x > clip.right() + 30)
            continue;
        if (cut.half) {
            p.setPen(QPen(mix(tape, tapeDark ? Qt::white : Qt::black, 0.6), 1.4, Qt::DotLine));
            p.drawLine(QPointF(x, top + 1), QPointF(x, top + tapeH - 1));
        } else {
            p.setPen(QPen(cutColour, 1.4, Qt::DashLine));
            p.drawLine(QPointF(x, top - 7), QPointF(x, top + tapeH + 7));
            p.setPen(cutColour);
            QFont scissors = small;
            scissors.setPointSizeF(small.pointSizeF() + 3);
            p.setFont(scissors);
            p.drawText(QRectF(x - 14, top + tapeH + 4, 28, NoteHeight),
                       Qt::AlignHCenter | Qt::AlignTop, QStringLiteral("✂"));
            p.setFont(small);
        }
    }
    if (!m_strip.cutAtEnd) {
        p.setPen(line);
        p.drawText(QRectF(x0 + totalW - 160, top + tapeH + 4, 160, NoteHeight - 4),
                   Qt::AlignRight | Qt::AlignTop, tr("not cut — stays in the printer"));
    }

    // --- another width in the printer: its outline over the tape
    if (m_loadedMm > 0 && !qFuzzyCompare(m_loadedMm, first.tapeMm)) {
        const Tape *loaded = tapeFor(m_loadedMm);
        const double loadedH = (loaded ? loaded->pageWidthPt * MmPerPt : m_loadedMm) * s;
        const QColor caution = dark ? QColor(0xf2, 0xb8, 0x5c) : QColor(0x8f, 0x5a, 0x06);
        p.setPen(QPen(caution, 1.6, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        const double outlineTop = top + (tapeH - loadedH) / 2;
        p.drawRect(QRectF(x0 - 4, outlineTop, totalW + 8, loadedH));
        p.setPen(caution);
        // Clear of the ruler, whichever of the two is the wider.
        p.drawText(QRectF(x0, std::min(outlineTop, top - RulerHeight) - 18, totalW + 200, 14),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   tr("the printer holds %1 mm").arg(m_loadedMm, 0, 'g', 3));
    }
}

} // namespace ptouch
