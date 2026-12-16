// Checks the measurements that were verified against the real device.
//
// The crux is font scaling: Qt converts point sizes against the device DPI. Scaling
// the coordinate system on top of that (600 dpi PDF) makes the text come out DPI/72
// too large while every other measurement looks right. So this does not merely do
// arithmetic — it rasterises the produced PDF and measures the ink.
#include "Provision.h"
#include "Batch.h"
#include "Config.h"
#include "Engine.h"
#include "Printer.h"
#include "Sdp.h"
#include "Snmp.h"
#include "Status.h"

#include <QStandardPaths>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace ptouch;

namespace {

int failures = 0;

void check(bool condition, const QString &what)
{
    std::printf("%s  %s\n", condition ? "ok  " : "FAIL", qPrintable(what));
    if (!condition)
        ++failures;
}

void checkNear(double actual, double expected, double tolerance, const QString &what)
{
    const bool ok = std::fabs(actual - expected) <= tolerance;
    std::printf("%s  %s (%.2f, expected %.2f ± %.2f)\n",
                ok ? "ok  " : "FAIL", qPrintable(what), actual, expected, tolerance);
    if (!ok)
        ++failures;
}

// Rasterises the PDF at 10 pixels per millimetre and measures the actual ink.
struct Ink {
    bool valid = false;
    double pageWidthMm = 0, pageHeightMm = 0;
    double acrossMm = 0, alongMm = 0;
    double marginTopMm = 0, marginBottomMm = 0;
    double marginLeadMm = 0, marginTrailMm = 0;
};

Ink measurePdf(const QString &pdfPath, const QString &workDir)
{
    Ink ink;
    const QString stem = workDir + QStringLiteral("/raster");
    QProcess pdftoppm;
    pdftoppm.start(QStringLiteral("pdftoppm"),
                   {QStringLiteral("-r"), QStringLiteral("254"), QStringLiteral("-gray"),
                    QStringLiteral("-png"), pdfPath, stem});
    if (!pdftoppm.waitForFinished(30000) || pdftoppm.exitCode() != 0)
        return ink;   // without poppler-utils this part is skipped

    QImage image(stem + QStringLiteral("-1.png"));
    if (image.isNull())
        image = QImage(stem + QStringLiteral("-01.png"));
    if (image.isNull())
        return ink;

    image = image.convertToFormat(QImage::Format_Grayscale8);
    const int w = image.width(), h = image.height();
    int minX = w, maxX = -1, minY = h, maxY = -1;
    for (int y = 0; y < h; ++y) {
        const uchar *line = image.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            if (line[x] < 128) {
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
            }
        }
    }
    if (maxX < 0)
        return ink;

    ink.valid = true;
    ink.pageWidthMm = w / 10.0;
    ink.pageHeightMm = h / 10.0;
    ink.acrossMm = (maxX - minX + 1) / 10.0;
    ink.alongMm = (maxY - minY + 1) / 10.0;
    ink.marginTopMm = minX / 10.0;
    ink.marginBottomMm = (w - 1 - maxX) / 10.0;
    ink.marginLeadMm = minY / 10.0;
    ink.marginTrailMm = (h - 1 - maxY) / 10.0;
    return ink;
}

void testTapeTable()
{
    int tapeCount = 0, tubeCount = 0;
    for (const Tape &t : tapes())
        ++(t.tube ? tubeCount : tapeCount);
    check(tapeCount == 8, "eight tape widths known");
    check(tubeCount == 5, "and five heat-shrink tubes");
    check(tapeFor(12.0) != nullptr, "12 mm is a known tape width");
    check(tapeFor(13.0) == nullptr, "13 mm is not a known tape width");
    check(tapeIndex(24.0) == 6, "24 mm sits between 21 and 36 mm");

    Spec s;
    s.tapeMm = 12.0;
    checkNear(s.tapePt(), 34.0, 0.01, "12 mm tape is 34 pt wide");
    checkNear(s.printablePt() / PtPerMm, 10.73, 0.05, "12 mm tape: printable height");
    s.tapeMm = 24.0;
    checkNear(s.printablePt() / PtPerMm, 18.06, 0.05, "24 mm tape: printable height");

    // The head is the limit whenever the tape could take more: 36 mm tape would
    // allow 192 dots, but a 128 dot head reaches only 18.06 mm of it.
    s.tapeMm = 36.0;
    s.model = QStringLiteral("PT-P710BT");
    checkNear(s.printablePt() / PtPerMm, 18.06, 0.05, "128 dot head limits wide tape");
    s.model = QStringLiteral("PT-P900Wc");
    checkNear(s.printablePt() / PtPerMm, 32.0, 0.6, "360 dpi head prints wider");
    s.tapeMm = 12.0;
    s.model = QStringLiteral("PT-2300");           // 112 dot head
    checkNear(s.printablePt() / PtPerMm, 10.73, 0.05, "narrow head, narrow tape unaffected");
}

void testAutoSizeFillsTape()
{
    // Automatic sizing has to use the printable height rather than the font
    // metrics, otherwise the text stays noticeably smaller than it could be.
    for (const double width : {12.0, 24.0}) {
        Spec s;
        s.tapeMm = width;
        s.text = QStringLiteral("Workshop");
        const Layout l = computeLayout(s);
        checkNear(l.inkHeight, s.printablePt(), 0.6,
                  QStringLiteral("%1 mm: text fills the printable height").arg(width));
        check(l.warnings.isEmpty(), QStringLiteral("%1 mm: no warning").arg(width));
    }
}

void testFrameLeavesRoomForText()
{
    // The frame is drawn inside the printable strip. Text sized to fill that
    // strip ran into it: on a 5.8 mm tube the frame took a third of the height
    // and cut the letters off (seen on the device, 2026-12-12).
    for (const double width : {5.8, 12.0, 24.0}) {
        Spec plain;
        plain.model = QStringLiteral("PT-P950NW");
        plain.tapeMm = width;
        plain.text = QStringLiteral("B4");
        Spec framed = plain;
        framed.frame = true;
        const Layout lp = computeLayout(plain);
        const Layout lf = computeLayout(framed);
        checkNear(lf.inkHeight, framed.printablePt() - 2 * FrameSpacePt, 0.6,
                  QStringLiteral("%1 mm framed: text fills the height inside the frame").arg(width));
        check(lf.sizePt < lp.sizePt,
              QStringLiteral("%1 mm framed: smaller than without a frame").arg(width));
        check(lf.warnings.isEmpty(), QStringLiteral("%1 mm framed: no warning").arg(width));
        // "B4" has no descenders: its ink reaches from the baseline upwards.
        const double top = (framed.pagePt() - framed.printablePt()) / 2;
        const double textTop = lf.firstBaseline - lf.inkHeight;
        check(textTop >= top + FrameSpacePt - 0.6,
              QStringLiteral("%1 mm framed: text starts below the frame line").arg(width));
    }
}

void testMultiLineShrinks()
{
    Spec one, two;
    one.text = QStringLiteral("Fuse box");
    two.text = QStringLiteral("Fuse box\nF3 16A");
    const Layout l1 = computeLayout(one);
    const Layout l2 = computeLayout(two);
    check(l2.sizePt < l1.sizePt, "two lines yield a smaller font");
    checkNear(l2.inkHeight, two.printablePt(), 0.6, "two lines fill the tape height");
}

void testFixedLength()
{
    Spec s;
    s.text = QStringLiteral("Left");
    s.autoLength = false;
    s.lengthMm = 60;
    const Layout l = computeLayout(s);
    checkNear(l.lengthPt / PtPerMm, 60.0, 0.01, "fixed length is honoured");
    check(!l.overflow, "short text fits the fixed length");
}

void testOverflowDetected()
{
    Spec s;
    s.text = QStringLiteral("A very long text that will not fit");
    s.autoLength = false;
    s.autoSize = false;
    s.sizePt = 30;
    s.lengthMm = 20;
    const Layout l = computeLayout(s);
    check(l.overflow, "overlong text is detected");
    check(!l.warnings.isEmpty(), "overlong text produces a warning");
}

void testPdfGeometry(const QString &workDir)
{
    Spec s;
    s.tapeMm = 12.0;
    s.text = QStringLiteral("Workshop");
    const Layout l = computeLayout(s);

    const QString pdf = workDir + QStringLiteral("/label.pdf");
    const PageSize page = writePdf(pdf, s, l);
    check(page.widthPt == 34, "PDF page is 34 pt wide");
    checkNear(page.heightPt / PtPerMm, l.lengthPt / PtPerMm, 0.5,
              "PDF page length matches the layout");

    const Ink ink = measurePdf(pdf, workDir);
    if (!ink.valid) {
        std::printf("skipped: pdftoppm not available\n");
        return;
    }
    checkNear(ink.pageWidthMm, 12.0, 0.15, "rasterised page is 12 mm wide");
    checkNear(ink.acrossMm, 10.6, 0.8, "ink uses the printable tape height");
    checkNear(ink.marginTopMm, ink.marginBottomMm, 0.5, "text is centred on the tape");
    // The measured margin is the configured one plus the glyph's side bearing,
    // which depends on the first and last letter — hence the generous tolerance.
    checkNear(ink.marginLeadMm, s.marginMm, 1.0, "leading side margin as configured");
    checkNear(ink.marginTrailMm, s.marginMm, 1.0, "trailing side margin as configured");
}

void testGlyphDetection()
{
    // Plain text and outline symbols draw as vectors; anything only the colour
    // bitmap font provides has to take the image path or the PDF loses it.
    Spec plain;
    plain.text = QStringLiteral("Workshop 12");
    check(!needsRasterGlyphs(plain), "plain text draws as outlines");

    Spec star;
    star.text = QStringLiteral("★ Shelf");
    check(!needsRasterGlyphs(star), "outline symbols draw as outlines");

    Spec emoji;
    emoji.text = QStringLiteral("🔧 Tool");
    // Only a machine with a colour emoji font can show the difference.
    bool colourFont = false;
    for (const QString &family : QFontDatabase::families())
        colourFont = colourFont || family.contains(QLatin1String("Color Emoji"));
    if (colourFont) {
        check(needsRasterGlyphs(emoji), "pictographs need the image path");
        // DejaVu Sans has an outline for this one, Qt takes the colour glyph anyway.
        Spec bolt;
        bolt.text = QStringLiteral("⚡ Mains");
        check(needsRasterGlyphs(bolt), "emoji with an outline twin need the image path");

        // Qt keeps a colour glyph's unhinted advance in 16 bits of 26.6 fixed
        // point: from 512 px on it wraps and the emoji lands on its neighbours.
        for (const double sizePt : {20.0, 60.0, 100.0}) {
            Spec word;
            word.tapeMm = 36.0;
            word.autoSize = false;
            word.sizePt = sizePt;
            word.text = QStringLiteral("Tool");
            Spec both = word;
            both.text = QStringLiteral("🔧 Tool");
            const double extra = computeLayout(both).textWidth - computeLayout(word).textWidth;
            check(extra > sizePt && extra < 2.0 * sizePt,
                  QStringLiteral("emoji takes its width at %1 pt (%2 pt)").arg(sizePt).arg(extra, 0, 'f', 1));
        }
    } else {
        std::printf("skip  pictographs need the image path (no colour emoji font installed)\n");
    }

    // The image has to carry actual ink, otherwise the emoji silently vanishes.
    const Layout l = computeLayout(emoji);
    const QImage image = renderToImage(emoji, l, 300);
    int dark = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qGray(image.pixel(x, y)) < 200)
                ++dark;
    check(dark > 500, "rendered image contains the pictograph");
    check(image.format() == QImage::Format_Grayscale8, "image is greyscale for the tape");
}

