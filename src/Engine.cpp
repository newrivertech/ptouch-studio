#include "Engine.h"

#include <QCoreApplication>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QRawFont>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSizeF>
#include <QTextBoundaryFinder>
#include <QTextLayout>

#include <algorithm>
#include <cmath>

namespace ptouch {

const QList<Tape> &tapes()
{
    // widthMm, page width in pt, printable dots at 180 dpi, at 360 dpi
    static const QList<Tape> list = {
        {3.5, 10, 24, 48},
        {6.0, 17, 32, 64},
        {9.0, 26, 52, 106},
        {12.0, 34, 76, 150},
        {18.0, 51, 120, 234},
        {21.0, 60, 124, 248},
        {24.0, 68, 128, 320},
        {36.0, 102, 192, 454},
        // Heat-shrink tube, HS 2:1. Page widths as the driver's hs-* sizes.
        {5.8, 16, 28, 56, true},
        {8.8, 25, 48, 96, true},
        {11.7, 33, 66, 132, true},
        {17.7, 50, 106, 212, true},
        {23.6, 67, 128, 256, true},
    };
    return list;
}

double loadedWidthMm(int reportedMm, int mediaCode)
{
    if (mediaCode == MediaTube3to1)
        return 0;
    if (mediaCode == MediaTube2to1) {
        switch (reportedMm) {
        case 6:  return 5.8;
        case 9:  return 8.8;
        case 12: return 11.7;
        case 18: return 17.7;
        case 24: return 23.6;
        default: return 0;
        }
    }
    return reportedMm == 4 ? 3.5 : reportedMm;   // the narrowest tape is reported rounded up
}

const QList<PrinterModel> &printerModels()
{
    static const QList<PrinterModel> list = {
        {QStringLiteral("PT-1230PC"), 128, 180},
        {QStringLiteral("PT-1950"), 112, 180},
        {QStringLiteral("PT-2300"), 112, 180},
        {QStringLiteral("PT-2420PC"), 128, 180},
        {QStringLiteral("PT-2430PC"), 128, 180},
        {QStringLiteral("PT-2450PC"), 128, 180},
        {QStringLiteral("PT-2700"), 128, 180},
        {QStringLiteral("PT-2730"), 128, 180},
        {QStringLiteral("PT-3600"), 384, 360},
        {QStringLiteral("PT-9200DX"), 384, 360},
        {QStringLiteral("PT-D410"), 128, 180},
        {QStringLiteral("PT-D450"), 128, 180},
        {QStringLiteral("PT-D460BT"), 128, 180},
        {QStringLiteral("PT-D600"), 128, 180},
        {QStringLiteral("PT-D610BT"), 128, 180},
        {QStringLiteral("PT-E310BT"), 128, 180},
        {QStringLiteral("PT-E500"), 128, 180},
        {QStringLiteral("PT-E550W"), 128, 180},
        {QStringLiteral("PT-E560BT"), 128, 180},
        {QStringLiteral("PT-H500"), 128, 180},
        {QStringLiteral("PT-P700"), 128, 180},
        {QStringLiteral("PT-P710BT"), 128, 180},
        {QStringLiteral("PT-P750W"), 128, 180},
        {QStringLiteral("PT-P900W"), 560, 360},
        {QStringLiteral("PT-P900Wc"), 560, 360},
        {QStringLiteral("PT-P910BT"), 560, 360},
        {QStringLiteral("PT-P950NW"), 560, 360},
    };
    return list;
}

const PrinterModel *modelFor(const QString &deviceName)
{
    const QString needle = QString(deviceName).remove(QLatin1Char(' ')).toUpper();
    const PrinterModel *best = nullptr;
    for (const PrinterModel &m : printerModels()) {
        if (needle.startsWith(m.name.toUpper())
            && (!best || m.name.size() > best->name.size()))
            best = &m;
    }
    return best;
}

int cutterFeedMm(const QString &model)
{
    bool ok = false;
    const int fromEnv = qEnvironmentVariableIntValue("PTOUCH_CUTTER_FEED_MM", &ok);
    if (ok && fromEnv >= 0 && fromEnv <= 27)      // the range the driver offers
        return fromEnv;
    // The PT-P900 series feeds the label past its cutter by itself: framed labels
    // printed on a PT-P950NW with no extra margin came out complete and exactly as
    // long as laid out (60 and 50 mm). Adding 5 mm there only wastes 10 mm a label.
    const PrinterModel *printer = modelFor(model);
    if (printer && printer->headDots == 560)
        return 0;
    return DefaultCutterFeedMm;
}

const Tape *tapeFor(double widthMm)
{
    for (const Tape &t : tapes()) {
        if (qFuzzyCompare(t.widthMm, widthMm))
            return &t;
    }
    return nullptr;
}

int tapeIndex(double widthMm)
{
    const QList<Tape> &list = tapes();
    for (int i = 0; i < list.size(); ++i) {
        if (qFuzzyCompare(list.at(i).widthMm, widthMm))
            return i;
    }
    return -1;
}

QStringList Spec::lines() const
{
    QStringList l = text.split(QLatin1Char('\n'));
    if (l.isEmpty())
        l << QString();
    if (direction != Direction::Stacked)
        return l;

    // One letter per line — whole letters: an emoji or an accented character
    // made of several code points stays together. A blank or a line break in the
    // text becomes an empty line, the gap between two words.
    QStringList letters;
    for (int i = 0; i < l.size(); ++i) {
        if (i > 0)
            letters << QString();
        const QString &line = l.at(i);
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, line);
        int from = 0;
        while (finder.toNextBoundary() > 0) {
            const QString letter = line.mid(from, finder.position() - from);
            from = finder.position();
            letters << (letter.trimmed().isEmpty() ? QString() : letter);
        }
    }
    if (letters.isEmpty())
        letters << QString();
    return letters;
}

