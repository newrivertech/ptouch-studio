#include "Cli.h"
#include "Batch.h"

#include "Config.h"
#include "Engine.h"
#include "Log.h"
#include "Printer.h"
#include "MainWindow.h"
#include "Provision.h"
#include "Sdp.h"
#include "Status.h"
#include "Version.h"

#include <QCommandLineParser>
#include <QFile>
#include <QApplication>
#include <QPixmap>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTextStream>
#include <QThread>

#include <iostream>
#include <unistd.h>

namespace ptouch {
namespace {

QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

QTextStream &err()
{
    static QTextStream stream(stderr);
    return stream;
}

Align alignFromString(const QString &value)
{
    if (value.startsWith(QStringLiteral("l"), Qt::CaseInsensitive)) return Align::Left;
    if (value.startsWith(QStringLiteral("r"), Qt::CaseInsensitive)) return Align::Right;
    return Align::Center;
}

int cmdStatus(const QStringList &args)
{
    QCommandLineParser p;
    p.addOption({{QStringLiteral("j"), QStringLiteral("json")},
                 QStringLiteral("print as JSON")});
    p.addOption({{QStringLiteral("d"), QStringLiteral("device")},
                 QStringLiteral("port to ask: a device node or snmp://host"),
                 QStringLiteral("path")});
    p.addHelpOption();
    p.process(args);

    const Config cfg = Config::load();
    const QString device = p.isSet(QStringLiteral("device"))
                               ? p.value(QStringLiteral("device")) : cfg.device;
    const Status s = queryStatusRetry(device);

    if (p.isSet(QStringLiteral("json"))) {
        QJsonObject o;
        o[QStringLiteral("ok")] = s.ok;
        o[QStringLiteral("tape_mm")] = s.tapeMm;
        o[QStringLiteral("media_type")] = s.mediaType;
        o[QStringLiteral("media_code")] = s.mediaCode;
        o[QStringLiteral("width_mm")] = s.widthMm();
        o[QStringLiteral("phase")] = s.phase;
        o[QStringLiteral("status_type")] = s.statusType;
        if (!s.error.isEmpty())
            o[QStringLiteral("error")] = s.error;
        o[QStringLiteral("errors")] = QJsonArray::fromStringList(s.errors);
        out() << QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)) << Qt::endl;
        return s.ok ? 0 : 1;
    }