// Where the ink of a rendered label lies, in millimetres from its start and
// from the upper tape edge.
struct InkBox {
    double left = 0, right = 0, top = 0, bottom = 0;
    int firstColumn = 0, lastColumn = 0;   // dark pixels in the outermost columns
    bool any = false;
    double along() const { return right - left; }
    double across() const { return bottom - top; }
};

InkBox inkBox(const Spec &spec, const Layout &layout)
{
    const int dpi = 360;
    const QImage image = renderToImage(spec, layout, dpi);
    int x0 = image.width(), x1 = -1, y0 = image.height(), y1 = -1;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qGray(image.pixel(x, y)) < 128) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
    InkBox box;
    if (x1 < 0)
        return box;
    box.any = true;
    const double mm = 25.4 / dpi;
    box.left = x0 * mm; box.right = (x1 + 1) * mm;
    box.top = y0 * mm; box.bottom = (y1 + 1) * mm;
    for (int y = 0; y < image.height(); ++y) {
        box.firstColumn += qGray(image.pixel(x0 + 1, y)) < 128;
        box.lastColumn += qGray(image.pixel(x1 - 1, y)) < 128;
    }
    return box;
}

void testDirection()
{
    Spec along;
    along.model = QStringLiteral("PT-P950NW");
    along.tapeMm = 24.0;
    along.text = QStringLiteral("Storage");
    Spec across = along;
    across.direction = Direction::Across;
    const double printableMm = along.printablePt() / PtPerMm;
    const double tapeMm = along.pagePt() / PtPerMm;

    const Layout la = computeLayout(along);
    const Layout lc = computeLayout(across);
    check(lc.lengthPt < la.lengthPt / 2, "across: a word turned across the tape makes a short label");
    check(lc.textWidth <= across.printablePt() + 0.5 && lc.textWidth > across.printablePt() * 0.9,
          "across: sized so the word spans the printable width");
    check(lc.warnings.isEmpty() && !lc.overflow, "across: without complaint");

    const InkBox a = inkBox(along, la);
    const InkBox c = inkBox(across, lc);
    check(a.any && a.along() > 3 * a.across(), "along: the word runs along the tape");
    check(c.any && c.across() > 3 * c.along(), "across: the word runs across it");
    checkNear(c.across(), printableMm, printableMm * 0.12, "across: from edge to edge of what the head reaches (mm)");
    check(c.top >= (tapeMm - printableMm) / 2 - 0.3 && c.bottom <= (tapeMm + printableMm) / 2 + 0.3,
          "across: and not beyond it");
    checkNear(c.left, across.marginMm, 0.6, "across: the margin in front as configured (mm)");
    checkNear(lc.lengthPt / PtPerMm - c.right, across.marginMm, 0.6, "across: and behind (mm)");

    // Which way up: a T has its bar at the top, and the top faces the label's start.
    Spec t = across;
    t.text = QStringLiteral("T");
    const InkBox tb = inkBox(t, computeLayout(t));
    check(tb.any && tb.firstColumn > 3 * std::max(1, tb.lastColumn),
          "across: the top of the text faces the start of the label");

    // Two lines: the first comes first on the tape, and the label grows by a line.
    Spec two = across;
    two.autoSize = false;
    two.sizePt = 12;
    two.text = QStringLiteral("Top\nBelow");
    Spec one = two;
    one.text = QStringLiteral("Below");
    checkNear((computeLayout(two).lengthPt - computeLayout(one).lengthPt),
              computeLayout(two).lineHeight, 1.5, "across: a second line adds one line of length (pt)");

    // A fixed length limits the lines, not the word.
    Spec fixed = across;
    fixed.autoLength = false;
    fixed.lengthMm = 12;
    fixed.text = QStringLiteral("A\nB\nC\nD\nE\nF");
    const Layout lf = computeLayout(fixed);
    check(!lf.overflow && lf.blockLength <= (12 - 2 * fixed.marginMm) * PtPerMm + 0.5,
          "across: at a fixed length the size shrinks until the lines fit");

    // Stacked: every letter on a line of its own.
    Spec stacked = along;
    stacked.direction = Direction::Stacked;
    stacked.text = QStringLiteral("AB C\nÄ🔧");
    check(stacked.lines() == QStringList({QStringLiteral("A"), QStringLiteral("B"), QString(),
                                          QStringLiteral("C"), QString(), QStringLiteral("Ä"),
                                          QStringLiteral("🔧")}),
          "stacked: one letter per line, a blank or a line break leaves a gap, an emoji stays whole");
    stacked.text = QStringLiteral("FUSE");
    const Layout ls = computeLayout(stacked);
    const InkBox s = inkBox(stacked, ls);
    check(s.any && s.along() > 2 * s.across() * 0.9 && ls.warnings.isEmpty(),
          "stacked: four letters make a label longer than the tape is wide");
    // The widest letter's advance fills the width; its ink is a little narrower.
    check(s.across() > printableMm * 0.7 && s.across() <= printableMm + 0.3,
          "stacked: the widest letter fills the printable width");
    Spec narrow = stacked;
    narrow.text = QStringLiteral("I");
    Spec wide = stacked;
    wide.text = QStringLiteral("W");
    check(computeLayout(narrow).sizePt > computeLayout(wide).sizePt,
          "stacked: a narrow letter alone may be larger than a wide one");

    // The PDF page follows the label either way.
    QTemporaryDir dir;
    const PageSize page = writePdf(dir.path() + QStringLiteral("/v.pdf"), across, lc);
    check(page.widthPt == int(qRound(across.pagePt())) && page.heightPt == int(qRound(lc.lengthPt)),
          "across: the PDF page is the tape wide and the short label long");
}

// The stretches of a rendered label that carry ink, along the tape, in mm.
// Gaps narrower than `joinMm` do not split a stretch (the space between letters).
QList<QPair<double, double>> inkRuns(const Spec &spec, const Layout &layout, double joinMm)
{
    const int dpi = 360;
    const QImage image = renderToImage(spec, layout, dpi);
    const double mm = 25.4 / dpi;
    QList<QPair<double, double>> runs;
    int start = -1, last = -1;
    for (int x = 0; x < image.width(); ++x) {
        bool dark = false;
        for (int y = 0; y < image.height() && !dark; ++y)
            dark = qGray(image.pixel(x, y)) < 128;
        if (!dark)
            continue;
        if (start >= 0 && (x - last) * mm > joinMm) {
            runs << qMakePair(start * mm, (last + 1) * mm);
            start = -1;
        }
        if (start < 0)
            start = x;
        last = x;
    }
    if (start >= 0)
        runs << qMakePair(start * mm, (last + 1) * mm);
    return runs;
}

// One repeat of a wrap label on its own: the plain label a section is.
Spec sectionSpecForTest(const Spec &wrap, const Layout &layout)
{
    Spec s = wrap;
    s.form = Form::Plain;
    s.direction = Direction::Across;
    s.marginMm = wrap.marginMm / 2;
    s.autoLength = false;
    s.lengthMm = layout.sectionPt / PtPerMm;
    return s;
}
Layout sectionLayoutForTest(const Layout &layout)
{
    Layout one = layout;
    one.lengthPt = layout.sectionPt;
    one.sectionOffsets.clear();
    return one;
}

void testCableShapes()
{
    Spec plain;
    plain.model = QStringLiteral("PT-P950NW");
    plain.tapeMm = 12.0;
    plain.autoSize = false;
    plain.sizePt = 10;
    plain.text = QStringLiteral("SW-07");
    const Layout lp = computeLayout(plain);
    const double plainMm = lp.lengthPt / PtPerMm;

    // Flag: the text at both ends, the cable's circumference blank between.
    Spec flag = plain;
    flag.form = Form::Flag;
    flag.cableMm = 6.0;
    const double roundMm = M_PI * 6.0;
    const Layout lf = computeLayout(flag);
    checkNear(lf.lengthPt / PtPerMm, 2 * plainMm + roundMm, 0.1,
              "flag: two labels and the cable's circumference long (mm)");
    auto runs = inkRuns(flag, lf, 3.0);
    check(runs.size() == 2, "flag: the text is printed twice");
    if (runs.size() == 2) {
        checkNear(runs.at(1).first - runs.at(0).first, plainMm + roundMm, 0.15,
                  "flag: the second one flag and one circumference further on (mm)");
        checkNear(runs.at(1).first - runs.at(0).second, roundMm + 2 * flag.marginMm, 0.6,
                  "flag: blank between them for the cable and the two margins (mm)");
        checkNear(runs.at(0).second - runs.at(0).first, runs.at(1).second - runs.at(1).first, 0.1,
                  "flag: both the same (mm)");
    }
    check(lf.warnings.isEmpty() && !lf.overflow, "flag: without complaint");

    // In a run every label has the longest one's length: the flags grow, the
    // part around the cable stays what the cable needs.
    Spec field = flag;
    field.text = QStringLiteral("{label}");
    const Batch batch = buildBatch(field, parseList(QStringLiteral("A\nSWITCH-0042")), RunOptions());
    check(batch.size() == 2 && batch.errors.isEmpty()
              && std::abs(batch.layouts.at(0).lengthPt - batch.layouts.at(1).lengthPt) < 0.01,
          "flag: the labels of a run share one length");
    runs = inkRuns(batch.specs.at(0), batch.layouts.at(0), 3.0);
    check(runs.size() == 2 && !batch.layouts.at(0).overflow,
          "flag: and the short one is still a flag with its text twice");
    Spec cramped = flag;
    cramped.autoLength = false;
    cramped.lengthMm = 20;
    check(computeLayout(cramped).overflow && !computeLayout(cramped).warnings.isEmpty(),
          "flag: a fixed length the cable alone uses up is said to be too short");

    // Wrap: as long as the cable is round, the text across the tape, repeated.
    Spec wrap = plain;
    wrap.form = Form::CableWrap;
    wrap.autoSize = true;
    wrap.cableMm = 20.0;
    const Layout lw = computeLayout(wrap);
    checkNear(lw.lengthPt / PtPerMm, M_PI * 20.0, 0.05, "wrap: as long as the cable is round (mm)");
    check(lw.sectionOffsets.size() >= 3, "wrap: the text repeats around a thick cable");
    runs = inkRuns(wrap, lw, 0.5);
    check(runs.size() == lw.sectionOffsets.size(), "wrap: every repeat is printed");
    if (runs.size() >= 2) {
        checkNear(runs.at(1).first - runs.at(0).first, lw.sectionPt / PtPerMm, 0.1,
                  "wrap: evenly spaced (mm)");
        checkNear(runs.at(0).first, lw.lengthPt / PtPerMm - runs.last().second, 0.3,
                  "wrap: with the same room at both ends (mm)");
    }
    const InkBox one = inkBox(sectionSpecForTest(wrap, lw), sectionLayoutForTest(lw));
    check(one.any && one.across() > 2 * one.along(), "wrap: the text runs across the tape, along the cable");
    check(lw.warnings.isEmpty() && !lw.overflow, "wrap: without complaint");

    // A thin cable: one repeat, shrunk until it fits around.
    Spec thin = wrap;
    thin.cableMm = 3.0;
    thin.text = QStringLiteral("L1\nL2\nL3");
    const Layout lt = computeLayout(thin);
    check(lt.sectionOffsets.size() == 1 && !lt.overflow && lt.sizePt < lw.sizePt,
          "wrap: around a thin cable the text appears once, smaller");
    checkNear(lt.lengthPt / PtPerMm, M_PI * 3.0, 0.05, "wrap: and the label is still the cable's circumference (mm)");

    QTemporaryDir dir;
    const PageSize page = writePdf(dir.path() + QStringLiteral("/w.pdf"), wrap, lw);
    check(page.heightPt == int(qRound(lw.lengthPt)), "wrap: the PDF page is that long");
}

