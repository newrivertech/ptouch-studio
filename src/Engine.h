// Layout and rendering of a single label.
//
// Everything is measured in PostScript points (1 pt = 1/72 inch) because that is
// how CUPS takes page sizes. Preview, PDF export and printing share the same
// functions, so what you see on screen is what ends up on the tape.
#pragma once

#include <QFont>
#include <QImage>

#include "Graphics.h"
#include <QList>
#include <QString>
#include <QStringList>

class QPainter;

namespace ptouch {

constexpr double PtPerMm = 72.0 / 25.4;

// Fonts are sized in pixels rather than points: Qt converts point sizes against
// the device DPI, which makes the on-screen preview and the 600 dpi PDF diverge
// by a factor of DPI/72. One unit = 1/UnitsPerPt point.
constexpr int UnitsPerPt = 10;

// The frame: a line FramePenPt thick, its middle FrameInsetPt inside the
// printable strip. Text keeps FrameSpacePt clear of the strip's edge on either
// side — the line and a little air — or it would run into the frame.
constexpr double FrameInsetPt = 1.0;
constexpr double FramePenPt = 1.2;
constexpr double FrameSpacePt = FrameInsetPt + FramePenPt / 2 + 0.5;
// At the two ends of the label the frame keeps further in: there the next
// thing is the cut, which is not placed to a tenth of a millimeter, and a line
// 0.14 mm from it looks flush with the cut or is nicked by it (seen on 12 mm
// tape, 2026-12-14). Its outer edge is FrameEndMm from the label's end; the
// text in turn keeps FrameEndSpacePt from that end.
constexpr double FrameEndMm = 1.0;
constexpr double FrameEndInsetPt = FrameEndMm * PtPerMm + FramePenPt / 2;
constexpr double FrameEndSpacePt = FrameEndInsetPt + FramePenPt / 2 + 0.5;

// Resolution assumed when no model is known — nearly every P-touch prints at 180 dpi.
constexpr int HeadDpiDefault = 180;


struct Tape {
    double widthMm;
    int pageWidthPt;   // page width for CUPS
    int dots180;       // printable dots on a 180 dpi head
    int dots360;       // printable dots on a 360 dpi head
    bool tube = false; // heat-shrink tube (HSe 2:1), not tape
};

struct PrinterModel {
    QString name;      // as Brother writes it, e.g. "PT-P710BT"
    int headDots;      // width of the print head
    int dpi;
};

// The head never reaches the full tape width — a margin stays blank along both
// edges. These figures, and the head widths below, are taken from ptouch-print
// by Dominic Radermacher (GPL-3.0, https://dominic.familie-radermacher.ch/
// projekte/ptouch-print/), which maintains them against real hardware. Only the
// numbers are used here; none of its code is.
// Tapes first, then heat-shrink tubes. A tube is listed by its real width (5.8
// mm), which is what tells it from the tape of nearly the same size (6 mm) — the
// printer itself reports both as "6" and says which it is with the media type.
// Figures for the tubes: Brother's Raster Command Reference for the PT-P900
// series, tables 2.3.2 and 2.3.5. The printable strip is centred as on tape.
const QList<Tape> &tapes();

// Media type codes of the status reply (byte 11) that matter for the layout.
constexpr int MediaLaminated = 0x01;
// High and draft resolution "are supported for laminated tape only" (Brother's
// Raster Command Reference, PT-P900 series). A medium nobody has named - the
// printer is off, or the width was given by hand - is left to whoever asks.
constexpr bool otherResolutionsFor(int mediaCode)
{
    return mediaCode == 0 || mediaCode == MediaLaminated;
}
constexpr int MediaTube2to1 = 0x11;
constexpr int MediaTube3to1 = 0x17;

// The width to lay out for, from what the printer reports: whole millimetres and
// a media type. 0 for media this program has no figures for (3:1 tubes so far).
double loadedWidthMm(int reportedMm, int mediaCode);
const Tape *tapeFor(double widthMm);
int tapeIndex(double widthMm);   // position in tapes(), -1 if unknown

const QList<PrinterModel> &printerModels();
// Longest model whose name the given device name starts with — Bluetooth names
// carry a serial number ("PT-P710BT3015"), so an exact match will not do.
const PrinterModel *modelFor(const QString &deviceName);
constexpr int DefaultHeadDots = 128;   // what nearly every P-touch has
constexpr int DefaultDpi = 180;

// Extra feed the driver adds at both ends of a label (its `ExtraMargin`), so the
// end of the label has passed the cutter before the cut. It lengthens every label
// by twice this amount beyond the calculated length. The PT-P900 series needs
// none. PTOUCH_CUTTER_FEED_MM overrides the default, 0 to 27 mm, for trying what
// a given machine needs.
constexpr int DefaultCutterFeedMm = 5;
int cutterFeedMm(const QString &model);

enum class Align { Left, Center, Right };

// Which way the text runs.
//   Along    the usual: lines run along the tape
//   Across   the whole block turned a quarter turn, so the lines run across the
//            tape — a short label on wide tape, a binder spine, a cable end.
//            Its top points to the start of the label.
//   Stacked  the letters upright one below the other when the tape hangs down:
//            Across with every letter on a line of its own
enum class Direction { Along, Across, Stacked };

// The shape of the label as a whole.
//   Plain      one block of text, with its artwork
//   CableWrap  wound around a cable: the label is as long as the cable is round,
//              the text runs across the tape — along the cable — and repeats as
//              often as it fits, so it can be read from any side
//   Flag       folded around a cable and stuck to itself: the text at both ends,
//              the cable's circumference blank between them
// A fixed length is the length of the whole label in every shape.
enum class Form { Plain, CableWrap, Flag };

struct Spec {
    QString text = QStringLiteral("Example");
    double tapeMm = 12.0;
    QString family = QStringLiteral("DejaVu Sans");
    bool bold = true;
    bool italic = false;
    bool autoSize = true;
    double sizePt = 20.0;
    Align align = Align::Center;
    bool autoLength = true;
    double lengthMm = 50.0;
    double marginMm = 3.0;
    double lineSpacing = 1.1;
    bool frame = false;
    // Heat-shrink tube only: follow a single label with as much blank tube as
    // the printer feeds ahead of it, so the text sits in the middle of the piece.
    bool tubeTail = false;
    bool mirror = false;
    bool autocut = true;
    // Cuts within a run: 0 = one strip, cut once at its end; 1 = after every
    // label; N = after every N labels (where the printer can count them).
    int cutEvery = 0;
    // Half cut: through the tape but not its backing, so labels peel off a
    // strip. Only passed on where the queue offers it; on is the driver's default.
    bool halfCut = true;
    // Chain printing: no feed and cut when the job ends. The last label stays in
    // the machine until the next job or the feed button pushes it out — that
    // saves the stretch of tape between print head and cutter on every job.
    bool chain = false;
    // One of the queue's Resolution choices ("360x720dpi"); empty = its default.
    QString resolution;
    int copies = 1;
    QString model;     // empty means "assume a 128 dot, 180 dpi head"

