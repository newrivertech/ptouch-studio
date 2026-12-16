#include "Printer.h"

#include "Log.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QThread>

namespace ptouch {
namespace {

constexpr int PollIntervalMs = 1000;
constexpr int TimeoutSeconds = 180;
// Asking the printer is one datagram each way, so it can be done more often
// than asking CUPS — and the answer must not hold up the interface for long.
constexpr int WatchIntervalMs = 500;
constexpr int WatchReplyMs = 700;

double jobTapeMm(const PageSize &page, int labels)
{
    return page.heightPt / PtPerMm * labels;
}

QString deliveredOnly(const QString &reason)
{
    return QStringLiteral("Job delivered, but its end could not be confirmed: %1.").arg(reason);
}

CommandRunner &commandRunner()
{
    static CommandRunner runner;
    return runner;
}

QString runCommand(const QString &program, const QStringList &args,
                   int *exitCode = nullptr, int timeoutMs = 20000)
{
    if (commandRunner()) {
        if (exitCode)
            *exitCode = 0;
        return commandRunner()(program, args, exitCode);
    }
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(program, args);
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        if (exitCode)
            *exitCode = -1;
        return {};
    }
    if (exitCode)
        *exitCode = p.exitCode();
    return QString::fromLocal8Bit(p.readAll());
}

// "request id is PT-Label-17 (1 file(s))", wording differs between locales
QString parseJobId(const QString &output)
{
    static const QRegularExpression re(QStringLiteral("(\\S+-\\d+)"));
    const auto m = re.match(output);
    return m.hasMatch() ? m.captured(1) : QString();
}

// The cutter sits a few millimetres behind the print head. Without extra feed the
// tape is cut before the end of the label has travelled that far: the label comes
// out shorter than calculated, and anything drawn near the end is lost. Verified
// on a PT-P710BT — with a frame drawn to the edge, the closing line was missing
// at 0 mm and complete at 5 mm. The amount comes from cutterFeedMm(): it is added
// at both ends, so a label leaves the printer twice that much longer than laid out.

// Cutting is driven by two independent driver options, and both matter:
//
//   AutoCut   cut between pages          (ESC i M, bit 6)
//   AutoEject feed and cut when the job ends, i.e. "noChainPrinting"
//                                        (ESC i K, bit 3)
//
// AutoEject defaults to True in the PPD, so *every* job ends with a cut no
// matter what AutoCut says. Copies therefore have to travel in a single job:
// two jobs mean two job ends, and the tape is cut between them.
//
// Several copies are printed as one continuous strip and cut once at the end:
// each cut costs the 20-odd millimetres the tape needs to travel from head to
// cutter, so cutting per label can waste more tape than the labels use.
} // namespace

int QueueOptions::maxCutLabel() const
{
    int most = 0;
    for (const QString &value : choices.value(QStringLiteral("CutLabel")))
        most = std::max(most, value.toInt());
    return most;
}

// One less than the counter reaches: the first part of a split run needs N + 1.
// And nothing without chain printing, which is what joins the parts.
int QueueOptions::maxCutEvery() const
{
    if (!experimentalOptions())
        return 0;
    return has(QStringLiteral("AutoEject")) ? std::max(0, maxCutLabel() - 1) : 0;
}

QList<JobPart> planJobParts(int labels, const Spec &spec, const QueueOptions &queue)
{
    const int every = std::min(spec.cutEvery, queue.maxCutEvery());
    if (!spec.autocut || every < 2 || labels <= every)
        return {JobPart{0, labels, 0, false, false}};

    QList<JobPart> parts;
    for (int first = 0; first < labels; first += every) {
        JobPart part;
        part.first = first;
        part.count = std::min(every, labels - first);
        part.cutLabel = first == 0 ? every + 1 : every;
        part.chain = first + part.count < labels;
        part.split = true;
        parts << part;
    }
    return parts;
}

bool experimentalOptions()
{
    return qEnvironmentVariableIntValue("PTOUCH_EXPERIMENTAL") == 1;
}