// Heat-shrink tube: recognised by its media type, narrower than tape of the
// same nominal width. Figures from Brother's Raster Command Reference, PT-P900.
void testTube()
{
    // What a PT-P950NW answers with a 5.8 mm tube loaded: "6 mm", media type 11h.
    QByteArray frame(StatusLength, '\0');
    frame[10] = 6;
    frame[11] = 0x11;
    const Status s = decodeStatus(frame);
    check(s.ok && s.tapeMm == 6 && s.mediaCode == MediaTube2to1
              && s.mediaType == QStringLiteral("heat-shrink tube"),
          "tube: the status names it");
    checkNear(s.widthMm(), 5.8, 0.001, "tube: reported as 6 mm, laid out as 5.8 mm");
    frame[11] = 0x01;
    checkNear(decodeStatus(frame).widthMm(), 6.0, 0.001, "tube: the same width as tape is 6 mm");
    checkNear(loadedWidthMm(4, 0x01), 3.5, 0.001, "tube: the 3.5 mm tape is reported as 4");
    check(loadedWidthMm(9, MediaTube2to1) == 8.8 && loadedWidthMm(24, MediaTube2to1) == 23.6,
          "tube: the other 2:1 sizes map as well");
    check(loadedWidthMm(6, MediaTube3to1) == 0 && loadedWidthMm(7, MediaTube2to1) == 0,
          "tube: a size without figures is not guessed at");

    Spec tube;
    tube.model = QStringLiteral("PT-P950NW");
    tube.tapeMm = 5.8;
    Spec tape = tube;
    tape.tapeMm = 6.0;
    checkNear(tube.printablePt(), 56 / 360.0 * 72.0, 0.01, "tube: 56 dots are printable on 5.8 mm (pt)");
    checkNear(tube.printablePt() / PtPerMm, 3.95, 0.01, "tube: that is 3.95 mm");
    check(tube.printablePt() < tape.printablePt() && tube.pagePt() == 16,
          "tube: less than on 6 mm tape, on a 16 pt page");

    tube.text = QStringLiteral("L1");
    const Layout l = computeLayout(tube);
    const InkBox box = inkBox(tube, l);
    const double pageMm = tube.pagePt() / PtPerMm;
    check(box.any && l.warnings.isEmpty(), "tube: text is laid out without complaint");
    // Seen on the device (2026-12-12): a frame centred on the page came out
    // above the middle of the tube. The tube runs 8 pins off the head's centre,
    // as Brother's table has it, so the strip sits 8 dots (0.56 mm) further down.
    const double shiftMm = 8 / 360.0 * 25.4;
    checkNear(tube.printableTopPt() / PtPerMm, (pageMm - 3.95) / 2 + shiftMm, 0.01,
              "tube: the printable strip starts 8 dots below the centred position");
    check(box.top >= (pageMm - 3.95) / 2 + shiftMm - 0.15
              && box.bottom <= (pageMm + 3.95) / 2 + shiftMm + 0.15,
          "tube: text stays inside the printable strip, 8 dots off the page centre");
    checkNear((box.top + box.bottom) / 2, pageMm / 2 + shiftMm, 0.15,
              "tube: its ink is centred on the tube, not on the head");
    Spec tapeL = tape;
    tapeL.text = QStringLiteral("L1");
    // Tape is off by the same 8 pins: a framed 12 mm label had about 1.2 mm of
    // margin below the frame and next to none above (2026-12-13).
    const double eightDots = 8 / 360.0 * 72.0;
    checkNear(tapeL.printableTopPt(), (tapeL.pagePt() - tapeL.printablePt()) / 2 + eightDots, 0.001,
              "shift: 6 mm tape on the 560-pin head starts 8 dots further down as well");
    for (const double width : {6.0, 9.0, 12.0, 18.0, 24.0, 36.0}) {
        Spec wide = tapeL;
        wide.tapeMm = width;
        checkNear(wide.printableTopPt(), (wide.pagePt() - wide.printablePt()) / 2 + eightDots, 0.001,
                  QStringLiteral("shift: %1 mm tape by 8 dots").arg(width));
        check(wide.printableTopPt() + wide.printablePt() <= wide.pagePt() + 0.001,
              QStringLiteral("shift: %1 mm - the strip stays on the page").arg(width));
        const InkBox ink = inkBox(wide, computeLayout(wide));
        checkNear((ink.top + ink.bottom) / 2,
                  (wide.pagePt() / 2 + eightDots) / PtPerMm, 0.2,
                  QStringLiteral("shift: %1 mm - the ink sits 8 dots below the page's middle").arg(width));
    }
    Spec narrow = tapeL;
    narrow.tapeMm = 3.5;
    check(narrow.printableTopPt() + narrow.printablePt() <= narrow.pagePt() + 0.001
              && narrow.printableTopPt() >= (narrow.pagePt() - narrow.printablePt()) / 2,
          "shift: on 3.5 mm tape only as far as the page reaches - nothing is cut off");
    Spec other = tapeL;
    other.model = QStringLiteral("PT-P710BT");
    other.tapeMm = 12.0;
    checkNear(other.printableTopPt(), (other.pagePt() - other.printablePt()) / 2, 0.001,
              "shift: another print head is left centered - nothing was measured there");

    // The printer's blank leader (about 23 mm) is part of the piece: the label
    // itself stays as short as on tape. Asked to, a single label is followed by
    // as much blank tube, which puts the text in the middle of the piece.
    check(l.lengthPt / PtPerMm < 20, "tube: a short text makes a short label");
    check(tubeTailPt({tube}) == 0, "tube: no blank tube after it unless asked for");
    Spec centred = tube;
    centred.tubeTail = true;
    checkNear(tubeTailPt({centred}), 23 * PtPerMm, 0.01, "tube: asked for, 23 mm of blank tube follow");
    Spec tapeTail = tapeL;
    tapeTail.tubeTail = true;
    Spec twice = centred;
    twice.copies = 2;
    Spec uncut = centred;
    uncut.autocut = false;
    check(tubeTailPt({tapeTail}) == 0 && tubeTailPt({centred, centred}) == 0
              && tubeTailPt({twice}) == 0 && tubeTailPt({uncut}) == 0,
          "tube: not on tape, in a run, for copies, or on a label that is not cut off");
    QTemporaryDir dir;
    check(writePdf(dir.filePath(QStringLiteral("t.pdf")), centred, l).heightPt
              == int(qRound(l.lengthPt + 23 * PtPerMm))
              && writePdf(dir.filePath(QStringLiteral("b.pdf")), tube, l).heightPt
                     == int(qRound(l.lengthPt)),
          "tube: the page sent is longer by that much, and only then");

    const QueueOptions queue = parseQueueOptions(QStringLiteral(
        "Resolution/Resolution: *360dpi 360x180dpi 360x720dpi\n"
        "AutoCut/Auto Cut: *True False\n"
        "AutoEject/Auto Eject: *True False\n"
        "HalfCut/Half Cut (Crack & Peel): *True False\n"));
    tube.resolution = QStringLiteral("360x720dpi");
    const QString a = lpArguments(tube, PageSize{16, 60}, QStringLiteral("q"), QStringLiteral("x.pdf"),
                                  1, 1, queue).join(QLatin1Char(' '));
    check(a.contains(QStringLiteral("PageSize=Custom.16x60")) && a.contains(QStringLiteral("HalfCut=False"))
              && !a.contains(QStringLiteral("Resolution")) && a.contains(QStringLiteral("AutoCut=False"))
              && a.contains(QStringLiteral("AutoEject=True")),
          "tube: sent tube-wide, without half cut, at the standard resolution; no cut "
          "between leader and label, one at the end");
    const QString run = lpArguments(tube, PageSize{16, 60}, QStringLiteral("q"), QStringLiteral("x.pdf"),
                                    1, 3, queue).join(QLatin1Char(' '));
    Spec each = tube;
    each.cutEvery = 1;
    const QString cutEach = lpArguments(each, PageSize{16, 60}, QStringLiteral("q"),
                                        QStringLiteral("x.pdf"), 1, 3, queue).join(QLatin1Char(' '));
    check(run.contains(QStringLiteral("AutoCut=False")) && cutEach.contains(QStringLiteral("AutoCut=True")),
          "tube: a run is cut as a run on tape is");
    tape.resolution = QStringLiteral("360x720dpi");
    const QString b = lpArguments(tape, PageSize{17, 60}, QStringLiteral("q"), QStringLiteral("x.pdf"),
                                  1, 1, queue).join(QLatin1Char(' '));
    check(b.contains(QStringLiteral("HalfCut=True")) && b.contains(QStringLiteral("Resolution=360x720dpi"))
              && b.contains(QStringLiteral("AutoCut=True")),
          "tube: tape keeps its half cut and its resolution");
}

void testTapeUse()
{
    // The figures the window shows beside Print. Tube: as seen on a PT-P950NW,
    // 2026-12-12 — 23 mm of leader on every job, part of the piece unless each
    // label is cut off.
    Spec tube;
    tube.model = QStringLiteral("PT-P950NW");
    tube.tapeMm = 5.8;
    tube.text = QStringLiteral("L1");
    Batch one = buildBatch(tube, DataSet(), RunOptions());
    TapeUse use = tapeUse(one);
    const double label = one.lengthPt() / PtPerMm;
    check(use.tube && use.labels == 1 && use.leaderKnown && use.leaderJoined,
          "tape use: one tube label keeps the leader on the piece");
    checkNear(use.totalMm(), 23 + label, 0.01, "tape use: leader and label");

    tube.tubeTail = true;
    use = tapeUse(buildBatch(tube, DataSet(), RunOptions()));
    checkNear(use.totalMm(), 23 + label + 23, 0.01, "tape use: and the blank tail, where asked for");
    tube.tubeTail = false;

    RunOptions three;
    three.count = 3;
    tube.text = QStringLiteral("L{n}");
    Batch run = buildBatch(tube, DataSet(), three);
    use = tapeUse(run);
    check(use.labels == 3 && use.leaderJoined, "tape use: a tube run is one strip behind one leader");
    checkNear(use.totalMm(), 23 + 3 * run.lengthPt() / PtPerMm, 0.01, "tape use: leader once, then the labels");
    tube.cutEvery = 1;
    use = tapeUse(buildBatch(tube, DataSet(), three));
    check(!use.leaderJoined, "tape use: cut after every label, the tube's leader is cut off as waste");
    checkNear(use.totalMm(), 23 + 3 * run.lengthPt() / PtPerMm, 0.01, "tape use: and costs the same tube");

    Spec tape;
    tape.model = QStringLiteral("PT-P950NW");
    tape.tapeMm = 12.0;
    tape.text = QStringLiteral("Fuse box");
    tape.copies = 2;
    const Batch copies = buildBatch(tape, DataSet(), RunOptions());
    use = tapeUse(copies);
    check(!use.tube && use.labels == 2 && !use.leaderKnown,
          "tape use: copies count as labels; the leader on tape is not pinned down");
    checkNear(use.totalMm(), 2 * copies.lengthPt() / PtPerMm, 0.01, "tape use: so the sum is the labels alone");
    check(tapeUse(Batch()).labels == 0 && tapeUse(Batch()).totalMm() == 0, "tape use: nothing for no label");
}