    // Optional artwork beside the text: an imported picture or a code. Both are
    // scaled to the printable height and placed on the chosen side.
    enum class Side { Left, Right };
    QString picturePath;
    CodeType codeType = CodeType::None;
    QString codeData;
    Side artworkSide = Side::Left;
    Form form = Form::Plain;
    double cableMm = 6.0;   // diameter of the cable, for the two cable shapes
    Direction direction = Direction::Along;
    bool across() const { return direction != Direction::Along; }

    QStringList lines() const;
    double tapePt() const;        // physical tape width
    double printablePt() const;   // height the print head can blacken
    // Where that strip starts on the page. Centred — except on a tube, which
    // does not run under the middle of the head.
    double printableTopPt() const;

    // Width of the page handed to CUPS. Never wider than the print head: the
    // driver drops whatever exceeds it, and from one side only, which shifts the
    // whole label. On tape narrower than the head this is the tape width, so
    // nothing changes there — the clamp only bites on 24 mm and wider.
    double pagePt() const;
    double headPt() const;   // width of the print head
};

struct Layout {
    QFont font;
    QImage artwork;        // picture or code, already monochrome
    double artworkWidth = 0;   // space it occupies, in points
    QString artworkError;
    double sizePt = 0;
    double lengthPt = 0;
    double lineHeight = 0;
    double inkHeight = 0;      // height of the actual glyphs, not of the font metrics
    double firstBaseline = 0;  // tape edge -> baseline of the first line
    double textWidth = 0;      // longest line, in reading direction
    double blockLength = 0;    // what the text takes of the tape's length
    // The cable shapes draw one section several times: where each starts, and
    // how long it is. Empty for a plain label.
    QList<double> sectionOffsets;
    double sectionPt = 0;
    QList<double> lineWidths;
    bool overflow = false;
    QStringList warnings;
};

QFont buildFont(const Spec &spec, double sizePt);
Layout computeLayout(const Spec &spec);

// True when Qt draws some of the text with a colour font. Those glyphs do not
// survive the trip into a PDF — such labels are rendered as an image.
bool needsRasterGlyphs(const Spec &spec);

// Draws the label lying down: x runs along the tape, y across it, origin top left.
void render(QPainter &painter, const Spec &spec, const Layout &layout);

// Same, but falls back to an image where glyphs cannot be drawn as outlines.
// `dpi` controls the resolution of that fallback.
void paintLabel(QPainter &painter, const Spec &spec, const Layout &layout, int dpi);

// Renders the label into a greyscale image — what a monochrome printer will get.
QImage renderToImage(const Spec &spec, const Layout &layout, int dpi);

// The printer feeds about this much blank tube ahead of every job: what lies
// between its head and its cutter. A single tube label is sent without the cut
// between the two, so the leader is part of the piece and not waste — seen on a
// PT-P950NW: 37 mm piece for a 14 mm label, text at the far end.
constexpr double TubeLeaderMm = 23.0;
// Blank tube to send after the label, where Spec::tubeTail asks for the text in
// the middle of that piece: the leader's length for one cut-off label, else 0.
double tubeTailPt(const QList<Spec> &specs);

// Writes a PDF whose page size matches the label — plus tubeTailPt() of blank
// length at its end; returns it in points.
struct PageSize { int widthPt; int heightPt; };
PageSize writePdf(const QString &path, const Spec &spec, const Layout &layout);
// Several labels as the pages of one document, all of the longest label's size.
PageSize writePdf(const QString &path, const QList<Spec> &specs, const QList<Layout> &layouts);

} // namespace ptouch