QString QueueOptions::resolution(const QString &wanted) const
{
    const QStringList all = resolutions();
    const QString name = wanted.trimmed().toLower();
    if (all.contains(name))
        return name;
    if (name == QLatin1String("standard"))
        return defaults.value(QStringLiteral("Resolution"));
    if (name != QLatin1String("high") && name != QLatin1String("draft"))
        return {};
    // "360x720dpi": across the tape, then along it.
    static const QRegularExpression twoAxes(QStringLiteral("^(\\d+)x(\\d+)dpi$"));
    for (const QString &value : all) {
        const auto m = twoAxes.match(value);
        if (!m.hasMatch())
            continue;
        const bool finer = m.captured(2).toInt() > m.captured(1).toInt();
        if (finer == (name == QLatin1String("high")))
            return value;
    }
    return {};
}

// "HalfCut/Half Cut (Crack & Peel): *True False" — the default carries the star.
QueueOptions parseQueueOptions(const QString &lpoptionsOutput)
{
    QueueOptions options;
    const QStringList lines = lpoptionsOutput.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0)
            continue;
        // Always "Keyword/Readable name:". Anything else is an error message.
        const QString head = line.left(colon);
        const QString name = head.section(QLatin1Char('/'), 0, 0).trimmed();
        if (!head.contains(QLatin1Char('/')) || name.isEmpty() || name.contains(QLatin1Char(' ')))
            continue;
        QStringList values;
        const QStringList words = line.mid(colon + 1).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (QString word : words) {
            if (word.startsWith(QLatin1Char('*'))) {
                word.remove(0, 1);
                options.defaults.insert(name, word);
            }
            values << word;
        }
        options.choices.insert(name, values);
    }
    return options;
}

QueueOptions queueOptions(const QString &printer)
{
    int code = 0;
    const QString out = runCommand(QStringLiteral("lpoptions"),
                                   {QStringLiteral("-p"), printer, QStringLiteral("-l")}, &code);
    return code == 0 ? parseQueueOptions(out) : QueueOptions();
}

QStringList lpArguments(const Spec &spec, const PageSize &page, const QString &printer,
                        const QString &pdfPath, int copies, int pages,
                        const QueueOptions &queue, const JobPart *part)
{
    const int sheets = std::max(1, copies) * std::max(1, pages);
    const bool split = part && part->split;
    // A single label has no "between" to cut; a run of copies stays joined and
    // is severed once, when the job ends — unless separate labels were asked
    // for. A part of a split run cuts by the printer's counter, set so that the
    // one cut falls at the part's end.
    // A tube is the exception: one label goes out without that cut, or the
    // printer severs its blank leader (23 mm) ahead of a long label and throws
    // it away. Uncut, leader and label are one piece, cut once at the job's end.
    const Tape *medium = tapeFor(spec.tapeMm);
    const bool tube = medium && medium->tube;
    const bool cutBetween = spec.autocut
                            && (tube && sheets == 1 ? false
                                                    : sheets == 1 || spec.cutEvery == 1 || split);
    // Chain printing asked for by name holds back the end of the whole run;
    // between the parts of a split run it is what joins them.
    const bool chainAsked = spec.chain && experimentalOptions();
    const bool eject = spec.autocut && !(split ? part->chain || chainAsked : chainAsked);
    const auto flag = [](bool on) { return on ? QStringLiteral("True") : QStringLiteral("False"); };
    // Mirroring is already baked into the PDF so the preview stays truthful.
    QStringList args = {
        QStringLiteral("-d"), printer,
        QStringLiteral("-n"), QString::number(std::max(1, copies)),
        QStringLiteral("-o"), QStringLiteral("PageSize=Custom.%1x%2")
                                  .arg(page.widthPt).arg(page.heightPt),
        QStringLiteral("-o"), QStringLiteral("MirrorPrint=False"),
        // The page is as wide as the print head, which on wide tape is
        // narrower than the cassette. The driver's own check would reject
        // that — we ask the printer for the tape width ourselves, before
        // every job, which is the better guard anyway.
        QStringLiteral("-o"), QStringLiteral("RequireMatchingLabelSize=False"),
        QStringLiteral("-o"), QStringLiteral("ExtraMargin=%1mm").arg(cutterFeedMm(spec.model)),
        QStringLiteral("-o"), QStringLiteral("AutoCut=%1").arg(flag(cutBetween)),
        // Without this the tape is cut at the end of the job even when the
        // user asked for no cut at all.
        QStringLiteral("-o"), QStringLiteral("AutoEject=%1").arg(flag(eject))};

    // What follows exists on some models only, and each is said outright where
    // it does: a default left alone is a default someone may have changed.
    if (queue.has(QStringLiteral("CutLabel"))) {
        // Where every label is cut off, the count is 1, as Brother's reference
        // has it for ESC i A ("default is 1, cut each label; 00h: the label
        // will not be cut"). The printer cut the same with 0 - leader, half
        // cut, label, full cut, label, seen with both on 12 mm tape - but the
        // document is what other firmware will have been written from. A tube
        // keeps the 0 it was tried with until 1 has been on a tube as well.
        // Without a cut between labels the count says nothing: 0.
        const int counter = split ? std::min(part->cutLabel, queue.maxCutLabel())
                                  : (cutBetween && !tube ? 1 : 0);
        args << QStringLiteral("-o") << QStringLiteral("CutLabel=%1").arg(counter);
    }
    // A tube has no backing to leave whole, and prints at the standard
    // resolution only — the others are for laminated tape, says Brother.
    if (queue.has(QStringLiteral("HalfCut")))
        args << QStringLiteral("-o")
             << QStringLiteral("HalfCut=%1").arg(flag(spec.halfCut && !tube));
    if (!spec.resolution.isEmpty() && !tube
        && queue.offers(QStringLiteral("Resolution"), spec.resolution))
        args << QStringLiteral("-o") << QStringLiteral("Resolution=%1").arg(spec.resolution);

    args << pdfPath;
    return args;
}