void testStripGeometry()
{
    // What the preview draws. The cases are the ones printed on the device.
    const auto count = [](const Strip &s, StripPart::Kind kind) {
        int n = 0;
        for (const StripPart &p : s.parts)
            n += p.kind == kind;
        return n;
    };
    const auto cuts = [](const Strip &s, bool half) {
        int n = 0;
        for (const StripCut &c : s.cuts)
            n += c.half == half;
        return n;
    };

    Spec tube;
    tube.model = QStringLiteral("PT-P950NW");
    tube.tapeMm = 5.8;
    tube.text = QStringLiteral("E3");
    Batch one = buildBatch(tube, DataSet(), RunOptions());
    Strip s = stripGeometry(one);
    const double label = one.lengthPt() / PtPerMm;
    check(s.tube && s.leaderKnown && !s.leaderWaste && s.parts.size() == 2
              && s.parts.at(0).kind == StripPart::Kind::Leader
              && s.parts.at(1).kind == StripPart::Kind::Label && s.parts.at(1).label == 0,
          "strip: one tube label - leader, then the label, joined");
    checkNear(s.parts.at(0).lengthMm, 23, 0.01, "strip: the tube's leader is 23 mm");
    checkNear(s.parts.at(1).startMm, 23, 0.01, "strip: the label starts where it ends");
    check(s.cuts.size() == 1 && !s.cuts.at(0).half, "strip: one cut, at the end");
    checkNear(s.cuts.at(0).atMm, 23 + label, 0.01, "strip: which is leader + label along");
    checkNear(s.totalMm, tapeUse(one).totalMm(), 0.01, "strip: as long as the tape use says");

    tube.tubeTail = true;
    Batch centred = buildBatch(tube, DataSet(), RunOptions());
    s = stripGeometry(centred);
    check(s.parts.size() == 3 && s.parts.at(2).kind == StripPart::Kind::Tail && s.cuts.size() == 1,
          "strip: centred on the piece - a blank tail, still one cut");
    checkNear(s.totalMm, 23 + label + 23, 0.01, "strip: 23 mm either side of the label");
    checkNear(s.totalMm, tapeUse(centred).totalMm(), 0.01, "strip: again what the tape use says");
    tube.tubeTail = false;

    RunOptions two;
    two.count = 2;
    tube.text = QStringLiteral("W{n}");
    Batch run = buildBatch(tube, DataSet(), two);
    s = stripGeometry(run);
    check(count(s, StripPart::Kind::Label) == 2 && !s.leaderWaste && cuts(s, false) == 1
              && cuts(s, true) == 0,
          "strip: a tube run - one leader, two labels back to back, cut once");
    tube.cutEvery = 1;
    run = buildBatch(tube, DataSet(), two);
    s = stripGeometry(run);
    check(s.leaderWaste && cuts(s, false) == 3 && cuts(s, true) == 0,
          "strip: tube, cut after every label - the leader cut off, then each label");
    checkNear(s.cuts.at(0).atMm, 23, 0.01, "strip: the first cut is the leader's");
    checkNear(s.totalMm, tapeUse(run).totalMm(), 0.01, "strip: the same tube either way");

    Spec tape;
    tape.model = QStringLiteral("PT-P950NW");
    tape.tapeMm = 12.0;
    tape.text = QStringLiteral("L{n}");
    RunOptions three;
    three.count = 3;
    s = stripGeometry(buildBatch(tape, DataSet(), three));
    check(!s.tube && !s.leaderKnown && count(s, StripPart::Kind::Label) == 3
              && cuts(s, true) == 3 && cuts(s, false) == 1,
          "strip: a tape run with half cut - scored after the leader and between labels, cut once");
    tape.halfCut = false;
    s = stripGeometry(buildBatch(tape, DataSet(), three));
    check(cuts(s, true) == 0 && cuts(s, false) == 1, "strip: without half cut, one unmarked piece");
    tape.halfCut = true;
    tape.cutEvery = 1;
    s = stripGeometry(buildBatch(tape, DataSet(), three));
    check(cuts(s, false) == 3 && cuts(s, true) == 1,
          "strip: tape cut after every label - three cuts, the leader behind a half cut");
    tape.cutEvery = 0;
    tape.autocut = false;
    s = stripGeometry(buildBatch(tape, DataSet(), three));
    check(!s.cutAtEnd && cuts(s, false) == 0, "strip: not cut at all, the end stays in the printer");
    tape.autocut = true;
    tape.text = QStringLiteral("Fuse box");
    tape.copies = 2;
    s = stripGeometry(buildBatch(tape, DataSet(), RunOptions()));
    check(count(s, StripPart::Kind::Label) == 2 && s.parts.at(1).label == 0 && s.parts.at(2).label == 0,
          "strip: two copies are two labels showing the same one");
    check(stripGeometry(Batch()).parts.isEmpty(), "strip: nothing for no label");
}

void testStartWithPrinterOff()
{
    // A network printer that is switched off (they power down by themselves)
    // must not hold anything up: seen 2026-12-13, the window took half a
    // minute to appear and the desktop called it unresponsive. The queue names
    // the model; the printer is only asked where the queue cannot say.
    const bool testMode = QStandardPaths::isTestModeEnabled();
    QStandardPaths::setTestModeEnabled(true);          // no configuration file of this machine's
    const QByteArray printerBefore = qgetenv("PTOUCH_PRINTER");
    const QByteArray deviceBefore = qgetenv("PTOUCH_DEVICE");
    qputenv("PTOUCH_PRINTER", "queue-of-a-printer-that-is-off");
    qunsetenv("PTOUCH_DEVICE");
    setCommandRunner([](const QString &program, const QStringList &args, int *code) {
        if (code)
            *code = 0;
        // 192.0.2.1 is reserved for documentation: nothing answers there.
        if (program == QStringLiteral("lpstat") && args.contains(QStringLiteral("-v")))
            return QStringLiteral("device for queue-of-a-printer-that-is-off: socket://192.0.2.1:9100\n");
        if (program == QStringLiteral("lpoptions"))
            return QStringLiteral("copies=1 printer-make-and-model='Brother PT-P950NW Foomatic/ptouch-pt' "
                                  "printer-state=3\n");
        return QString();
    });
    QElapsedTimer timer;
    timer.start();
    const Config c = Config::load();
    const qint64 took = timer.elapsed();
    setCommandRunner({});
    check(c.device == QStringLiteral("snmp://192.0.2.1") && c.model == QStringLiteral("PT-P950NW"),
          "printer off: the queue alone says it is a PT-P950NW on the network");
    check(took < 700, QStringLiteral("printer off: and that without waiting for the printer (%1 ms)").arg(took));
    if (printerBefore.isNull()) qunsetenv("PTOUCH_PRINTER"); else qputenv("PTOUCH_PRINTER", printerBefore);
    if (!deviceBefore.isNull()) qputenv("PTOUCH_DEVICE", deviceBefore);
    QStandardPaths::setTestModeEnabled(testMode);

    SetupState off;
    off.link = Link::Network;
    off.haveLp = off.haveDriver = true;
    off.queuePresent = true;
    off.devicePresent = off.deviceAccessible = false;
    check(!off.ready() && off.installed(),
          "printer off: not ready to print, but set up - no reason to open the setup dialog");
    off.queuePresent = false;
    check(!off.installed(), "printer off: a missing queue still is one");
    SetupState usb;
    usb.link = Link::Usb;
    usb.haveLp = usb.haveDriver = true;
    usb.queuePresent = true;
    check(!usb.installed(), "printer off: over USB a missing device node stays a setup matter");
}

void testResolutionForLaminatedOnly()
{
    // Brother: "High-resolution printing and draft printing are supported for
    // Laminated tape only."
    check(otherResolutionsFor(MediaLaminated), "resolution: laminated tape may have the others");
    check(!otherResolutionsFor(0x03) && !otherResolutionsFor(0x04) && !otherResolutionsFor(0x14)
              && !otherResolutionsFor(0x15) && !otherResolutionsFor(MediaTube2to1)
              && !otherResolutionsFor(MediaTube3to1),
          "resolution: non-laminated, fabric, flexible, satin and tubes may not");
    check(otherResolutionsFor(0), "resolution: a medium nobody named is left to the caller");
}

void testFrameKeepsClearOfTheCut()
{
    // The frame's end lines stand a millimeter in from the label's ends: the
    // cut lands there, and not to a tenth of a millimeter.
    for (const double width : {5.8, 12.0}) {
        Spec framed;
        framed.model = QStringLiteral("PT-P950NW");
        framed.tapeMm = width;
        framed.text = QStringLiteral("F2");
        framed.frame = true;
        const Layout l = computeLayout(framed);
        const InkBox box = inkBox(framed, l);
        const double lengthMm = l.lengthPt / PtPerMm;
        checkNear(box.left, FrameEndMm, 0.12, QStringLiteral("%1 mm framed: the frame starts 1 mm in").arg(width));
        checkNear(lengthMm - box.right, FrameEndMm, 0.12,
                  QStringLiteral("%1 mm framed: and ends 1 mm before the cut").arg(width));
        // No margin asked for: the text still stays inside the frame.
        Spec tight = framed;
        tight.marginMm = 0;
        const Layout lt = computeLayout(tight);
        check(lt.lengthPt >= lt.textWidth + 2 * FrameEndSpacePt - 0.5,
              QStringLiteral("%1 mm framed, no margin asked for: room for the frame's ends all the same")
                  .arg(width));
    }
}