double Spec::tapePt() const
{
    const Tape *t = tapeFor(tapeMm);
    return t ? t->pageWidthPt : 34;
}

double Spec::printablePt() const
{
    const Tape *tape = tapeFor(tapeMm);
    if (!tape)
        return 76 / double(DefaultDpi) * 72.0;

    const PrinterModel *printer = modelFor(model);
    const int dpi = printer ? printer->dpi : DefaultDpi;
    const int headDots = printer ? printer->headDots : DefaultHeadDots;

    // Whichever is narrower: what fits on the tape, or what the head can reach.
    const int dots = std::min(dpi >= 360 ? tape->dots360 : tape->dots180, headDots);
    return dots / double(dpi) * 72.0;
}

double Spec::printableTopPt() const
{
    const double centered = (pagePt() - printablePt()) / 2;
    // Brother's table for the 560-pin head puts every print area 8 pins off
    // the head's center; the driver centers the page on the head. Seen on a
    // PT-P950NW with a framed label: on a 5.8 mm tube the frame came out above
    // the middle, and on 12 mm tape the margin below it was about 1.2 mm
    // against next to nothing above - the 16 pins the table has between its
    // two margins. So the strip starts 8 dots further down, on tape and tube.
    // Not past the page, though: on 3.5 mm tape the page is 50 dots wide for
    // 48 printable ones, and all of the text matters more than its place.
    const PrinterModel *printer = modelFor(model);
    if (!tapeFor(tapeMm) || !printer || printer->headDots != 560)
        return centered;
    return centered + std::min(8 / double(printer->dpi) * 72.0, centered);
}

double tubeTailPt(const QList<Spec> &specs)
{
    if (specs.size() != 1)
        return 0;
    const Spec &spec = specs.first();
    const Tape *tape = tapeFor(spec.tapeMm);
    if (!tape || !tape->tube || !spec.tubeTail || !spec.autocut || spec.copies > 1)
        return 0;
    return TubeLeaderMm * PtPerMm;
}