namespace {

QString tempPdfPath()
{
    QTemporaryFile tmp(QDir::tempPath() + QStringLiteral("/ptouch-XXXXXX.pdf"));
    tmp.setAutoRemove(false);
    tmp.open();
    const QString path = tmp.fileName();
    tmp.close();
    return path;
}

QString queueTrouble(const QString &printer)
{
    const QString out = runCommand(QStringLiteral("lpstat"), {QStringLiteral("-p"), printer});
    if (!out.contains(QStringLiteral("disabled")) && !out.contains(QStringLiteral("deaktiviert")))
        return {};
    // The backend's last error becomes the queue's state message, the indented
    // line under the printer. A wrong RFCOMM channel is fixed by the setup, which
    // re-enables the queue as well — sending the user to cupsenable would not help.
    for (const QString &line : out.split(QLatin1Char('\n'))) {
        if (line.contains(QStringLiteral("wrong RFCOMM channel")))
            return line.trimmed();
    }
    return QStringLiteral("The queue was stopped because the printer could not be "
                          "reached. Re-enable it with \"cupsenable %1\".").arg(printer);
}

bool anyStillQueued(const QString &printer, const QStringList &jobIds)
{
    if (jobIds.isEmpty())
        return false;
    const QString out = runCommand(QStringLiteral("lpstat"),
                                   {QStringLiteral("-W"), QStringLiteral("not-completed"),
                                    QStringLiteral("-o"), printer});
    for (const QString &id : jobIds)
        if (out.contains(id))
            return true;
    return false;
}

// What went to the queue: one job, or the chained parts of a split run.
struct Submitted {
    QStringList jobIds;
    QStringList pdfs;
    PageSize page{0, 0};
    int labels = 0;
    QString error;   // lp refused; whatever had been queued before is cancelled
};

Submitted submitJobs(const QList<Spec> &specs, const QList<Layout> &layouts,
                     const QString &printer)
{
    Submitted sent;
    const Spec &spec = specs.first();
    const QueueOptions queue = queueOptions(printer);

    // Splitting works on labels, so copies that lp would make are laid out here.
    QList<Spec> labelSpecs = specs;
    QList<Layout> labelLayouts = layouts;
    int copies = std::max(1, spec.copies);
    const int every = std::min(spec.cutEvery, queue.maxCutEvery());
    if (spec.autocut && every >= 2 && copies > 1 && int(specs.size()) * copies > every) {
        labelSpecs.clear();
        labelLayouts.clear();
        for (int i = 0; i < specs.size(); ++i)
            for (int c = 0; c < copies; ++c) {
                labelSpecs << specs.at(i);
                labelLayouts << layouts.at(i);
            }
        copies = 1;
    }
    sent.labels = int(labelSpecs.size()) * copies;

    const QList<JobPart> parts = planJobParts(int(labelSpecs.size()) * copies, spec, queue);
    for (const JobPart &part : parts) {
        const QString pdf = tempPdfPath();
        sent.pdfs << pdf;
        const QList<Spec> partSpecs = part.split ? labelSpecs.mid(part.first, part.count) : labelSpecs;
        const QList<Layout> partLayouts = part.split ? labelLayouts.mid(part.first, part.count)
                                                     : labelLayouts;
        sent.page = writePdf(pdf, partSpecs, partLayouts);
        const QStringList args = lpArguments(spec, sent.page, printer, pdf, copies,
                                             int(partSpecs.size()), queue, &part);
        log::field(QStringLiteral("page size"),
                   QStringLiteral("%1 x %2 pt").arg(sent.page.widthPt).arg(sent.page.heightPt));
        log::field(QStringLiteral("pdf"),
                   QStringLiteral("%1 (%2 bytes)").arg(pdf).arg(QFileInfo(pdf).size()));
        log::field(QStringLiteral("lp"), args.join(QLatin1Char(' ')));

        int code = 0;
        const QString out = runCommand(QStringLiteral("lp"), args, &code);
        log::field(QStringLiteral("lp exit"), QString::number(code));
        log::block(QStringLiteral("lp output"), out);
        if (code != 0) {
            // Half a run is worse than none: take back what is still waiting.
            for (const QString &id : std::as_const(sent.jobIds))
                runCommand(QStringLiteral("cancel"), {id});
            sent.error = out.trimmed().isEmpty() ? QStringLiteral("lp refused the job.")
                                                 : out.trimmed();
            return sent;
        }
        const QString id = parseJobId(out);
        log::field(QStringLiteral("job id"), id.isEmpty() ? QStringLiteral("(none)") : id);
        if (!id.isEmpty())
            sent.jobIds << id;
    }
    return sent;
}

} // namespace