void testArtwork()
{
    // A barcode has to be sized by module width, not by available space: below
    // roughly a quarter millimetre per bar no scanner reads it.
    Spec bc;
    bc.tapeMm = 12.0;
    bc.text = QStringLiteral("Stock");
    bc.codeType = CodeType::Code128;
    bc.codeData = QStringLiteral("ABC-12345");
    const Layout lbc = computeLayout(bc);
    check(!lbc.artwork.isNull(), "barcode is rendered");
    const double moduleMm = lbc.artworkWidth / std::max(1, lbc.artwork.width()) / PtPerMm;
    checkNear(moduleMm, 0.28, 0.05, "barcode modules are wide enough to scan");
    check(lbc.lengthPt > bc.marginMm * 2 * PtPerMm + lbc.artworkWidth,
          "label grew to hold barcode and text");

    // Code 128 set B is ASCII only; anything else has to be refused rather than
    // silently mangled.
    QString error;
    check(renderCode(CodeType::Code128, QStringLiteral("Grüße"), &error).isNull()
              && !error.isEmpty(), "non-ASCII is rejected for Code 128");

    if (qrAvailable()) {
        Spec qr;
        qr.tapeMm = 24.0;
        qr.codeType = CodeType::Qr;
        qr.codeData = QStringLiteral("https://example.org");
        const Layout lqr = computeLayout(qr);
        check(!lqr.artwork.isNull(), "QR code is rendered");
        check(lqr.artwork.width() == lqr.artwork.height(), "QR code is square");
        checkNear(lqr.artworkWidth, qr.printablePt(), 1.0, "QR code fills the tape height");
    } else {
        std::printf("skipped: built without libqrencode\n");
    }
}

void testStatusDecoding()
{
    QByteArray frame(StatusLength, '\0');
    frame[10] = 12;      // tape width
    frame[11] = 0x01;    // laminated
    Status s = decodeStatus(frame);
    check(s.ok, "clean status counts as ready");
    check(s.tapeMm == 12, "tape width is read from byte 10");
    check(s.mediaType == QStringLiteral("laminated"), "media type is recognised");

    frame[8] = 0x01;     // no tape
    s = decodeStatus(frame);
    check(!s.ok, "an error bit invalidates the status");
    check(s.errors.contains(QStringLiteral("no tape inserted")), "error text recognised");

    s = decodeStatus(QByteArray(8, '\0'));
    check(!s.error.isEmpty(), "a short reply is rejected");
}

// A network printer is only done when its own status says so.
void testPrintWatch()
{
    using State = PrintWatch::State;
    Status idle;
    idle.ok = true;
    Status busy = idle;
    busy.phase = 1;
    Status silent;
    silent.error = QStringLiteral("does not answer");
    Status jammed = busy;
    jammed.statusType = 2;
    jammed.errors << QStringLiteral("cutter jam");

    {
        PrintWatch w(30000);
        check(w.feed(busy, 0) == State::Waiting, "a printing machine is waited for");
        check(w.feed(busy, 500) == State::Waiting, "… for as long as it prints");
        check(w.feed(idle, 1000) == State::Waiting, "one idle reading is not the end yet");
        check(w.feed(idle, 1500) == State::Done, "two in a row are");
    }
    {
        // Idle, printing again, idle: a pause between two labels of a run.
        PrintWatch w(30000);
        w.feed(busy, 0);
        w.feed(idle, 500);
        check(w.feed(busy, 1000) == State::Waiting, "a pause between labels is not the end");
        w.feed(idle, 1500);
        check(w.feed(idle, 2000) == State::Done, "the run ends after the last label");
    }
    {
        // The job can be delivered before the machine has started on it.
        PrintWatch w(30000, 2500);
        check(w.feed(idle, 0) == State::Waiting, "an idle printer may not have started yet");
        check(w.feed(idle, 2000) == State::Waiting, "it gets time to start");
        check(w.feed(idle, 2500) == State::Done, "a printer that stays idle is done");
    }
    {
        PrintWatch w(30000);
        w.feed(busy, 0);
        check(w.feed(jammed, 500) == State::Failed, "an error during the print fails the job");
        check(w.message().contains(QStringLiteral("cutter jam")), "and names the error");
    }
    {
        PrintWatch w(30000);
        w.feed(busy, 0);
        check(w.feed(silent, 500) == State::Waiting, "one lost reply is tolerated");
        check(w.feed(busy, 1000) == State::Waiting, "and forgotten when the next arrives");
        w.feed(silent, 1500);
        w.feed(silent, 2000);
        check(w.feed(silent, 2500) == State::GaveUp, "a printer gone silent is given up on");
    }
    {
        PrintWatch w(3000);
        w.feed(busy, 0);
        check(w.feed(busy, 2999) == State::Waiting, "printing within the time limit");
        check(w.feed(busy, 3000) == State::GaveUp, "printing past it is given up on");
        check(!w.message().isEmpty(), "with a reason");
    }
    check(printWatchTimeoutMs(50.0) < printWatchTimeoutMs(2000.0), "long runs get more time");
}


// Cancelling: possible while CUPS holds the job, not once the printer has it.
// The commands are played by a stand-in — no job reaches any queue from here.
void testCancel()
{
    QStringList calls;
    bool queued = true;
    setCommandRunner([&](const QString &program, const QStringList &args, int *) {
        calls << program;
        if (program == QStringLiteral("lp"))
            return QStringLiteral("request id is no-such-queue-41 (1 file(s))\n");
        if (program == QStringLiteral("lpstat") && args.contains(QStringLiteral("-o")))
            return queued ? QStringLiteral("no-such-queue-41 someone 1024\n") : QString();
        if (program == QStringLiteral("cancel") && args.value(0) == QStringLiteral("no-such-queue-41"))
            queued = false;
        return QString();
    });
    Spec spec;
    spec.text = QStringLiteral("x");
    spec.autoSize = false;
    spec.sizePt = 8;
    const Layout layout = computeLayout(spec);

    {
        PrintJob job;
        QStringList messages;
        bool finished = false, ok = false;
        QString last;
        QObject::connect(&job, &PrintJob::progress, [&](const QString &m) { messages << m; });
        QObject::connect(&job, &PrintJob::finished, [&](bool o, const QString &m) {
            finished = true; ok = o; last = m;
        });
        job.start(spec, layout, QStringLiteral("no-such-queue"));
        check(job.running() && calls.contains(QStringLiteral("lp")), "the job is handed over");
        check(job.cancel(), "a job still in the queue can be cancelled");
        check(calls.contains(QStringLiteral("cancel")) && !queued, "the queue is told to drop it");
        check(finished && ok && last.contains(QStringLiteral("Canceled")) && !job.running(),
              "and the job ends as cancelled");
        check(!job.cancel(), "a job that has ended cannot be cancelled again");
    }
    {
        // The queue has let go: the data is with the printer.
        queued = false;
        calls.clear();
        PrintJob job;
        QStringList messages;
        QObject::connect(&job, &PrintJob::progress, [&](const QString &m) { messages << m; });
        job.start(spec, layout, QStringLiteral("no-such-queue"));
        check(!job.cancel() && !calls.contains(QStringLiteral("cancel")),
              "a job that has left the queue is not cancelled");
        check(messages.value(messages.size() - 1).contains(QStringLiteral("Too late")),
              "and the reason is given");
        check(job.running(), "it runs its course instead");
    }
    {
        // A queue that refuses: say so, keep following the job.
        queued = true;
        setCommandRunner([&](const QString &program, const QStringList &args, int *) {
            if (program == QStringLiteral("lp"))
                return QStringLiteral("request id is no-such-queue-42 (1 file(s))\n");
            if (program == QStringLiteral("lpstat") && args.contains(QStringLiteral("-o")))
                return QStringLiteral("no-such-queue-42 someone 1024\n");
            if (program == QStringLiteral("cancel"))
                return QStringLiteral("cancel: not permitted\n");
            return QString();
        });
        PrintJob job;
        QStringList messages;
        QObject::connect(&job, &PrintJob::progress, [&](const QString &m) { messages << m; });
        job.start(spec, layout, QStringLiteral("no-such-queue"));
        check(!job.cancel() && job.running()
                  && messages.value(messages.size() - 1).contains(QStringLiteral("not permitted")),
              "a refusal by the queue is passed on and the job stays");
    }
    setCommandRunner({});
    qunsetenv("PTOUCH_EXPERIMENTAL");
}


// What `lpoptions -l` says about the PT-P950NW queue, and about a PT-P710BT.
const char *const P950Options =
    "PageSize/Page Size: Custom.WIDTHxHEIGHT hs-6 tz-24 *tz-36\n"
    "Resolution/Resolution: *360dpi 360x180dpi 360x720dpi\n"
    "MirrorPrint/Mirror Print: True *False\n"
    "AutoCut/Auto Cut: *True False\n"
    "AutoEject/Auto Eject: *True False\n"
    "CutLabel/Cut every: *0 1 2 3 4 5 6 7 8 9 10\n"
    "ExtraMargin/Extra Margin: *0mm 1mm 2mm\n"
    "HalfCut/Half Cut (Crack & Peel): *True False\n";
const char *const P710Options =
    "PageSize/Page Size: Custom.WIDTHxHEIGHT *tz-24\n"
    "MirrorPrint/Mirror Print: True *False\n"
    "AutoCut/Auto Cut: *True False\n"
    "AutoEject/Auto Eject: *True False\n"
    "ExtraMargin/Extra Margin: *0mm 1mm 2mm\n";