double Spec::headPt() const
{
    const PrinterModel *printer = modelFor(model);
    const int dots = printer ? printer->headDots : DefaultHeadDots;
    const int dpi = printer ? printer->dpi : DefaultDpi;
    return dots / double(dpi) * 72.0;
}

double Spec::pagePt() const
{
    return std::min(tapePt(), headPt());
}

QFont buildFont(const Spec &spec, double sizePt)
{
    QFont f;
    // Fall back to symbol and emoji families for anything the chosen font lacks.
    // Outline fonts come first: their glyphs survive the trip through the PDF.
    f.setFamilies({spec.family,
                   QStringLiteral("Noto Sans Symbols2"),
                   QStringLiteral("Symbola"),
                   QStringLiteral("Noto Emoji"),
                   QStringLiteral("Noto Color Emoji")});
    f.setPixelSize(std::max(1, int(qRound(sizePt * UnitsPerPt))));
    // Not for the look of it: without hinting Qt keeps a colour glyph's advance
    // in 16 bits of 26.6 fixed point, which wraps at 512 px — a 42 pt emoji here —
    // and puts the emoji on top of its neighbours. Hinted advances are whole
    // pixels in the same 16 bits, good for any size a tape can take.
    f.setHintingPreference(QFont::PreferFullHinting);
    f.setBold(spec.bold);
    f.setItalic(spec.italic);
    return f;
}

bool needsRasterGlyphs(const Spec &spec)
{
    // Neither the code point nor the list of installed fonts answers this: ⚡
    // (U+26A1) sits well below the pictograph blocks and ★ (U+2605) is a plain
    // outline, and Qt gives a character with emoji presentation to the colour
    // font even when an outline family listed before it has the glyph. So shape
    // the text the way render() will and look at the fonts Qt really picked.
    const QFont font = buildFont(spec, 12.0);
    for (const QString &line : spec.lines()) {
        bool plain = true;
        for (const QChar c : line)
            plain = plain && c.unicode() < 0x80;
        if (plain)
            continue;
        QTextLayout shaped(line, font);
        shaped.beginLayout();
        shaped.createLine();
        shaped.endLayout();
        for (const QGlyphRun &run : shaped.glyphRuns()) {
            const QRawFont raw = run.rawFont();
            for (const char *table : {"COLR", "CBDT", "sbix", "SVG "})
                if (!raw.fontTable(table).isEmpty())
                    return true;
        }
    }
    return false;
}

namespace {

struct Measurement {
    double lineHeight = 0;
    double inkHeight = 0;
    double inkTop = 0;      // relative to the first baseline
    double textWidth = 0;
    QList<double> widths;
};

Measurement measure(const Spec &spec, double sizePt)
{
    const QStringList lines = spec.lines();
    const QFontMetricsF fm(buildFont(spec, sizePt));
    const double u = UnitsPerPt;

    Measurement m;
    m.lineHeight = fm.height() / u * spec.lineSpacing;

    double top = 0, bottom = 0;
    bool first = true;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        const double advance = fm.horizontalAdvance(line) / u;
        m.widths << advance;
        m.textWidth = std::max(m.textWidth, advance);

        double lineTop, lineBottom;
        const QRectF tight = line.trimmed().isEmpty() ? QRectF() : fm.tightBoundingRect(line);
        if (tight.height() <= 0) {           // empty line: fall back to font metrics
            lineTop = -fm.ascent() / u * 0.72;
            lineBottom = 0.0;
        } else {
            lineTop = tight.top() / u;
            lineBottom = tight.bottom() / u;
        }
        lineTop += i * m.lineHeight;
        lineBottom += i * m.lineHeight;

        top = first ? lineTop : std::min(top, lineTop);
        bottom = first ? lineBottom : std::max(bottom, lineBottom);
        first = false;
    }
    m.inkTop = top;
    m.inkHeight = bottom - top;
    return m;
}

} // namespace