    if (!s.error.isEmpty()) {
        err() << QStringLiteral("Error: ") << s.error << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("Tape   : %1 mm").arg(s.widthMm() > 0 ? s.widthMm() : s.tapeMm) << Qt::endl;
    out() << QStringLiteral("Media  : %1").arg(s.mediaType) << Qt::endl;
    out() << QStringLiteral("Status : %1")
                 .arg(s.ok ? QStringLiteral("ready")
                           : (s.errors.isEmpty() ? QStringLiteral("not ready")
                                                 : s.errors.join(QStringLiteral(", "))))
          << Qt::endl;
    return s.ok ? 0 : 1;
}

// Shown below the options of "print --help".
QString printExamples()
{
    return QStringLiteral(R"(
Runs of labels:
  Several labels go out as one job, cut once at the end (--cut-each cuts after
  every label). All labels of a run are as long as the longest one.

  A counter:
    ptouch-studio print --count 20 "Rack {n:03}"               Rack 001 … Rack 020
    ptouch-studio print --count 5 --start 100 --step 10 "{n}"  100, 110, … 140

  A table, one label per row (CSV with a header row, or JSON):
    ptouch-studio print --data assets.csv "{name}" "{asset id}"
    ptouch-studio print --data assets.csv --qr "{asset id}" "{name}"
    some-command | ptouch-studio print --data - "{name}" "Bin {bin}"

  A list, one label per line ("|" starts a new line within a label). Unlike
  the runs above, each line is a job of its own, cut to its own length:
    ptouch-studio print --from-file labels.txt

Placeholders in the text:
  {n}  {n:03}             the counter, padded to a width if one is given
  {date}  {date:FORMAT}   today, 2026-11-10 unless a strftime or Qt format follows
  {time}  {time:FORMAT}   now, HH:mm by default
  {column}                that column of the --data table, in any case
  {{  }}                  literal braces

Text direction:
  --vertical        the text turned a quarter turn, its lines across the tape.
                    Sized to span the tape, so a word makes a short label:
                    binder spines, cable ends, wide tape. Top toward the start
  --stacked         the letters upright, one below the other along the tape

Cable labels (give the cable's diameter in mm):
  --cable-wrap 6    winds around the cable: as long as the cable is round
                    (19 mm here), the text along the cable and repeated as
                    often as it fits, to be read from any side
  --flag 6          folds around the cable and sticks to itself: the text at
                    both ends, the cable's circumference blank between them

Heat-shrink tube (PT-P900 series; seen on a PT-P950NW with 5.8 mm tube):
  Every job starts with 23 mm of blank tube. One label keeps it: leader and
  label are one piece, the text at its far end.
  --center-on-piece 23 mm of blank tube after the label as well, so the text
                    sits in the middle of the piece. For a single label
  Several labels (--count, --data) come out as one strip behind one leader, to
  be cut apart by hand; with --cut-each the leader is cut off first, as waste,
  and then every label. No half cut on a tube. Small type loses detail:
  -s 9 or larger. For wire markers:  -s 10 -m 1.5 --data wires.csv "{text}"

Cutting and resolution (what the printer's queue offers; lpoptions -l lists it):
  --no-cut          no cut at all, not even at the end: the label stays in the
                    printer (feed-and-cut button). Like chain printing below,
                    this may cost the next job its print on a PT-P950NW
  --no-half-cut     no half cut. With it (the default) the leader and the
                    labels of a strip are scored through the tape, not the
                    backing, and peel off; without it a strip has no marks
  --resolution high finer along the tape (360x720 dpi on a PT-P900 series),
                    for small text and codes; "draft" is the coarse one.
                    Laminated tape only: refused for anything else loaded
  --chain, --cut-every N
                    switched off: they misprinted on a PT-P950NW. Only with
                    PTOUCH_EXPERIMENTAL=1, for trying

Try it first:
  --pdf FILE writes the label or the whole run to a PDF and prints nothing.
  A small --size keeps a label short; without it the text fills the tape height.
)");
}

int cmdPrint(const QStringList &args)
{
    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral("Print a label"));
    p.addPositionalArgument(QStringLiteral("text"),
                            QStringLiteral("text; each argument becomes one line"),
                            QStringLiteral("[text …]"));
    p.addOption({{QStringLiteral("w"), QStringLiteral("width")},
                 QStringLiteral("tape width in mm (default: ask the printer)"),
                 QStringLiteral("mm")});
    p.addOption({{QStringLiteral("s"), QStringLiteral("size")},
                 QStringLiteral("font size in pt (default: fill the tape height)"),
                 QStringLiteral("pt")});
    p.addOption({{QStringLiteral("l"), QStringLiteral("length")},
                 QStringLiteral("fixed label length in mm"), QStringLiteral("mm")});
    p.addOption({{QStringLiteral("a"), QStringLiteral("align")},
                 QStringLiteral("left | center | right"), QStringLiteral("value"),
                 QStringLiteral("center")});
    p.addOption({{QStringLiteral("m"), QStringLiteral("margin")},
                 QStringLiteral("side margin in mm"), QStringLiteral("mm"),
                 QStringLiteral("3")});
    p.addOption({{QStringLiteral("n"), QStringLiteral("copies")},
                 QStringLiteral("number of copies"), QStringLiteral("count"),
                 QStringLiteral("1")});
    p.addOption({{QStringLiteral("f"), QStringLiteral("font")},
                 QStringLiteral("font family"), QStringLiteral("name"),
                 QStringLiteral("DejaVu Sans")});
    p.addOption({QStringLiteral("plain"), QStringLiteral("do not print bold")});
    p.addOption({QStringLiteral("italic"), QStringLiteral("italic")});
    p.addOption({QStringLiteral("frame"), QStringLiteral("draw a frame around the label")});
    p.addOption({QStringLiteral("mirror"),
                 QStringLiteral("mirrored (tape read from behind)")});
    p.addOption({QStringLiteral("vertical"),
                 QStringLiteral("turn the text a quarter turn, so its lines run across the "
                                "tape: a short label on wide tape")});
    p.addOption({QStringLiteral("stacked"),
                 QStringLiteral("letters upright one below the other along the tape")});
    p.addOption({QStringLiteral("cable-wrap"),
                 QStringLiteral("a label to wind around a cable of this diameter: as long "
                                "as the cable is round, the text along the cable, repeated"),
                 QStringLiteral("mm")});
    p.addOption({QStringLiteral("flag"),
                 QStringLiteral("a flag to fold around a cable of this diameter: the text "
                                "at both ends, blank where it goes around the cable"),
                 QStringLiteral("mm")});
    p.addOption({QStringLiteral("no-cut"), QStringLiteral("do not cut automatically")});
    // The second spelling is the one this option was first released with.
    p.addOption({{QStringLiteral("center-on-piece"), QStringLiteral("centre-on-piece")},
                 QStringLiteral("heat-shrink tube: as much blank tube after the label as "
                                "the printer feeds ahead of it (23 mm), so the text sits "
                                "in the middle of the piece and not at its end")});
    p.addOption({QStringLiteral("image"), QStringLiteral("picture to place beside the text"),
                 QStringLiteral("file")});
    p.addOption({QStringLiteral("qr"), QStringLiteral("QR code with this content"),
                 QStringLiteral("text")});
    p.addOption({QStringLiteral("barcode"), QStringLiteral("Code 128 barcode"),
                 QStringLiteral("text")});
    p.addOption({QStringLiteral("artwork-right"),
                 QStringLiteral("put picture or code on the right instead of the left")});
    p.addOption({QStringLiteral("from-file"),
                 QStringLiteral("one label per line of this file; \"|\" splits lines "
                                "within a label"),
                 QStringLiteral("file")});
    p.addOption({QStringLiteral("data"),
                 QStringLiteral("one label per row of this table (CSV with a header row, "
                                "or JSON); \"-\" reads standard input. The text names "
                                "the columns as {column}"),
                 QStringLiteral("file")});
    p.addOption({QStringLiteral("count"),
                 QStringLiteral("number of labels in a run; {n} counts them, "
                                "{date} and {time} are filled in as well"),
                 QStringLiteral("labels")});
    p.addOption({QStringLiteral("start"), QStringLiteral("first value of {n}"),
                 QStringLiteral("number"), QStringLiteral("1")});
    p.addOption({QStringLiteral("step"), QStringLiteral("what {n} grows by per label"),
                 QStringLiteral("number"), QStringLiteral("1")});
    p.addOption({QStringLiteral("cut-each"),
                 QStringLiteral("cut after every label of a run instead of once at its end")});
    p.addOption({QStringLiteral("cut-every"),
                 QStringLiteral("cut after every N labels of a run; sent as chained jobs "
                                "of N labels (printers with chain printing)"),
                 QStringLiteral("N")});
    p.addOption({QStringLiteral("no-half-cut"),
                 QStringLiteral("no half cut (through the tape, not the backing) where the "
                                "printer would make one")});
    p.addOption({QStringLiteral("chain"),
                 QStringLiteral("chain printing: no feed and cut at the end; the last label "
                                "stays in the printer until the next job")});
    p.addOption({QStringLiteral("resolution"),
                 QStringLiteral("standard | high | draft, or a value the queue lists "
                                "(lpoptions -l), on printers with a choice"),
                 QStringLiteral("value")});
    p.addOption({QStringLiteral("pdf"), QStringLiteral("write a PDF instead of printing"),
                 QStringLiteral("file")});
    p.addHelpOption();
    // The parser would print the options and leave; the runs of labels need
    // examples to make sense, so the help is put together here.
    if (args.contains(QStringLiteral("-h")) || args.contains(QStringLiteral("--help"))) {
        QString usage = p.helpText();
        const int at = usage.indexOf(QStringLiteral(" [options]"));
        if (at >= 0)
            usage.insert(at, QStringLiteral(" print"));
        out() << usage << printExamples() << Qt::endl;
        return 0;
    }
    p.process(args);

    // The sub-command sits in args[0] and counts as the program name to the parser,
    // so the positional arguments are already just the lines of text.
    const QStringList text = p.positionalArguments();
    const bool hasArtwork = p.isSet(QStringLiteral("image")) || p.isSet(QStringLiteral("qr"))
                            || p.isSet(QStringLiteral("barcode"));
    // A list file brings its own text, so none is required on the command line.
    if (text.isEmpty() && !hasArtwork && !p.isSet(QStringLiteral("from-file"))) {
        err() << QStringLiteral("No text given.") << Qt::endl;
        return 2;
    }

    const Config cfg = Config::load();
    Spec spec;
    spec.text = text.isEmpty() ? QString() : text.join(QLatin1Char('\n'));
    spec.family = p.value(QStringLiteral("font"));
    spec.bold = !p.isSet(QStringLiteral("plain"));
    spec.italic = p.isSet(QStringLiteral("italic"));
    spec.align = alignFromString(p.value(QStringLiteral("align")));
    if (p.isSet(QStringLiteral("vertical")) && p.isSet(QStringLiteral("stacked"))) {
        err() << QStringLiteral("--vertical and --stacked do not go together.") << Qt::endl;
        return 2;
    }
    if (p.isSet(QStringLiteral("cable-wrap")) && p.isSet(QStringLiteral("flag"))) {
        err() << QStringLiteral("--cable-wrap and --flag do not go together.") << Qt::endl;
        return 2;
    }
    for (const QString &shape : {QStringLiteral("cable-wrap"), QStringLiteral("flag")}) {
        if (!p.isSet(shape))
            continue;
        bool number = false;
        spec.cableMm = p.value(shape).toDouble(&number);
        if (!number || spec.cableMm < 0.5 || spec.cableMm > 100) {
            err() << QStringLiteral("--%1 takes the cable's diameter in mm, 0.5 to 100.").arg(shape)
                  << Qt::endl;
            return 2;
        }
        spec.form = shape == QLatin1String("flag") ? Form::Flag : Form::CableWrap;
    }
    if (p.isSet(QStringLiteral("vertical")))
        spec.direction = Direction::Across;
    if (p.isSet(QStringLiteral("stacked")))
        spec.direction = Direction::Stacked;
    spec.marginMm = p.value(QStringLiteral("margin")).toDouble();
    spec.copies = std::max(1, p.value(QStringLiteral("copies")).toInt());
    spec.frame = p.isSet(QStringLiteral("frame"));
    spec.mirror = p.isSet(QStringLiteral("mirror"));
    spec.autocut = !p.isSet(QStringLiteral("no-cut"));
    spec.tubeTail = p.isSet(QStringLiteral("center-on-piece"));
    spec.cutEvery = p.isSet(QStringLiteral("cut-each")) ? 1 : 0;
    if (p.isSet(QStringLiteral("cut-every"))) {
        bool number = false;
        spec.cutEvery = p.value(QStringLiteral("cut-every")).toInt(&number);
        if (!number || spec.cutEvery < 1) {
            err() << QStringLiteral("--cut-every takes a number of labels, 1 or more.") << Qt::endl;
            return 2;
        }
    }
    spec.halfCut = !p.isSet(QStringLiteral("no-half-cut"));
    spec.chain = p.isSet(QStringLiteral("chain"));
    if ((spec.chain || spec.cutEvery >= 2) && !experimentalOptions()) {
        err() << QStringLiteral("%1 is switched off: on a PT-P950NW the job after a chained one "
                                "lost its print, and the printer's own label counter cuts in "
                                "the wrong places. PTOUCH_EXPERIMENTAL=1 lets it through for "
                                "trying; --cut-each and one cut at the end work.")
                     .arg(spec.chain ? QStringLiteral("--chain") : QStringLiteral("--cut-every"))
              << Qt::endl;
        return 2;
    }
    spec.model = cfg.model;

    // What the printer cannot do is said before anything is sent, not left to
    // come out wrong on tape. A PDF needs none of it.
    if (!p.isSet(QStringLiteral("pdf"))) {
        const bool wantsResolution = p.isSet(QStringLiteral("resolution"));
        if (wantsResolution || spec.cutEvery >= 2 || !spec.halfCut) {
            const QueueOptions queue = queueOptions(cfg.printer);
            if (wantsResolution) {
                spec.resolution = queue.resolution(p.value(QStringLiteral("resolution")));
                if (spec.resolution.isEmpty()) {
                    err() << (queue.resolutions().isEmpty()
                                  ? QStringLiteral("The queue %1 offers no choice of resolution.")
                                        .arg(cfg.printer)
                                  : QStringLiteral("The queue %1 has no resolution \"%2\". It "
                                                   "offers: standard, high, draft, %3.")
                                        .arg(cfg.printer, p.value(QStringLiteral("resolution")),
                                             queue.resolutions().join(QStringLiteral(", "))))
                          << Qt::endl;
                    return 2;
                }
            }
            if (spec.cutEvery >= 2 && spec.cutEvery > queue.maxCutEvery()) {
                err() << (queue.maxCutEvery() == 0
                              ? QStringLiteral("The queue %1 cannot cut every N labels — only "
                                               "--cut-each or one cut at the end.").arg(cfg.printer)
                              : QStringLiteral("The queue %1 cuts every %2 labels at most.")
                                    .arg(cfg.printer).arg(queue.maxCutEvery()))
                      << Qt::endl;
                return 2;
            }
            if (!spec.halfCut && !queue.has(QStringLiteral("HalfCut")))
                err() << QStringLiteral("Note: the queue %1 has no half cut to switch off.")
                             .arg(cfg.printer) << Qt::endl;
        }
    }

    // Read the table before asking the printer anything: a typo in a file name
    // should not cost a network round trip first.
    DataSet data;
    if (p.isSet(QStringLiteral("data"))) {
        if (p.isSet(QStringLiteral("from-file"))) {
            err() << QStringLiteral("--data and --from-file do not go together.") << Qt::endl;
            return 2;
        }
        const QString source = p.value(QStringLiteral("data"));
        QFile file(source);
        const bool opened = source == QLatin1String("-")
                                ? file.open(stdin, QIODevice::ReadOnly)
                                : file.open(QIODevice::ReadOnly);
        if (!opened) {
            err() << QStringLiteral("cannot read %1").arg(source) << Qt::endl;
            return 1;
        }
        data = parseData(file.readAll());
        if (!data.error.isEmpty()) {
            err() << QStringLiteral("%1: %2")
                         .arg(source == QLatin1String("-") ? QStringLiteral("standard input")
                                                           : source,
                              data.error) << Qt::endl;
            return 1;
        }
    }
    RunOptions run;
    bool numbersOk = true, ok = true;
    run.start = p.value(QStringLiteral("start")).toLongLong(&ok);
    numbersOk &= ok;
    run.step = p.value(QStringLiteral("step")).toLongLong(&ok);
    numbersOk &= ok;
    if (p.isSet(QStringLiteral("count"))) {
        run.count = p.value(QStringLiteral("count")).toInt(&ok);
        numbersOk &= ok && run.count > 0;
    }
    if (!numbersOk) {
        err() << QStringLiteral("--count, --start and --step take whole numbers; "
                                "--count at least 1.") << Qt::endl;
        return 2;
    }

    spec.picturePath = p.value(QStringLiteral("image"));
    if (p.isSet(QStringLiteral("qr"))) {
        spec.codeType = CodeType::Qr;
        spec.codeData = p.value(QStringLiteral("qr"));
    } else if (p.isSet(QStringLiteral("barcode"))) {
        spec.codeType = CodeType::Code128;
        spec.codeData = p.value(QStringLiteral("barcode"));
    }
    if (p.isSet(QStringLiteral("artwork-right")))
        spec.artworkSide = Spec::Side::Right;

    if (p.isSet(QStringLiteral("size"))) {
        spec.autoSize = false;
        spec.sizePt = p.value(QStringLiteral("size")).toDouble();
    }
    if (p.isSet(QStringLiteral("length"))) {
        spec.autoLength = false;
        spec.lengthMm = p.value(QStringLiteral("length")).toDouble();
    }

    double width = 0;
    if (p.isSet(QStringLiteral("width"))) {
        width = p.value(QStringLiteral("width")).toDouble();
    } else {
        const Status s = queryStatusRetry(cfg.device, 2);
        // Said before anything is sent: the finer and the coarser resolution
        // are for laminated tape. With -w the medium is the caller's word.
        if (!spec.resolution.isEmpty() && s.widthMm() > 0 && !otherResolutionsFor(s.mediaCode)) {
            err() << QStringLiteral("--resolution %1 is for laminated tape only; the printer "
                                    "holds %2 mm %3. Print it without --resolution.")
                         .arg(p.value(QStringLiteral("resolution")))
                         .arg(s.widthMm(), 0, 'g', 3).arg(s.mediaType) << Qt::endl;
            return 2;
        }
        if (s.widthMm() > 0) {
            width = s.widthMm();
        } else if (s.tapeMm > 0) {
            err() << QStringLiteral("Loaded: %1 mm %2 — no print area is known for it yet.")
                         .arg(s.tapeMm).arg(s.mediaType) << Qt::endl;
            return 1;
        } else {
            // Guessing here means printing on whatever is loaded — wrong size,
            // wasted tape. Better to stop and let the caller decide.
            err() << QStringLiteral("Cannot read the tape width: %1").arg(s.error) << Qt::endl;
            err() << QStringLiteral("Give it explicitly with -w if you know it.") << Qt::endl;
            return 1;
        }
    }
    if (!tapeFor(width)) {
        double nearest = 12.0;
        for (const Tape &t : tapes())
            if (qAbs(t.widthMm - width) < qAbs(nearest - width))
                nearest = t.widthMm;
        err() << QStringLiteral("%1 mm is unknown, using %2 mm").arg(width).arg(nearest)
              << Qt::endl;
        width = nearest;
    }
    spec.tapeMm = width;

    // A list file turns into one label per line — the same layout settings apply
    // to all of them, only the text changes.
    if (p.isSet(QStringLiteral("from-file"))) {
        // Each line goes straight to the printer below; --pdf must not be
        // mistaken for a dry run of that.
        if (p.isSet(QStringLiteral("pdf"))) {
            err() << QStringLiteral("--from-file prints each line as a job of its own and "
                                    "cannot write a PDF. For a preview use --data with a "
                                    "one-column table.") << Qt::endl;
            return 2;
        }
        const QString path = p.value(QStringLiteral("from-file"));
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            err() << QStringLiteral("cannot read %1").arg(path) << Qt::endl;
            return 1;
        }
        QStringList labels;
        const DataSet list = parseList(QString::fromUtf8(file.readAll()));
        for (const Row &row : list.rows)
            labels << row.value(ListField);
        if (labels.isEmpty()) {
            err() << QStringLiteral("%1 holds no labels").arg(path) << Qt::endl;
            return 1;
        }

        out() << QStringLiteral("Printing %1 labels …").arg(labels.size()) << Qt::endl;
        int failed = 0;
        for (int i = 0; i < labels.size(); ++i) {
            Spec one = spec;
            one.text = labels.at(i);
            const Layout l = computeLayout(one);
            const PrintResult r = printAndWait(one, l, cfg.printer, cfg.device);
            out() << QStringLiteral("  %1/%2  %3%4")
                         .arg(i + 1).arg(labels.size())
                         .arg(QString(labels.at(i)).replace(QLatin1Char('\n'), QLatin1String(" | "))
                                  .left(30),
                              r.ok ? QString() : QStringLiteral("  — %1").arg(r.message))
                  << Qt::endl;
            if (!r.ok)
                ++failed;
        }
        return failed == 0 ? 0 : 1;
    }

    const Batch batch = buildBatch(spec, data, run);
    for (const QString &w : batch.warnings)
        err() << QStringLiteral("Note: ") << w << Qt::endl;
    if (!batch.errors.isEmpty()) {
        for (const QString &e : batch.errors)
            err() << e << Qt::endl;
        return 1;
    }
    const Layout &layout = batch.layouts.first();
    QString size = QStringLiteral("%1 × %2 mm, font %3 pt")
                             .arg(batch.lengthPt() / PtPerMm, 0, 'f', 0)
                             .arg(width, 0, 'g', 3)
                             .arg(layout.sizePt, 0, 'f', 1);
    const Tape *medium = tapeFor(spec.tapeMm);
    if (medium && medium->tube && batch.size() == 1 && spec.copies == 1 && spec.autocut)
        size += tubeTailPt(batch.specs) > 0
                    ? QStringLiteral(", between %1 mm of blank tube on either side")
                          .arg(TubeLeaderMm, 0, 'f', 0)
                    : QStringLiteral(", at the end of a piece that starts with %1 mm of blank tube")
                          .arg(TubeLeaderMm, 0, 'f', 0);
    const QString each = batch.size() > 1
                             ? QStringLiteral("%1 labels, each %2").arg(batch.size()).arg(size)
                             : size;

    if (p.isSet(QStringLiteral("pdf"))) {
        const QString path = p.value(QStringLiteral("pdf"));
        writePdf(path, batch.specs, batch.layouts);
        out() << QStringLiteral("%1: %2").arg(path, each) << Qt::endl;
        return 0;
    }

    const PrintResult r = printAndWait(batch.specs, batch.layouts, cfg.printer, cfg.device);
    if (!r.ok) {
        err() << r.message << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("%1 — %2").arg(r.message, each) << Qt::endl;
    return 0;
}

// "auto" (or nothing) → 0, which makes the system step ask the printer.
bool parseChannel(const QString &value, int *channel)
{
    const QString v = value.trimmed();
    if (v.isEmpty() || v.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) {
        *channel = 0;
        return true;
    }
    bool ok = false;
    const int n = v.toInt(&ok);
    if (!ok || n < 1 || n > MaxRfcommChannel) {
        err() << QStringLiteral("--channel: expected 1-%1 or \"auto\", got \"%2\"")
                     .arg(MaxRfcommChannel).arg(v) << Qt::endl;
        return false;
    }
    *channel = n;
    return true;
}

int cmdCheck()
{
    const SetupState s = checkSetup();
    const auto mark = [](bool ok) { return ok ? QStringLiteral("✓") : QStringLiteral("✗"); };
    out() << mark(s.dependenciesOk()) << QStringLiteral(" system tools") << Qt::endl;
    if (s.link == Link::Network) {
        // Pairing, RFCOMM and the custom backend do not exist on this link.
        out() << mark(s.deviceAccessible)
              << QStringLiteral(" printer answers at %1").arg(networkHost(s.device)) << Qt::endl;
    } else {
        out() << mark(s.paired) << QStringLiteral(" printer paired %1").arg(s.mac) << Qt::endl;
        out() << mark(s.rfcommActive) << QStringLiteral(" RFCOMM service")
              << (s.channel > 0 ? QStringLiteral(" (channel %1)").arg(s.channel) : QString())
              << Qt::endl;
        out() << mark(s.deviceAccessible) << QStringLiteral(" access to %1").arg(s.device)
              << Qt::endl;
        out() << mark(s.cupsBackend) << QStringLiteral(" CUPS backend") << Qt::endl;
    }
    out() << mark(s.queuePresent) << QStringLiteral(" print queue %1").arg(s.queue)
          << Qt::endl;
    const QStringList todo = s.missingSteps();
    if (!todo.isEmpty()) {
        out() << Qt::endl << QStringLiteral("Still to do:") << Qt::endl;
        for (const QString &t : todo)
            out() << QStringLiteral("  · ") << t << Qt::endl;
    }
    return s.ready() ? 0 : 1;
}

// What the printer announces over SDP, and which channel the setup would take.
// The way to find the right value for "setup --channel" by hand.
int cmdChannels(const QStringList &args)
{
    const Config cfg = Config::load();
    QString mac = args.value(1);
    if (mac.isEmpty())
        mac = cfg.mac.isEmpty() ? systemConfValue(QStringLiteral("PTOUCH_MAC")) : cfg.mac;
    if (mac.isEmpty()) {
        err() << QStringLiteral("No printer configured — give its Bluetooth address "
                                "(see \"ptouch-studio scan\").") << Qt::endl;
        return 2;
    }

    QString error;
    const QList<SdpService> services = queryRfcommServices(mac, &error);
    if (services.isEmpty()) {
        err() << error << Qt::endl;
        return 1;
    }
    for (const SdpService &s : services)
        out() << s.describe() << Qt::endl;

    const int pick = pickSerialChannel(services);
    const int configured = systemConfValue(QStringLiteral("PTOUCH_MAC"))
                                       .compare(mac, Qt::CaseInsensitive) == 0
                                   ? systemConfValue(QStringLiteral("PTOUCH_CHANNEL")).toInt()
                                   : 0;
    out() << Qt::endl;
    if (pick > 0)
        out() << QStringLiteral("Serial port: channel %1").arg(pick) << Qt::endl;
    else
        out() << QStringLiteral("No serial port service recognized — try the channels above "
                                "with \"ptouch-studio setup --channel N\".") << Qt::endl;
    if (configured > 0) {
        out() << QStringLiteral("Configured:  channel %1").arg(configured) << Qt::endl;
        if (pick > 0 && pick != configured) {
            out() << QStringLiteral("The port is bound to the wrong channel. Run "
                                    "\"ptouch-studio setup\" again to fix it.") << Qt::endl;
            return 1;
        }
    }
    return 0;
}

int cmdReset(const QStringList &args)
{
    const Config cfg = Config::load();
    const QString device = args.value(1, cfg.device);
    QString error;
    if (!resetPrinter(device, &error)) {
        err() << QStringLiteral("Reset failed: ") << error << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("Reset sent to %1.").arg(device) << Qt::endl;

    const Status s = queryStatusRetry(device, 2);
    if (s.reportsError()) {
        out() << QStringLiteral("The printer still reports: %1")
                     .arg(s.errors.isEmpty() ? QStringLiteral("an error")
                                             : s.errors.join(QStringLiteral(", "))) << Qt::endl;
        out() << QStringLiteral("Switch the printer off and on again — a P-touch holds "
                                "its error state until it loses power. ESC @ only clears "
                                "the data buffer.") << Qt::endl;
    }
    else if (s.error.isEmpty())
        out() << QStringLiteral("Now reporting ready, %1 mm tape.").arg(s.tapeMm) << Qt::endl;
    return 0;
}

int cmdScan()
{
    // USB first — it is instant, while a Bluetooth scan takes twelve seconds.
    const QList<UsbPrinter> usb = scanUsbPrinters();
    for (const UsbPrinter &p : usb) {
        out() << QStringLiteral("USB        %1  %2").arg(p.model, p.devicePath) << Qt::endl;
        out() << QStringLiteral("           %1").arg(p.uri) << Qt::endl;
    }

    // Network printers are known through their CUPS queues, which is quick too.
    const QList<NetworkPrinter> network = scanNetworkPrinters();
    for (const NetworkPrinter &p : network)
        out() << QStringLiteral("Network    %1  %2  (queue %3)").arg(p.model, p.host, p.queue)
              << Qt::endl;

    out() << QStringLiteral("Bluetooth  searching (12 s) …") << Qt::endl;
    const QList<Device> devices = scanForPrinters(12);
    for (const Device &d : devices)
        out() << QStringLiteral("Bluetooth  %1  %2").arg(d.mac, d.name) << Qt::endl;

    if (devices.isEmpty() && usb.isEmpty() && network.isEmpty()) {
        err() << QStringLiteral("No P-touch found.") << Qt::endl;
        return 1;
    }
    return 0;
}

int cmdSetup(const QStringList &args)
{
    QCommandLineParser p;
    p.addOption({QStringLiteral("mac"), QStringLiteral("Bluetooth address"),
                 QStringLiteral("address")});
    p.addOption({QStringLiteral("queue"), QStringLiteral("name of the print queue"),
                 QStringLiteral("name"), QString::fromLatin1(DefaultQueue)});
    p.addOption({QStringLiteral("host"),
                 QStringLiteral("printer on the network, by name or address"),
                 QStringLiteral("host")});
    p.addOption({QStringLiteral("bluetooth"),
                 QStringLiteral("use Bluetooth even if a USB printer is present")});
    p.addOption({QStringLiteral("channel"),
                 QStringLiteral("RFCOMM channel of the printer (1-30), or \"auto\" to ask "
                                "the printer"),
                 QStringLiteral("n"), QStringLiteral("auto")});
    p.addHelpOption();
    p.process(args);

    int channel = 0;
    if (!parseChannel(p.value(QStringLiteral("channel")), &channel))
        return 2;

    Config cfg = Config::load();
    QString mac = p.value(QStringLiteral("mac"));
    QString model = cfg.model;

    // A printer on the network is named, not searched for, and needs nothing but
    // a CUPS queue — no pairing, no service, no udev rule, usually no root.
    if (p.isSet(QStringLiteral("host"))) {
        const QString host = p.value(QStringLiteral("host"));
        const NetworkPrinter printer = probeNetworkPrinter(host);
        if (printer.model.isEmpty()) {
            err() << QStringLiteral("No P-touch answers at %1 (SNMP, UDP port 161). Is it "
                                    "switched on, and is SNMP enabled in its web interface?")
                         .arg(host) << Qt::endl;
            return 1;
        }
        out() << QStringLiteral("Found on the network: %1 at %2").arg(printer.model, host)
              << Qt::endl;

        QString queue = p.value(QStringLiteral("queue"));
        const int code = installNetwork(host, printer.model, &queue, [](const QString &line) {
            out() << line << Qt::endl;
        });
        if (code != 0)
            return code;

        cfg.printer = queue;
        cfg.model = printer.model;
        cfg.device = networkDevice(host);
        cfg.save();
        out() << QStringLiteral("Configuration saved: %1").arg(Config::configFilePath())
              << Qt::endl;
        return cmdCheck();
    }

    // A printer on USB is the simpler and faster path — no pairing, no RFCOMM
    // service, no custom backend. Prefer it when one is plugged in.
    if (mac.isEmpty() && !p.isSet(QStringLiteral("bluetooth"))) {
        const QList<UsbPrinter> usb = scanUsbPrinters();
        if (!usb.isEmpty()) {
            const UsbPrinter &printer = usb.first();
            out() << QStringLiteral("Found on USB: %1").arg(printer.model) << Qt::endl;

            const QString queue = p.value(QStringLiteral("queue"));
            QStringList command = systemSetupCommandUsb(printer.uri, printer.model, queue,
                                                        qEnvironmentVariable("USER"));
            out() << QStringLiteral("System setup (needs administrator rights) …") << Qt::endl;
            QProcess process;
            process.setProcessChannelMode(QProcess::ForwardedChannels);
            if (::geteuid() == 0) {
                const QString program = command.takeFirst();
                process.start(program, command);
            } else {
                process.start(QStringLiteral("sudo"), command);
            }
            process.waitForFinished(300000);
            if (process.exitCode() != 0)
                return process.exitCode();

            cfg.printer = queue;
            cfg.model = printer.model;
            cfg.device = printer.devicePath;
            cfg.save();
            out() << QStringLiteral("Configuration saved: %1").arg(Config::configFilePath())
                  << Qt::endl;
            return cmdCheck();
        }
    }

    if (mac.isEmpty() && !cfg.mac.isEmpty())
        mac = cfg.mac;
    if (mac.isEmpty()) {
        out() << QStringLiteral("Searching for printers (12 s) …") << Qt::endl;
        const QList<Device> devices = scanForPrinters(12);
        if (devices.isEmpty()) {
            err() << QStringLiteral("No P-touch found. Switch the printer on.") << Qt::endl;
            return 1;
        }
        for (int i = 0; i < devices.size(); ++i)
            out() << QStringLiteral("  %1) %2  %3").arg(i + 1).arg(devices.at(i).mac,
                                                                  devices.at(i).name)
                  << Qt::endl;
        int choice = 1;
        if (devices.size() > 1) {
            out() << QStringLiteral("Pick one [1-%1]: ").arg(devices.size());
            out().flush();
            std::string line;
            std::getline(std::cin, line);
            choice = QString::fromStdString(line).trimmed().toInt();
            if (choice < 1 || choice > devices.size())
                choice = 1;
        }
        mac = devices.at(choice - 1).mac;
        model = devices.at(choice - 1).model;
        out() << QStringLiteral("-> %1 (%2)").arg(mac, model) << Qt::endl;
    }

    const SetupState before = checkSetup();
    if (!before.paired) {
        out() << QStringLiteral("Pairing …") << Qt::endl;
        QString log;
        if (!pairDevice(mac, &log)) {
            err() << log << Qt::endl << QStringLiteral("Pairing failed.") << Qt::endl;
            return 1;
        }
    }

    const QString queue = p.value(QStringLiteral("queue"));
    QStringList command = systemSetupCommand(mac, model, queue,
                                             qEnvironmentVariable("USER"), channel);
    out() << QStringLiteral("System setup (needs administrator rights) …") << Qt::endl;

    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    if (::geteuid() == 0) {
        const QString program = command.takeFirst();
        process.start(program, command);
    } else {
        process.start(QStringLiteral("sudo"), command);
    }
    process.waitForFinished(300000);
    if (process.exitCode() != 0)
        return process.exitCode();

    cfg.printer = queue;
    cfg.mac = mac;
    cfg.model = model;
    cfg.save();
    out() << QStringLiteral("Configuration saved: %1").arg(Config::configFilePath())
          << Qt::endl;
    return cmdCheck();
}

// Undocumented helper: produces the screenshots used in the README and in the
// AppStream metadata, so they can be regenerated instead of being taken by hand.
int cmdScreenshot(const QStringList &args)
{
    const QString target = args.value(1, QStringLiteral("screenshot.png"));

    MainWindow window;
    window.resize(1040, 660);
    window.demoContent();
    window.show();
    QApplication::processEvents();
    QApplication::processEvents();

    const QPixmap shot = window.grab();
    if (!shot.save(target)) {
        err() << QStringLiteral("could not write %1").arg(target) << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("%1 (%2×%3)").arg(target).arg(shot.width()).arg(shot.height())
          << Qt::endl;
    return 0;
}

int cmdSetupSystem(const QStringList &args)
{
    QCommandLineParser p;
    p.addOption({QStringLiteral("mac"), QStringLiteral("address"), QStringLiteral("mac")});
    p.addOption({QStringLiteral("usb"), QStringLiteral("USB device URI"),
                 QStringLiteral("uri")});
    p.addOption({QStringLiteral("model"), QStringLiteral("model"), QStringLiteral("model"),
                 QString()});
    p.addOption({QStringLiteral("queue"), QStringLiteral("print queue"),
                 QStringLiteral("name"), QString::fromLatin1(DefaultQueue)});
    p.addOption({QStringLiteral("index"), QStringLiteral("RFCOMM index"),
                 QStringLiteral("n"), QStringLiteral("0")});
    p.addOption({QStringLiteral("channel"),
                 QStringLiteral("RFCOMM channel (1-30), or \"auto\" to ask the printer"),
                 QStringLiteral("n"), QStringLiteral("auto")});
    p.addOption({QStringLiteral("owner"), QStringLiteral("user allowed to use the port"),
                 QStringLiteral("name"), QString()});
    p.addHelpOption();
    p.process(args);

    const auto log = [](const QString &line) { out() << line << Qt::endl; out().flush(); };

    if (!p.value(QStringLiteral("usb")).isEmpty()) {
        return installSystemUsb(p.value(QStringLiteral("usb")),
                                p.value(QStringLiteral("model")),
                                p.value(QStringLiteral("queue")),
                                p.value(QStringLiteral("owner")), log);
    }
    if (p.value(QStringLiteral("mac")).isEmpty()) {
        err() << QStringLiteral("give either --mac or --usb") << Qt::endl;
        return 2;
    }
    int channel = 0;
    if (!parseChannel(p.value(QStringLiteral("channel")), &channel))
        return 2;
    return installSystem(p.value(QStringLiteral("mac")), p.value(QStringLiteral("model")),
                         p.value(QStringLiteral("queue")),
                         p.value(QStringLiteral("index")).toInt(),
                         channel,
                         p.value(QStringLiteral("owner")), log);
}

int cmdDiagnostics(const QStringList &args)
{
    // "ptouch-studio diagnostics"            → print to stdout
    // "ptouch-studio diagnostics report.txt" → write to that file
    // "ptouch-studio diagnostics --out FILE" → ditto
    QString target;
    for (int i = 1; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QStringLiteral("--out") || a == QStringLiteral("-o"))
            target = args.value(++i);
        else if (!a.startsWith(QLatin1Char('-')))
            target = a;
    }

    const QString report = log::collectDiagnostics();

    if (target.isEmpty()) {
        out() << report;
        return 0;
    }
    QFile f(target);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        err() << QStringLiteral("cannot write %1: %2").arg(target, f.errorString()) << Qt::endl;
        return 1;
    }
    f.write(report.toUtf8());
    err() << QStringLiteral("diagnostics written to %1").arg(target) << Qt::endl;
    return 0;
}

} // namespace

QString usage()
{
    return QStringLiteral(
        "%1 %2 — labels for Brother P-touch tape cassettes\n"
        "\n"
        "Usage:\n"
        "  ptouch-studio                     start the interface\n"
        "  ptouch-studio print \"text\" …      print a label\n"
        "  ptouch-studio status [--json]     loaded tape and readiness\n"
        "  ptouch-studio scan                look for P-touch devices\n"
        "  ptouch-studio reset               clear a pending error state\n"
        "  ptouch-studio setup               set up the printer\n"
        "      [--channel N|auto]            RFCOMM channel; auto asks the printer\n"
        "  ptouch-studio check               check the setup\n"
        "  ptouch-studio channels [address]  list the printer's Bluetooth services\n"
        "  ptouch-studio diagnostics [file]  collect a full report for bug reports\n"
        "\n"
        "\"ptouch-studio print --help\" lists the layout options and shows how to print runs of labels.\n")
        .arg(QStringLiteral(PTOUCH_APP_NAME), QStringLiteral(PTOUCH_VERSION));
}

int runCli(const QStringList &arguments)
{
    const QString command = arguments.value(1);

    if (command == QStringLiteral("status"))       return cmdStatus(arguments.mid(1));
    if (command == QStringLiteral("print"))        return cmdPrint(arguments.mid(1));
    if (command == QStringLiteral("check"))        return cmdCheck();
    if (command == QStringLiteral("channels"))     return cmdChannels(arguments.mid(1));
    if (command == QStringLiteral("scan"))         return cmdScan();
    if (command == QStringLiteral("reset"))        return cmdReset(arguments.mid(1));
    if (command == QStringLiteral("setup"))        return cmdSetup(arguments.mid(1));
    if (command == QStringLiteral("setup-system")) return cmdSetupSystem(arguments.mid(1));
    if (command == QStringLiteral("diagnostics"))  return cmdDiagnostics(arguments.mid(1));
    if (command == QStringLiteral("screenshot"))   return cmdScreenshot(arguments.mid(1));

    out() << usage();
    return command.isEmpty() || command == QStringLiteral("--help")
           || command == QStringLiteral("-h") ? 0 : 2;
}

} // namespace ptouch