void testQueueOptions()
{
    const QueueOptions big = parseQueueOptions(QString::fromLatin1(P950Options));

    // Chain printing and cut every N misprinted on the device: without the
    // switch they are out of reach. The resolution is not held back.
    qunsetenv("PTOUCH_EXPERIMENTAL");
    {
        Spec held;
        held.model = QStringLiteral("PT-P950NW");
        held.chain = true;
        held.cutEvery = 2;
        held.resolution = QStringLiteral("360x720dpi");
        const QString a = lpArguments(held, PageSize{34, 100}, QStringLiteral("q"),
                                      QStringLiteral("x.pdf"), 1, 5, big).join(QLatin1Char(' '));
        check(big.maxCutEvery() == 0 && planJobParts(5, held, big).size() == 1,
              "switched off: a run is not split");
        check(a.contains(QStringLiteral("AutoEject=True")) && a.contains(QStringLiteral("CutLabel=0")),
              "switched off: no chain printing and no counter reach lp");
        check(a.contains(QStringLiteral("Resolution=360x720dpi")),
              "a PT-P950NW gets the resolution it was asked for");
    }
    qputenv("PTOUCH_EXPERIMENTAL", "1");
    check(big.has(QStringLiteral("HalfCut")) && big.defaults.value(QStringLiteral("HalfCut")) == QStringLiteral("True"),
          "queue options: half cut is found, a description with a colon-free bracket aside");
    check(big.resolutions() == QStringList({QStringLiteral("360dpi"), QStringLiteral("360x180dpi"),
                                            QStringLiteral("360x720dpi")})
              && big.defaults.value(QStringLiteral("Resolution")) == QStringLiteral("360dpi"),
          "queue options: resolutions in the queue's order, default without its star");
    check(big.maxCutLabel() == 10 && big.maxCutEvery() == 9,
          "queue options: the counter reaches 10, a run can be cut every 9 at most");
    const QueueOptions small = parseQueueOptions(QString::fromLatin1(P710Options));
    check(!small.has(QStringLiteral("HalfCut")) && small.maxCutEvery() == 0
              && small.resolutions().isEmpty(),
          "queue options: a PT-P710BT has none of the three");
    check(parseQueueOptions(QStringLiteral("lpoptions: Unable to get PPD file for x: Not found\n"))
              .choices.isEmpty(),
          "queue options: an error message is not an option");

    check(big.resolution(QStringLiteral("high")) == QStringLiteral("360x720dpi")
              && big.resolution(QStringLiteral("Draft")) == QStringLiteral("360x180dpi")
              && big.resolution(QStringLiteral("standard")) == QStringLiteral("360dpi")
              && big.resolution(QStringLiteral("360x720dpi")) == QStringLiteral("360x720dpi"),
          "queue options: high, draft and standard find the queue's own names");
    check(big.resolution(QStringLiteral("1200dpi")).isEmpty()
              && small.resolution(QStringLiteral("high")).isEmpty(),
          "queue options: a resolution the queue lacks resolves to nothing");

    Spec spec;
    spec.model = QStringLiteral("PT-P950NW");
    const PageSize page{34, 100};
    const auto args = [&](const Spec &s, int copies, int pages, const QueueOptions &q) {
        return lpArguments(s, page, QStringLiteral("q"), QStringLiteral("x.pdf"), copies, pages, q)
            .join(QLatin1Char(' '));
    };
    QString a = args(spec, 1, 1, big);
    check(a.contains(QStringLiteral("AutoCut=True")) && a.contains(QStringLiteral("AutoEject=True"))
              && a.contains(QStringLiteral("CutLabel=1")) && a.contains(QStringLiteral("HalfCut=True"))
              && !a.contains(QStringLiteral("Resolution")) && a.endsWith(QStringLiteral("x.pdf")),
          "lp: one label is cut off - count 1, as Brother has it - half cut said outright, "
          "resolution left to the queue");
    a = args(spec, 1, 5, big);
    check(a.contains(QStringLiteral("AutoCut=False")) && a.contains(QStringLiteral("AutoEject=True"))
              && a.contains(QStringLiteral("CutLabel=0")),
          "lp: a run is one strip, cut at its end; no count where nothing is cut between");
    spec.cutEvery = 1;
    a = args(spec, 1, 5, big);
    // Brother, ESC i A: "default is 1 (cut each label); 00h: label will not be
    // cut". Printed both ways on 12 mm tape (2026-12-10 with 0, 2026-12-15
    // with 1): leader, half cut, label, full cut, label - the same.
    check(a.contains(QStringLiteral("AutoCut=True")) && a.contains(QStringLiteral("CutLabel=1")),
          "lp: cut after every label is the count 1");
    {
        Spec tubeRun = spec;
        tubeRun.tapeMm = 5.8;
        const QString t = args(tubeRun, 1, 5, big);
        check(t.contains(QStringLiteral("AutoCut=True")) && t.contains(QStringLiteral("CutLabel=0")),
              "lp: a tube cut after every label keeps the count it was printed with");
    }

    // Cut every N: chained parts of N labels, never the printer's count over the
    // whole run — it takes the leader for a label and came out as 1 / 2+3 / 4.
    spec.cutEvery = 2;
    QList<JobPart> parts = planJobParts(5, spec, big);
    check(parts.size() == 3 && parts.at(0).first == 0 && parts.at(0).count == 2
              && parts.at(1).first == 2 && parts.at(1).count == 2
              && parts.at(2).first == 4 && parts.at(2).count == 1,
          "parts: five labels cut every two go out as 2 + 2 + 1");
    check(parts.at(0).cutLabel == 3 && parts.at(1).cutLabel == 2,
          "parts: the first counts the leader as well, the others only their labels");
    check(parts.at(0).chain && parts.at(1).chain && !parts.at(2).chain,
          "parts: all but the last are chained to the next");
    a = lpArguments(spec, page, QStringLiteral("q"), QStringLiteral("x.pdf"), 1, 2, big, &parts[0])
            .join(QLatin1Char(' '));
    check(a.contains(QStringLiteral("AutoCut=True")) && a.contains(QStringLiteral("CutLabel=3"))
              && a.contains(QStringLiteral("AutoEject=False")),
          "lp: the first part cuts at its end and waits for the next");
    a = lpArguments(spec, page, QStringLiteral("q"), QStringLiteral("x.pdf"), 1, 1, big, &parts[2])
            .join(QLatin1Char(' '));
    check(a.contains(QStringLiteral("AutoEject=True")) && a.contains(QStringLiteral("CutLabel=2")),
          "lp: the last part is fed and cut");
    spec.chain = true;
    check(lpArguments(spec, page, QStringLiteral("q"), QStringLiteral("x.pdf"), 1, 1, big, &parts[2])
              .join(QLatin1Char(' ')).contains(QStringLiteral("AutoEject=False")),
          "lp: unless chain printing was asked for, then the run's end waits too");
    spec.chain = false;
    parts = planJobParts(2, spec, big);
    check(parts.size() == 1 && !parts.at(0).split, "parts: a run no longer than N is one job");
    a = args(spec, 1, 2, big);
    check(a.contains(QStringLiteral("AutoCut=False")) && a.contains(QStringLiteral("CutLabel=0")),
          "lp: and that job is one strip, the printer's counter left alone");
    spec.cutEvery = 50;
    check(planJobParts(60, spec, big).at(1).cutLabel == 9,
          "parts: no more per part than the queue can count");
    check(planJobParts(60, spec, small).size() == 1
              && !args(spec, 1, 60, small).contains(QStringLiteral("CutLabel"))
              && !args(spec, 1, 60, small).contains(QStringLiteral("HalfCut")),
          "parts: a queue without the options gets one job and none of them");
    spec.autocut = false;
    spec.cutEvery = 2;
    check(planJobParts(5, spec, big).size() == 1, "parts: no cutting, no splitting");
    spec.autocut = true;
    spec.cutEvery = 0;
    spec.halfCut = false;
    spec.chain = true;
    spec.resolution = QStringLiteral("360x720dpi");
    a = args(spec, 1, 2, big);
    check(a.contains(QStringLiteral("HalfCut=False")) && a.contains(QStringLiteral("AutoEject=False")),
          "lp: half cut off and chain printing on request");
    check(a.contains(QStringLiteral("Resolution=360x720dpi")),
          "lp: high resolution on request");
    spec.resolution = QStringLiteral("1200dpi");
    check(!args(spec, 1, 1, big).contains(QStringLiteral("Resolution")),
          "lp: a resolution the queue does not have is not sent");
    spec.chain = false;
    spec.autocut = false;
    a = args(spec, 1, 2, big);
    check(a.contains(QStringLiteral("AutoCut=False")) && a.contains(QStringLiteral("AutoEject=False")),
          "lp: no cut at all");

    // The same through the queue, played by a stand-in: no job is sent.
    QStringList lpCalls;
    int next = 50;
    setCommandRunner([&](const QString &program, const QStringList &args, int *) {
        if (program == QStringLiteral("lpoptions"))
            return QString::fromLatin1(P950Options);
        if (program == QStringLiteral("lp")) {
            lpCalls << args.join(QLatin1Char(' '));
            return QStringLiteral("request id is no-such-queue-%1 (1 file(s))\n").arg(next++);
        }
        return QString();   // lpstat: nothing queued any more
    });
    Spec small8;
    small8.autoSize = false;
    small8.sizePt = 8;
    small8.cutEvery = 2;
    QList<Spec> specs;
    QList<Layout> layouts;
    for (int i = 0; i < 5; ++i) {
        Spec one = small8;
        one.text = QString::number(i + 1);
        specs << one;
        layouts << computeLayout(one);
    }
    const PrintResult r = printAndWait(specs, layouts, QStringLiteral("no-such-queue"));
    check(r.ok && r.message.contains(QStringLiteral("5 labels")),
          "split run: all its labels are reported");
    check(lpCalls.size() == 3 && lpCalls.value(0).contains(QStringLiteral("CutLabel=3"))
              && lpCalls.value(0).contains(QStringLiteral("AutoEject=False"))
              && lpCalls.value(1).contains(QStringLiteral("CutLabel=2"))
              && lpCalls.value(1).contains(QStringLiteral("AutoEject=False"))
              && lpCalls.value(2).contains(QStringLiteral("AutoEject=True")),
          "split run: three chained jobs, in order");

    // Copies of one label are labels too.
    lpCalls.clear();
    small8.copies = 4;
    const PrintResult c = printAndWait(small8, computeLayout(small8), QStringLiteral("no-such-queue"));
    check(c.ok && c.message.contains(QStringLiteral("4 labels")) && lpCalls.size() == 2
              && lpCalls.value(0).contains(QStringLiteral("-n 1 ")),
          "split run: four copies cut every two are two jobs of two pages");
    setCommandRunner({});
    qunsetenv("PTOUCH_EXPERIMENTAL");
}


// Request and replies as they went over the wire to a PT-P950NW with 36 mm tape.
void testSnmp()
{
    const QString statusOid = QStringLiteral("1.3.6.1.4.1.2435.3.3.9.1.6.1.0");
    const QByteArray request = snmp::encodeGetRequest(statusOid, 0x12345678);
    check(request.toHex() == "302f02010004067075626c6963a02202041234567802010002010030143012"
                             "060e2b060104019303030309010601000500",
          "SNMP GET request is encoded byte for byte");
    check(snmp::encodeGetRequest(QStringLiteral("not.an.oid"), 1).isEmpty(),
          "an invalid OID is refused");

    const QByteArray statusReply = QByteArray::fromHex(
        "304f02010004067075626c6963a24202041234567802010002010030343032060e2b06010401"
        "93030303090106010004208020423070300400000024010000000000000000000000000108"
        "000000000000");
    snmp::Reply r = snmp::decodeResponse(statusReply);
    check(r.ok && r.requestId == 0x12345678, "SNMP reply decoded, request id recovered");
    check(r.tag == snmp::TagOctetString && r.value.size() == StatusLength,
          "the status value is the 32 byte block");
    const Status s = decodeStatus(r.value);
    check(s.ok && s.tapeMm == 36, "status over SNMP: ready, 36 mm tape");

    // noSuchName — what any device other than a P-touch says to the status OID.
    r = snmp::decodeResponse(QByteArray::fromHex(
        "302c02010004067075626c6963a21f0204123456780201020201013011300f060b2b0601040193"
        "03090909000500"));
    check(!r.ok && !r.error.isEmpty() && r.requestId == 0x12345678,
          "an SNMP error status is reported, not mistaken for a value");

    check(!snmp::decodeResponse(statusReply.left(40)).ok, "a truncated reply is rejected");
    check(!snmp::decodeResponse(QByteArray("garbage")).ok, "garbage is rejected");
}