// Blank at each end of the label: what was asked for, and inside a frame at
// least enough to stay clear of the frame's end lines.
static double sideMarginPt(const Spec &spec)
{
    const double margin = spec.marginMm * PtPerMm;
    return spec.frame ? std::max(margin, FrameEndSpacePt) : margin;
}

static Layout plainLayout(const Spec &spec)
{
    const double margin = sideMarginPt(spec);
    const double safeHeight = spec.printablePt();
    // What the text may fill: inside a frame, the strip less the frame.
    const double textHeight = std::max(1.0, safeHeight - (spec.frame ? 2 * FrameSpacePt : 0.0));

    Layout layout;

    // Artwork first: it takes its share of the length, and the text has to make
    // do with the rest.
    if (!spec.picturePath.isEmpty())
        layout.artwork = loadPicture(spec.picturePath, &layout.artworkError);
    else if (spec.codeType != CodeType::None)
        layout.artwork = renderCode(spec.codeType, spec.codeData, &layout.artworkError);

    if (!layout.artwork.isNull()) {
        const double aspect = double(layout.artwork.width())
                              / std::max(1, layout.artwork.height());

        if (layout.artwork.height() == 1) {
            // A barcode is one pixel per module. Its width must follow from the
            // module width, not from the space available: squeezed below roughly
            // a quarter millimetre per bar, no scanner reads it. Two printer dots
            // give 0.28 mm at 180 dpi, which is the practical minimum.
            const double dotsPerModule = 2.0;
            layout.artworkWidth = layout.artwork.width() * dotsPerModule / HeadDpiDefault * 72.0;
            const double moduleMm = layout.artworkWidth / layout.artwork.width() / PtPerMm;
            if (moduleMm < 0.25) {
                layout.warnings << QCoreApplication::translate("Label",
                                    "barcode bars are %1 mm wide — most scanners need 0.25 mm")
                                       .arg(moduleMm, 0, 'f', 2);
            }
        } else {
            layout.artworkWidth = safeHeight * aspect;
            // Same concern for QR: below about 0.4 mm per module reading gets
            // unreliable, and on narrow tape that happens quickly.
            const double moduleMm = safeHeight / layout.artwork.height() / PtPerMm;
            if (spec.codeType == CodeType::Qr && moduleMm < 0.4) {
                layout.warnings << QCoreApplication::translate("Label",
                                    "QR modules are %1 mm — use wider tape or less content")
                                       .arg(moduleMm, 0, 'f', 2);
            }
        }
        layout.artworkWidth = std::max(layout.artworkWidth, 3.0);
    }
    if (!layout.artworkError.isEmpty())
        layout.warnings << layout.artworkError;

    const double artworkSpace = layout.artwork.isNull()
                                    ? 0.0
                                    : layout.artworkWidth + margin;

    double size = spec.sizePt;

    if (spec.autoSize) {
        // Find the largest size whose glyphs still fit the printable tape height …
        double lo = 2.0, hi = 400.0;
        for (int i = 0; i < 40; ++i) {
            const double mid = (lo + hi) / 2;
            const Measurement m = measure(spec, mid);
            // Turned across the tape, the block's width and height swap roles.
            bool fits = (spec.across() ? m.textWidth : m.inkHeight) <= textHeight;
            if (fits && !spec.autoLength) {
                const double usable = std::max(1.0, spec.lengthMm * PtPerMm
                                                        - 2 * margin - artworkSpace);
                // … and the other way too, at a fixed length
                fits = (spec.across() ? m.inkHeight : m.textWidth) <= usable;
            }
            if (fits)
                lo = mid;
            else
                hi = mid;
        }
        size = lo;
    }

    const Measurement m = measure(spec, size);
    const double crossing = spec.across() ? m.textWidth : m.inkHeight;   // across the tape
    const double running = spec.across() ? m.inkHeight : m.textWidth;    // along it
    if (crossing > textHeight + 0.5) {
        layout.warnings << (spec.across()
                                ? QCoreApplication::translate("Label", "Text is %1 mm wide, only %2 mm are printable")
                                : QCoreApplication::translate("Label", "Text is %1 mm tall, only %2 mm are printable"))
                               .arg(crossing / PtPerMm, 0, 'f', 1)
                               .arg(textHeight / PtPerMm, 0, 'f', 1);
    }

    const double length = spec.autoLength
                              ? std::max(running + 2 * margin + artworkSpace, 8 * PtPerMm)
                              : spec.lengthMm * PtPerMm;

    if (running > length - 2 * margin - artworkSpace + 0.5) {
        layout.overflow = true;
        layout.warnings << QCoreApplication::translate("Label", "Text needs %1 mm of length")
                               .arg((running + 2 * margin + artworkSpace) / PtPerMm,
                                    0, 'f', 0);
    }

    // Centre the ink inside the printable strip, not on the tape as a whole.
    const double safeTop = spec.printableTopPt();

    layout.font = buildFont(spec, size);
    layout.sizePt = size;
    layout.lengthPt = length;
    layout.lineHeight = m.lineHeight;
    layout.inkHeight = m.inkHeight;
    layout.firstBaseline = safeTop + (safeHeight - m.inkHeight) / 2 - m.inkTop;
    layout.textWidth = m.textWidth;
    layout.blockLength = running;
    layout.lineWidths = m.widths;
    return layout;
}