bool runThroughCommandRunner(const QString &program, const QStringList &args, QString *output)
{
    if (!commandRunner())
        return false;
    int code = 0;
    const QString out = commandRunner()(program, args, &code);
    if (output)
        *output = out;
    return true;
}

void setCommandRunner(CommandRunner runner)
{
    commandRunner() = std::move(runner);
}

PrintJob::PrintJob(QObject *parent) : QObject(parent)
{
    m_timer.setInterval(PollIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &PrintJob::poll);
}

void PrintJob::start(const Spec &spec, const Layout &layout, const QString &printer,
                     const QString &device)
{
    start(QList<Spec>{spec}, QList<Layout>{layout}, printer, device);
}

void PrintJob::start(const QList<Spec> &specs, const QList<Layout> &layouts,
                     const QString &printer, const QString &device)
{
    if (running() || specs.isEmpty())
        return;
    const Spec &spec = specs.first();
    if (printer.isEmpty()) {
        emit finished(false, QStringLiteral("No print queue configured."));
        return;
    }

    m_printer = printer;
    m_elapsed = 0;
    m_device = device;
    m_watch.reset();
    m_timer.setInterval(PollIntervalMs);

    log::section(QStringLiteral("print job"));
    log::field(QStringLiteral("queue"), printer);
    log::field(QStringLiteral("tape"), QStringLiteral("%1 mm").arg(spec.tapeMm));
    emit progress(QStringLiteral("Submitting job …"));

    const Submitted sent = submitJobs(specs, layouts, printer);
    m_pdfPaths = sent.pdfs;
    m_jobIds = sent.jobIds;
    m_copies = sent.labels;   // labels leaving the printer
    m_tapeMm = jobTapeMm(sent.page, m_copies);
    log::field(QStringLiteral("labels / autocut"),
               QStringLiteral("%1 / %2").arg(m_copies).arg(spec.autocut ? "on" : "off"));
    if (!sent.error.isEmpty()) {
        done(false, sent.error);
        return;
    }
    emit progress(what() + QStringLiteral(" …"));
    m_timer.start();
}