void testNetworkDevice()
{
    check(isNetworkDevice(QStringLiteral("snmp://192.168.1.50")), "snmp://host is a network device");
    check(!isNetworkDevice(QStringLiteral("/dev/rfcomm0")), "a device node is not");
    check(!isNetworkDevice(QStringLiteral("snmp://")), "a scheme without a host is not");
    check(networkHost(networkDevice(QStringLiteral("labels.lan"))) == QStringLiteral("labels.lan"),
          "host survives the round trip");
    check(networkHost(QStringLiteral("/dev/usb/lp0")).isEmpty(), "a device node has no host");

    // What a CUPS queue prints to decides whether the printer is on the network.
    check(hostFromDeviceUri(QStringLiteral("socket://192.168.1.50:9100")) == QStringLiteral("192.168.1.50"),
          "host taken from a socket:// queue");
    check(hostFromDeviceUri(QStringLiteral("lpd://labels.lan/queue\n")) == QStringLiteral("labels.lan"),
          "host taken from an lpd:// queue");
    check(hostFromDeviceUri(QStringLiteral("usb://Brother/PT-P710BT?serial=1")).isEmpty(),
          "a USB queue has no host");
    check(hostFromDeviceUri(QStringLiteral("rfcomm:/dev/rfcomm0")).isEmpty(),
          "neither has the Bluetooth backend");

    // A printer that is switched off cannot name itself; its queue still does.
    check(modelFromQueueOptions(QStringLiteral(
              "copies=1 device-uri=socket://192.168.1.50:9100 "
              "printer-make-and-model='Brother PT-P950NW Foomatic/ptouch-pt (recommended)' "
              "printer-type=2101380")) == QStringLiteral("PT-P950NW"),
          "model taken from the queue's make-and-model");
    check(modelFromQueueOptions(QStringLiteral(
              "printer-make-and-model='HP LaserJet 500 color M551 Postscript'")).isEmpty(),
          "another make of printer has no P-touch model");
    check(modelFromQueueOptions(QStringLiteral("copies=1 finishings=3")).isEmpty(),
          "neither has a queue without the entry");
}

void testWideHeadModels()
{
    // The PT-P900 series has a 560 dot head at 360 dpi, the only one that reaches
    // across a 36 mm tape. Without the model a 128 dot head is assumed and the
    // page is clamped to 18 mm.
    for (const QString &name : {QStringLiteral("PT-P900W"), QStringLiteral("PT-P950NW"),
                                QStringLiteral("PT-P910BT")}) {
        const PrinterModel *m = modelFor(name);
        check(m && m->headDots == 560 && m->dpi == 360,
              QStringLiteral("%1 is known with its 560 dot head").arg(name));
    }
    Spec spec;
    spec.tapeMm = 36.0;
    spec.model = QStringLiteral("PT-P950NW");
    checkNear(spec.pagePt(), 102.0, 0.01, "PT-P950NW prints a 36 mm tape on a 102 pt page");
    checkNear(spec.printablePt(), 454 / 360.0 * 72.0, 0.01, "and reaches 454 dots of it");
}

void testCutterFeed()
{
    qunsetenv("PTOUCH_CUTTER_FEED_MM");
    check(cutterFeedMm(QStringLiteral("PT-P710BT")) == 5, "5 mm cutter feed by default");
    check(cutterFeedMm(QString()) == 5, "and for an unknown model");
    check(cutterFeedMm(QStringLiteral("PT-P950NW")) == 0, "none for the PT-P900 series");
    qputenv("PTOUCH_CUTTER_FEED_MM", "0");
    check(cutterFeedMm(QStringLiteral("PT-P710BT")) == 0, "the environment can switch it off");
    qputenv("PTOUCH_CUTTER_FEED_MM", "3");
    check(cutterFeedMm(QStringLiteral("PT-P950NW")) == 3, "or on");
    qputenv("PTOUCH_CUTTER_FEED_MM", "99");
    check(cutterFeedMm(QString()) == 5, "a value the driver does not offer is ignored");
    qputenv("PTOUCH_CUTTER_FEED_MM", "abc");
    check(cutterFeedMm(QString()) == 5, "and so is one that is not a number");
    qunsetenv("PTOUCH_CUTTER_FEED_MM");
}

void testTemplates()
{
    const QDateTime now(QDate(2026, 11, 10), QTime(9, 5, 7));
    const Row row{{QStringLiteral("name"), QStringLiteral("Switch A")},
                  {QStringLiteral("Asset ID"), QStringLiteral("NR-7")}};
    const auto fill = [&](const char *text, QStringList *unknown = nullptr) {
        return expandTemplate(QString::fromUtf8(text), row, 7, now, unknown);
    };
    check(fill("Rack {n}") == QStringLiteral("Rack 7"), "{n} is the counter");
    check(fill("{n:03}") == QStringLiteral("007"), "padded with zeros to a width");
    check(fill("{n:3}|") == QStringLiteral("  7|"), "or with blanks");
    check(fill("{date}") == QStringLiteral("2026-11-10"), "{date} is ISO by default");
    check(fill("{date:%d.%m.%Y}") == QStringLiteral("10.11.2026"), "strftime formats work");
    check(fill("{date:yyyy/MM}") == QStringLiteral("2026/11"), "and so do Qt formats");
    check(fill("{time}") == QStringLiteral("09:05"), "{time} is hours and minutes");
    check(fill("{time:%H:%M:%S}") == QStringLiteral("09:05:07"), "seconds on request");
    check(fill("{name} / {Asset ID}") == QStringLiteral("Switch A / NR-7"),
          "columns are filled by name, blanks in the name included");
    check(fill("{NAME} {asset id}") == QStringLiteral("Switch A NR-7"), "whatever the case");
    check(fill("{{n}} {n}") == QStringLiteral("{n} 7"), "doubled braces are literal");
    check(fill("a { b } c {") == QStringLiteral("a { b } c {"), "stray braces survive");

    QStringList unknown;
    check(fill("{nmae} {n}", &unknown) == QStringLiteral("{nmae} 7"),
          "an unknown field stays as written");
    check(unknown == QStringList{QStringLiteral("nmae")}, "and is reported");

    const Row shadow{{QStringLiteral("n"), QStringLiteral("column")},
                     {QStringLiteral("date"), QStringLiteral("someday")}};
    check(expandTemplate(QStringLiteral("{n} {date}"), shadow, 7, now) == QStringLiteral("column someday"),
          "a column wins over a built-in of the same name");
}

void testDataParsing()
{
    const DataSet csv = parseData(QByteArrayLiteral(
        "\xEF\xBB\xBFname,asset id,room\r\n"
        "Switch A,NR-0007,\"Rack 2, U14\"\r\n"
        "\r\n"
        "AP,NR-9,\"He said \"\"hi\"\"\nsecond line\"\n"));
    check(csv.error.isEmpty(), "CSV is read");
    check(csv.fields == QStringList({QStringLiteral("name"), QStringLiteral("asset id"),
                                     QStringLiteral("room")}),
          "the header names the fields, byte order mark aside");
    check(csv.rows.size() == 2, "blank lines are no labels");
    check(csv.rows.value(0).value(QStringLiteral("room")) == QStringLiteral("Rack 2, U14"),
          "quoted cells keep their commas");
    check(csv.rows.value(1).value(QStringLiteral("room")) == QStringLiteral("He said \"hi\"\nsecond line"),
          "and their quotes and line breaks");

    const DataSet semicolon = parseData(QByteArrayLiteral("a;b\n1,5;2\n"));
    check(semicolon.rows.value(0).value(QStringLiteral("a")) == QStringLiteral("1,5"),
          "semicolon-separated files are recognised");
    const DataSet tabs = parseData(QByteArrayLiteral("a\tb\nx\ty\n"));
    check(tabs.rows.value(0).value(QStringLiteral("b")) == QStringLiteral("y"), "so are tabs");
    check(!parseData(QByteArrayLiteral("a,b\n")).error.isEmpty(), "a header alone is an error");
    check(!parseData(QByteArray()).error.isEmpty(), "and so is nothing at all");

    const DataSet array = parseData(QByteArrayLiteral(
        "[{\"name\":\"alpha\",\"port\":1},{\"name\":\"beta\",\"port\":2.5,\"up\":true}]"));
    check(array.rows.size() == 2, "a JSON array gives one label per object");
    check(array.rows.value(0).value(QStringLiteral("port")) == QStringLiteral("1"),
          "whole numbers stay whole");
    check(array.rows.value(1).value(QStringLiteral("port")) == QStringLiteral("2.5")
              && array.rows.value(1).value(QStringLiteral("up")) == QStringLiteral("true"),
          "fractions and booleans are written out");
    const DataSet lines = parseData(QByteArrayLiteral("{\"a\":\"x\"}\n\n{\"a\":\"y\"}\n"));
    check(lines.rows.size() == 2 && lines.rows.value(1).value(QStringLiteral("a")) == QStringLiteral("y"),
          "one JSON object per line works too");
    check(!parseData(QByteArrayLiteral("[1,2]")).error.isEmpty(), "a list of numbers is refused");

    // A plain list: the quick way to a handful of different labels.
    const DataSet list = parseList(QStringLiteral(
        "Kitchen\n\n  Garage | north wall  \n# not this one\nRack {n}\r\n"));
    check(list.error.isEmpty() && list.rows.size() == 3,
          "a list gives one label per line, blank and # lines aside");
    check(list.fields == QStringList{ListField}, "its one field is the label text");
    check(list.rows.value(1).value(ListField) == QStringLiteral("Garage\nnorth wall"),
          "| starts a new line within a label");
    Spec listSpec;
    listSpec.text = QStringLiteral("{%1}").arg(ListField);
    const Batch listBatch = buildBatch(listSpec, list, RunOptions());
    check(listBatch.size() == 3 && listBatch.errors.isEmpty()
              && listBatch.specs.value(0).text == QStringLiteral("Kitchen"),
          "a list prints as a run through its field");
    check(listBatch.specs.value(2).text == QStringLiteral("Rack {n}"),
          "braces in a list entry are text, not fields");
    check(!parseList(QStringLiteral("\n# only a comment\n")).error.isEmpty(),
          "a list without entries is an error");

    // A paste: tabs mean spreadsheet cells, JSON is JSON, the rest is a list.
    check(pastedKind(QStringLiteral("name\tid\nSwitch\t7\n")) == Pasted::Table,
          "tab-separated cells are pasted as a table");
    check(pastedKind(QStringLiteral("[{\"a\":1}]")) == Pasted::Table
              && pastedKind(QStringLiteral("{\"a\":\"x\"}\n{\"a\":\"y\"}")) == Pasted::Table,
          "so is JSON");
    check(pastedKind(QStringLiteral("Kitchen, north\nGarage\n")) == Pasted::List,
          "lines of text are pasted as a list, commas and all");
    check(pastedKind(QStringLiteral("{n} of 5\nRack {n}")) == Pasted::List,
          "and so are lines that merely start with a brace");

    // Leaving rows out: reprinting two labels of a table without editing the file.
    const DataSet some = selectRows(list, {true, false, true});
    check(some.fields == list.fields && some.rows.size() == 2
              && some.rows.value(1).value(ListField) == QStringLiteral("Rack {n}"),
          "only the chosen rows remain, in their order");
    listSpec.text = QStringLiteral("{n}. {%1}").arg(ListField);
    check(buildBatch(listSpec, some, RunOptions()).specs.value(1).text == QStringLiteral("2. Rack {n}"),
          "and the counter runs over what is printed");
    check(selectRows(list, {true}).rows.size() == 3, "rows nobody decided about are printed");
    check(selectRows(list, {false, false, false}).rows.isEmpty(), "none chosen leaves none");
    check(!parseData(QByteArrayLiteral("{\"a\":1}\n{oops\n")).error.isEmpty(),
          "and broken JSON names its line");
}