static void renderPlain(QPainter &painter, const Spec &spec, const Layout &layout)
{
    const double margin = sideMarginPt(spec);
    const double safeTop = spec.printableTopPt();

    painter.setPen(QPen(Qt::black));

    // Artwork sits on its side of the label, vertically centred in the strip the
    // head can reach; the text keeps the remaining width.
    double textLeft = margin;
    double textRight = layout.lengthPt - margin;
    if (!layout.artwork.isNull()) {
        const double aspect = double(layout.artwork.width())
                              / std::max(1, layout.artwork.height());
        const double height = layout.artwork.height() == 1
                                  ? spec.printablePt() * 0.75
                                  : std::min(spec.printablePt(), layout.artworkWidth / aspect);
        const double width = layout.artworkWidth;
        const double y = safeTop + (spec.printablePt() - height) / 2;
        const double x = spec.artworkSide == Spec::Side::Left
                             ? margin
                             : layout.lengthPt - margin - width;

        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform, layout.artwork.height() > 1);
        painter.drawImage(QRectF(x, y, width, height), layout.artwork);
        painter.restore();

        if (spec.artworkSide == Spec::Side::Left)
            textLeft += width + margin;
        else
            textRight -= width + margin;
    }

    if (spec.frame) {
        const double inset = FrameInsetPt;
        const double endInset = FrameEndInsetPt;   // clear of the cut
        painter.save();
        painter.setPen(QPen(Qt::black, FramePenPt));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(QRectF(endInset, safeTop + inset,
                                layout.lengthPt - 2 * endInset,
                                spec.printablePt() - 2 * inset));
        painter.restore();
    }

    const QStringList lines = spec.lines();
    if (spec.across()) {
        // The block as it would stand upright — u in reading direction, v down
        // the lines, first baseline at v = 0 — turned a quarter turn against the
        // clock: u points across the tape towards its upper edge, v along the
        // tape. So the top of the text faces the start of the label.
        const Measurement m = measure(spec, layout.sizePt);
        const double blockLeft = textLeft + (textRight - textLeft - m.inkHeight) / 2;
        const double blockBottom = safeTop + (spec.printablePt() + m.textWidth) / 2;
        painter.save();
        painter.translate(blockLeft - m.inkTop, blockBottom);
        painter.rotate(-90);
        painter.scale(1.0 / UnitsPerPt, 1.0 / UnitsPerPt);
        painter.setFont(layout.font);
        for (int i = 0; i < lines.size(); ++i) {
            const double w = i < m.widths.size() ? m.widths.at(i) : 0.0;
            double u;
            switch (spec.align) {
            case Align::Left:  u = 0; break;
            case Align::Right: u = m.textWidth - w; break;
            default:           u = (m.textWidth - w) / 2; break;
            }
            painter.drawText(QPointF(u * UnitsPerPt, i * m.lineHeight * UnitsPerPt), lines.at(i));
        }
        painter.restore();
        return;
    }

    // The font is defined in units, so the coordinate system is scaled down for
    // the text output to keep one unit at 1/10 pt.
    painter.save();
    painter.scale(1.0 / UnitsPerPt, 1.0 / UnitsPerPt);
    painter.setFont(layout.font);

    double y = layout.firstBaseline;
    for (int i = 0; i < lines.size(); ++i) {
        const double w = i < layout.lineWidths.size() ? layout.lineWidths.at(i) : 0.0;
        double x;
        switch (spec.align) {
        case Align::Left:  x = textLeft; break;
        case Align::Right: x = textRight - w; break;
        default:           x = textLeft + (textRight - textLeft - w) / 2; break;
        }
        painter.drawText(QPointF(x * UnitsPerPt, y * UnitsPerPt), lines.at(i));
        y += layout.lineHeight;
    }
    painter.restore();
}