// "Printing 5 labels, about 320 mm of tape"
QString PrintJob::what() const
{
    return m_copies > 1 ? QStringLiteral("Printing %1 labels, about %2 mm of tape")
                              .arg(m_copies).arg(m_tapeMm, 0, 'f', 0)
                        : QStringLiteral("Printing");
}

bool PrintJob::cancel()
{
    if (!running())
        return false;
    if (m_watch || !anyStillQueued(m_printer, m_jobIds)) {
        emit progress(QStringLiteral("Too late to cancel — the job is already with the printer."));
        return false;
    }
    // A split run is several jobs; those already through cannot be called back.
    const QString before = runCommand(QStringLiteral("lpstat"),
                                      {QStringLiteral("-W"), QStringLiteral("not-completed"),
                                       QStringLiteral("-o"), m_printer});
    int waiting = 0;
    QString out;
    for (const QString &id : std::as_const(m_jobIds)) {
        if (!before.contains(id))
            continue;
        ++waiting;
        out += runCommand(QStringLiteral("cancel"), {id});
    }
    log::block(QStringLiteral("cancel output"), out);
    if (anyStillQueued(m_printer, m_jobIds)) {
        emit progress(QStringLiteral("The queue did not let go of the job: %1")
                          .arg(out.trimmed().isEmpty() ? QStringLiteral("no reason given")
                                                       : out.trimmed()));
        return false;
    }
    const int gone = int(m_jobIds.size()) - waiting;
    done(true, gone == 0
                   ? QStringLiteral("Canceled — the job was taken out of the queue before it "
                                    "reached the printer.")
                   : QStringLiteral("Canceled the rest — %1 of %2 parts of the run had already "
                                    "gone to the printer.").arg(gone).arg(m_jobIds.size()));
    return true;
}

void PrintJob::poll()
{
    if (m_watch) {
        pollPrinter();
        return;
    }
    m_elapsed += PollIntervalMs / 1000;

    if (anyStillQueued(m_printer, m_jobIds)) {
        if (m_elapsed >= 20)
            emit progress(QStringLiteral("Printer has not responded for %1 s — switched on? "
                                         "The job can still be canceled.").arg(m_elapsed));
        else if (m_elapsed >= 3)
            emit progress(QStringLiteral("%1 … waiting in the queue, %2 s")
                              .arg(what()).arg(m_elapsed));
        if (m_elapsed >= TimeoutSeconds)
            done(false, QStringLiteral("The job has been queued for %1 s. Is the printer "
                                       "switched on and in range?").arg(m_elapsed));
        return;
    }

    const QString trouble = queueTrouble(m_printer);
    if (!trouble.isEmpty()) {
        done(false, trouble);
        return;
    }
    log::field(QStringLiteral("queue drained after"), QStringLiteral("%1 s").arg(m_elapsed));
    if (!isNetworkDevice(m_device)) {
        succeed();
        return;
    }
    // The data is with the printer; now follow the printer itself.
    m_watch.emplace(printWatchTimeoutMs(m_tapeMm));
    m_watchClock.start();
    m_timer.setInterval(WatchIntervalMs);
    pollPrinter();
}

void PrintJob::pollPrinter()
{
    const int elapsed = int(m_watchClock.elapsed());
    switch (m_watch->feed(queryStatus(m_device, WatchReplyMs), elapsed)) {
    case PrintWatch::State::Waiting:
        emit progress(QStringLiteral("%1 … %2 s").arg(what()).arg(elapsed / 1000));
        return;
    case PrintWatch::State::Done:
        log::field(QStringLiteral("printer idle after"), QStringLiteral("%1 ms").arg(elapsed));
        succeed();
        return;
    case PrintWatch::State::Failed:
        done(false, QStringLiteral("The printer reports: %1.").arg(m_watch->message()));
        return;
    case PrintWatch::State::GaveUp:
        succeed(deliveredOnly(m_watch->message()));
        return;
    }
}