void testBatch(const QString &workDir)
{
    Spec spec;
    spec.tapeMm = 12;
    spec.autoSize = false;
    spec.sizePt = 10;
    spec.text = QStringLiteral("No. {n}");
    RunOptions run;
    run.start = 8;
    run.count = 4;                       // 8, 9, 10, 11
    Batch batch = buildBatch(spec, DataSet(), run);
    check(batch.size() == 4 && batch.errors.isEmpty(), "a count makes that many labels");
    check(batch.specs.value(0).text == QStringLiteral("No. 8")
              && batch.specs.value(3).text == QStringLiteral("No. 11"),
          "numbered from the start value");
    bool same = true;
    for (const Layout &l : std::as_const(batch.layouts))
        same &= std::abs(l.lengthPt - batch.lengthPt()) < 0.01 && !l.overflow;
    check(same, "all labels of a run share one length");
    const double alone = computeLayout(batch.specs.value(3)).lengthPt;
    Spec shortOne = spec;
    shortOne.text = QStringLiteral("No. 8");
    check(batch.lengthPt() > computeLayout(shortOne).lengthPt
              && std::abs(batch.lengthPt() - alone) < 0.01,
          "the longest label sets it");

    run.step = -2;
    check(buildBatch(spec, DataSet(), run).specs.value(1).text == QStringLiteral("No. 6"),
          "the step may count down");

    const QString path = workDir + QStringLiteral("/run.pdf");
    const PageSize page = writePdf(path, batch.specs, batch.layouts);
    QProcess info;
    info.start(QStringLiteral("pdfinfo"), {path});
    if (info.waitForFinished(5000) && info.exitCode() == 0) {
        const QString out = QString::fromLocal8Bit(info.readAllStandardOutput());
        check(out.contains(QRegularExpression(QStringLiteral("Pages:\\s+4\\b"))),
              "the PDF has one page per label");
    }
    check(page.widthPt == 34 && page.heightPt == int(qRound(batch.lengthPt())),
          "sized like the tape and the longest label");

    DataSet data = parseData(QByteArrayLiteral("name,id\nSwitch A,NR-7\nB,NR-10\n"));
    spec.text = QStringLiteral("{name}\n{id} #{n}");
    spec.codeType = CodeType::Code128;
    spec.codeData = QStringLiteral("{id}");
    spec.copies = 2;
    batch = buildBatch(spec, data, RunOptions());
    check(batch.size() == 4, "copies of a run repeat each label");
    check(batch.specs.value(0).text == QStringLiteral("Switch A\nNR-7 #1")
              && batch.specs.value(1).text == batch.specs.value(0).text
              && batch.specs.value(2).text == QStringLiteral("B\nNR-10 #2"),
          "label by label, rows numbered in order");
    check(batch.specs.value(2).codeData == QStringLiteral("NR-10"), "codes take fields as well");

    RunOptions firstOnly;
    firstOnly.count = 1;
    spec.copies = 1;
    check(buildBatch(spec, data, firstOnly).size() == 1, "a count limits the rows used");

    spec.text = QStringLiteral("{nmae}");
    batch = buildBatch(spec, data, RunOptions());
    check(!batch.errors.isEmpty() && batch.errors.first().contains(QStringLiteral("nmae")),
          "a column the data does not have is an error");
    check(buildBatch(spec, DataSet(), RunOptions()).errors.isEmpty(),
          "without data the braces are just text");
}

// SDP data elements, built by hand the way a printer sends them.
QByteArray sdpSeq(const QByteArray &content)
{
    return QByteArray(1, char(0x35)) + char(content.size()) + content;
}
QByteArray sdpUInt8(quint8 v) { return QByteArray::fromHex("08") + char(v); }
QByteArray sdpUInt16(quint16 v) { return QByteArray::fromHex("09") + char(v >> 8) + char(v & 0xff); }
QByteArray sdpUuid16(quint16 v) { return QByteArray::fromHex("19") + char(v >> 8) + char(v & 0xff); }
QByteArray sdpUuid128(const char *hex) { return QByteArray::fromHex("1c") + QByteArray::fromHex(hex); }
QByteArray sdpText(const QByteArray &s) { return QByteArray::fromHex("25") + char(s.size()) + s; }

QByteArray sdpRecord(const QByteArray &serviceClass, int channel, const QByteArray &name)
{
    QByteArray attributes = sdpUInt16(0x0001) + sdpSeq(serviceClass);
    if (channel > 0)
        attributes += sdpUInt16(0x0004)
                      + sdpSeq(sdpSeq(sdpUuid16(0x0100))
                               + sdpSeq(sdpUuid16(0x0003) + sdpUInt8(quint8(channel))));
    attributes += sdpUInt16(0x0100) + sdpText(name);
    return sdpSeq(attributes);
}

// The outer list with a two-byte length, as longer replies use.
QByteArray sdpLists(const QByteArray &records)
{
    return QByteArray::fromHex("36") + char(records.size() >> 8) + char(records.size() & 0xff)
           + records;
}

void testSdpChannel()
{
    const QByteArray iap2 = sdpUuid128("00000000decafadedecadeafdecacaff");
    const QByteArray serialPort = sdpUuid16(0x1101);

    // Issue #3: PT-P710BT with iAP2 on channel 1 and the serial port on 2.
    QList<SdpService> services = parseSdpAttributeLists(
        sdpLists(sdpRecord(iap2, 1, "iAP2") + sdpRecord(serialPort, 2, "SPP SERVER")));
    check(services.size() == 2, "SDP: both records are decoded");
    check(services.value(0).isIap2() && services.value(0).channel == 1,
          "SDP: the iAP2 record on channel 1 is recognised");
    check(services.value(1).isSerialPort() && services.value(1).name == QStringLiteral("SPP SERVER"),
          "SDP: the serial port record and its name are read");
    check(pickSerialChannel(services) == 2, "SDP: channel 2 is chosen past iAP2 on channel 1");

    // Older firmware: the serial port alone, on channel 1.
    services = parseSdpAttributeLists(sdpLists(sdpRecord(serialPort, 1, "SPP")));
    check(pickSerialChannel(services) == 1, "SDP: a lone serial port on channel 1 is chosen");

    // The Serial Port class spelled as a full 128-bit UUID, name NUL-terminated.
    services = parseSdpAttributeLists(sdpLists(
        sdpRecord(sdpUuid128("0000110100001000800000805f9b34fb"), 3,
                  QByteArray("Serial\0", 7))));
    check(services.size() == 1 && services.first().isSerialPort(),
          "SDP: a 128-bit Serial Port UUID counts as serial port");
    check(services.value(0).name == QStringLiteral("Serial"), "SDP: trailing NUL is dropped");
    check(pickSerialChannel(services) == 3, "SDP: its channel is chosen");

    // No Serial Port class at all: one RFCOMM service is taken, two are not guessed at.
    const QByteArray other = sdpUuid16(0x1234);
    services = parseSdpAttributeLists(sdpLists(sdpRecord(other, 4, "Printer")
                                               + sdpRecord(other, 0, "no RFCOMM")));
    check(pickSerialChannel(services) == 4, "SDP: the only RFCOMM service is taken");
    services = parseSdpAttributeLists(sdpLists(sdpRecord(other, 4, "A") + sdpRecord(other, 5, "B")));
    check(pickSerialChannel(services) == 0, "SDP: no guess between two unknown services");
    services = parseSdpAttributeLists(sdpLists(sdpRecord(iap2, 1, "iAP2")));
    check(pickSerialChannel(services) == 0, "SDP: iAP2 alone is never chosen");

    // Truncated reply: nothing, and no crash.
    const QByteArray full = sdpLists(sdpRecord(serialPort, 2, "SPP SERVER"));
    check(parseSdpAttributeLists(full.left(full.size() - 3)).isEmpty(),
          "SDP: a truncated reply is rejected");
    check(parseSdpAttributeLists(QByteArray()).isEmpty(), "SDP: an empty reply is rejected");

    // What the reporter read from channel 1, and what a status frame looks like.
    check(looksLikeIap2(QByteArray::fromHex("ff550200ee10ff550200ee10ff550200ee10ff550200ee10")),
          "iAP2 packets on the port are recognised");
    check(looksLikeIap2(QByteArray::fromHex("0200ee10ff550200ee10")),
          "iAP2 packets are recognised mid-packet too");
    QByteArray frame(StatusLength, '\0');
    frame[0] = char(0x80);
    frame[1] = 0x20;
    frame[2] = 'B';
    frame[10] = char(0xff);
    frame[11] = 0x55;
    check(!looksLikeIap2(frame), "a status frame is never taken for iAP2");
}

// A FIFO opened for writing blocks until someone reads — the same way an RFCOMM
// port blocks while the printer is switched off.
void testOpenTimeout(const QString &workDir)
{
    const QByteArray fifo = (workDir + QStringLiteral("/fifo")).toLocal8Bit();
    if (::mkfifo(fifo.constData(), 0600) != 0) {
        std::printf("skipped: cannot create a FIFO\n");
        return;
    }
    QElapsedTimer timer;
    timer.start();
    int error = 0;
    int fd = openWithTimeout(fifo, O_WRONLY, 300, &error);
    const qint64 took = timer.elapsed();
    check(fd < 0 && error == ETIMEDOUT, "a hanging open() is given up with ETIMEDOUT");
    checkNear(double(took), 300, 250, "it is given up after the timeout (ms)");
    if (fd >= 0)
        ::close(fd);

    // The interrupt is aimed at that one call: a second one right after works.
    const QByteArray file = (workDir + QStringLiteral("/plain")).toLocal8Bit();
    QFile plain(QString::fromLocal8Bit(file));
    check(plain.open(QIODevice::WriteOnly), "test file created");
    plain.close();
    timer.restart();
    fd = openWithTimeout(file, O_RDWR, 300, &error);
    check(fd >= 0 && timer.elapsed() < 100, "an open() that does not block returns at once");
    if (fd >= 0)
        ::close(fd);

    fd = openWithTimeout(QByteArray("/nonexistent/rfcomm0"), O_RDWR, 300, &error);
    check(fd < 0 && error == ENOENT, "other errors are passed through");
}

} // namespace

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    QTemporaryDir dir;
    testTapeTable();
    testAutoSizeFillsTape();
    testTapeUse();
    testResolutionForLaminatedOnly();
    testStartWithPrinterOff();
    testStripGeometry();
    testFrameLeavesRoomForText();
    testFrameKeepsClearOfTheCut();
    testMultiLineShrinks();
    testFixedLength();
    testOverflowDetected();
    testPdfGeometry(dir.path());
    testGlyphDetection();
    testDirection();
    testCableShapes();
    testTube();
    testArtwork();
    testStatusDecoding();
    testPrintWatch();
    testCancel();
    testQueueOptions();
    testSnmp();
    testNetworkDevice();
    testWideHeadModels();
    testCutterFeed();
    testTemplates();
    testDataParsing();
    testBatch(dir.path());
    testSdpChannel();
    testOpenTimeout(dir.path());

    std::printf("\n%s\n", failures == 0 ? "all checks passed"
                                        : qPrintable(QStringLiteral("%1 check(s) failed").arg(failures)));
    return failures == 0 ? 0 : 1;
}