QImage renderToImage(const Spec &spec, const Layout &layout, int dpi)
{
    const double scale = dpi / 72.0;
    const int w = std::max(1, int(qRound(layout.lengthPt * scale)));
    const int h = std::max(1, int(qRound(spec.pagePt() * scale)));

    QImage image(w, h, QImage::Format_RGB32);
    image.fill(Qt::white);

    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.scale(scale, scale);
    render(p, spec, layout);
    p.end();

    // The printer is monochrome, so grey is closer to the result than colour.
    QImage grey = image.convertToFormat(QImage::Format_Grayscale8);

    // Emoji artwork lives mostly in the middle greys, which a monochrome tape
    // dithers away to almost nothing. Stretching the range keeps the shapes
    // legible without turning them into black blobs.
    uchar curve[256];
    for (int i = 0; i < 256; ++i) {
        const double v = std::clamp((i / 255.0 - 0.12) / 0.76, 0.0, 1.0);
        curve[i] = uchar(qRound(v * 255));
    }
    for (int y = 0; y < grey.height(); ++y) {
        uchar *line = grey.scanLine(y);
        for (int x = 0; x < grey.width(); ++x)
            line[x] = curve[line[x]];
    }
    return grey;
}

// The plain label one section of a cable shape is: what is drawn at each offset.
static Spec sectionSpec(const Spec &spec, double sectionPt)
{
    Spec section = spec;
    section.form = Form::Plain;
    section.autoLength = false;
    section.lengthMm = sectionPt / PtPerMm;
    if (spec.form == Form::CableWrap) {
        // Along the cable is across the tape; and between two repeats one margin
        // is enough, so each brings half of it.
        if (section.direction == Direction::Along)
            section.direction = Direction::Across;
        section.marginMm = spec.marginMm / 2;
    }
    return section;
}