void PrintJob::succeed(const QString &note)
{
    if (!note.isEmpty())
        done(true, note);
    else
        done(true, m_copies > 1 ? QStringLiteral("%1 labels printed.").arg(m_copies)
                                : QStringLiteral("Label printed."));
}

void PrintJob::done(bool ok, const QString &message)
{
    log::field(QStringLiteral("result"),
               (ok ? QStringLiteral("ok — ") : QStringLiteral("FAILED — ")) + message);
    m_timer.stop();
    m_watch.reset();
    for (const QString &pdf : std::as_const(m_pdfPaths))
        QFile::remove(pdf);
    m_pdfPaths.clear();
    emit finished(ok, message);
}

PrintResult printAndWait(const Spec &spec, const Layout &layout, const QString &printer,
                         const QString &device, int timeoutSeconds)
{
    return printAndWait(QList<Spec>{spec}, QList<Layout>{layout}, printer, device,
                        timeoutSeconds);
}

PrintResult printAndWait(const QList<Spec> &specs, const QList<Layout> &layouts,
                         const QString &printer, const QString &device, int timeoutSeconds)
{
    PrintResult result;
    if (specs.isEmpty() || specs.size() != layouts.size()) {
        result.message = QStringLiteral("Nothing to print.");
        return result;
    }
    if (printer.isEmpty()) {
        result.message = QStringLiteral("No print queue configured. "
                                        "Run \"ptouch-studio setup\" first.");
        return result;
    }

    log::section(QStringLiteral("print job (cli)"));
    log::field(QStringLiteral("queue"), printer);
    const Submitted sent = submitJobs(specs, layouts, printer);
    const PageSize page = sent.page;
    result.lengthPt = page.heightPt;
    const auto removePdfs = [&sent] {
        for (const QString &pdf : sent.pdfs)
            QFile::remove(pdf);
    };
    if (!sent.error.isEmpty()) {
        removePdfs();
        result.message = sent.error;
        return result;
    }

    QElapsedTimer timer;
    timer.start();
    while (anyStillQueued(printer, sent.jobIds) && timer.elapsed() < timeoutSeconds * 1000)
        QThread::msleep(500);
    removePdfs();

    const QString trouble = queueTrouble(printer);
    if (!trouble.isEmpty()) {
        result.message = trouble;
        log::field(QStringLiteral("result"), QStringLiteral("FAILED — ") + trouble);
        return result;
    }
    if (anyStillQueued(printer, sent.jobIds)) {
        result.message = QStringLiteral("Job is still queued — is the printer switched on?");
        log::field(QStringLiteral("result"), QStringLiteral("FAILED — still queued"));
        return result;
    }

    result.message = sent.labels > 1 ? QStringLiteral("%1 labels printed").arg(sent.labels)
                                     : QStringLiteral("label printed");
    if (isNetworkDevice(device)) {
        // The data is with the printer; now follow the printer itself.
        PrintWatch watch(printWatchTimeoutMs(jobTapeMm(page, sent.labels)));
        QElapsedTimer clock;
        clock.start();
        while (watch.feed(queryStatus(device, WatchReplyMs), int(clock.elapsed()))
               == PrintWatch::State::Waiting)
            QThread::msleep(WatchIntervalMs);
        log::field(QStringLiteral("printer watched for"),
                   QStringLiteral("%1 ms").arg(clock.elapsed()));
        if (watch.state() == PrintWatch::State::Failed) {
            result.message = QStringLiteral("The printer reports: %1.").arg(watch.message());
            log::field(QStringLiteral("result"), QStringLiteral("FAILED — ") + result.message);
            return result;
        }
        if (watch.state() == PrintWatch::State::GaveUp)
            result.message = deliveredOnly(watch.message());
    }
    result.ok = true;
    log::field(QStringLiteral("result"), QStringLiteral("ok — ") + result.message);
    return result;
}

} // namespace ptouch