static Layout cableLayout(const Spec &spec)
{
    const double round = M_PI * std::max(0.0, spec.cableMm) * PtPerMm;
    Layout layout;
    double total = 0;
    double section = 0;
    QList<double> offsets;

    if (spec.form == Form::CableWrap) {
        total = spec.autoLength ? std::max(round, 8 * PtPerMm) : spec.lengthMm * PtPerMm;
        // How long is one repeat at the size that spans the tape?
        Spec probe = sectionSpec(spec, total);
        probe.autoLength = true;
        const Layout once = plainLayout(probe);
        const double need = once.blockLength + 2 * probe.marginMm * PtPerMm;
        const int repeats = std::max(1, int(std::floor(total / std::max(need, 1.0) + 1e-6)));
        section = total / repeats;
        // With a single repeat that is too long, the fixed length shrinks it.
        layout = plainLayout(sectionSpec(spec, section));
        for (int i = 0; i < repeats; ++i)
            offsets << i * section;
    } else {
        if (spec.autoLength) {
            Spec flag = spec;
            flag.form = Form::Plain;
            layout = plainLayout(flag);
            section = layout.lengthPt;
            total = 2 * section + round;
        } else {
            total = spec.lengthMm * PtPerMm;
            const double room = (total - round) / 2;
            section = std::max(room, 4 * PtPerMm);
            layout = plainLayout(sectionSpec(spec, section));
            if (room < 4 * PtPerMm) {
                layout.overflow = true;
                layout.warnings << QCoreApplication::translate("Label",
                                       "A cable of %1 mm takes %2 mm of the label — too little "
                                       "is left for the two flags")
                                       .arg(spec.cableMm, 0, 'f', 1)
                                       .arg(round / PtPerMm, 0, 'f', 0);
            }
        }
        offsets << 0.0 << section + round;
    }

    layout.sectionPt = section;
    layout.sectionOffsets = offsets;
    layout.lengthPt = total;
    return layout;
}

Layout computeLayout(const Spec &spec)
{
    return spec.form == Form::Plain ? plainLayout(spec) : cableLayout(spec);
}

void render(QPainter &painter, const Spec &spec, const Layout &layout)
{
    if (layout.sectionOffsets.isEmpty()) {
        renderPlain(painter, spec, layout);
        return;
    }
    const Spec section = sectionSpec(spec, layout.sectionPt);
    Layout one = layout;
    one.lengthPt = layout.sectionPt;
    one.sectionOffsets.clear();
    for (const double offset : layout.sectionOffsets) {
        painter.save();
        painter.translate(offset, 0);
        renderPlain(painter, section, one);
        painter.restore();
    }
}

void paintLabel(QPainter &painter, const Spec &spec, const Layout &layout, int dpi)
{
    if (!needsRasterGlyphs(spec)) {
        render(painter, spec, layout);
        return;
    }
    const QImage image = renderToImage(spec, layout, dpi);
    painter.drawImage(QRectF(0, 0, layout.lengthPt, spec.pagePt()), image);
}

PageSize writePdf(const QString &path, const Spec &spec, const Layout &layout)
{
    return writePdf(path, QList<Spec>{spec}, QList<Layout>{layout});
}

PageSize writePdf(const QString &path, const QList<Spec> &specs, const QList<Layout> &layouts)
{
    if (specs.isEmpty() || specs.size() != layouts.size())
        return {0, 0};
    // One page size for the whole job: the longest label sets it.
    const double wPt = specs.first().pagePt();
    double hPt = 0;
    for (const Layout &layout : layouts)
        hPt = std::max(hPt, layout.lengthPt);
    hPt += tubeTailPt(specs);

    QPdfWriter writer(path);
    writer.setResolution(600);
    writer.setPageSize(QPageSize(QSizeF(wPt, hPt), QPageSize::Point,
                                 QStringLiteral("label"), QPageSize::ExactMatch));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);

    QPainter p(&writer);
    const double s = writer.resolution() / 72.0;
    for (int i = 0; i < specs.size(); ++i) {
        const Spec &spec = specs.at(i);
        const Layout &layout = layouts.at(i);
        if (i > 0)
            writer.newPage();
        p.save();
        p.scale(s, s);
        p.translate(wPt, 0);          // the tape runs across the page direction
        p.rotate(90);
        if (spec.mirror) {
            p.translate(layout.lengthPt, 0);
            p.scale(-1, 1);
        }
        paintLabel(p, spec, layout, writer.resolution());
        p.restore();
    }
    p.end();

    return {int(qRound(wPt)), int(qRound(hPt))};
}

} // namespace ptouch
