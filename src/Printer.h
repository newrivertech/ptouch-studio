// Handing a job to CUPS and following it through to the end.
//
// The job is not done when `lp` returns — the label still has to travel over the
// link and through the tape feed. The interface needs that real end so nobody
// hits Print several times thinking nothing happened. Over Bluetooth the CUPS
// backend waits for the printer; on the network the queue is empty a second
// after `lp`, so there the printer itself is asked (`device` = snmp://host)
// until it is idle again. Without a network device the queue alone decides.
#pragma once

#include <QElapsedTimer>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "Engine.h"
#include "Status.h"

#include <functional>
#include <optional>

namespace ptouch {

class PrintJob : public QObject {
    Q_OBJECT
public:
    explicit PrintJob(QObject *parent = nullptr);

    void start(const Spec &spec, const Layout &layout, const QString &printer,
               const QString &device = QString());
    // A run of labels as one job; all layouts share one length (see Batch.h).
    void start(const QList<Spec> &specs, const QList<Layout> &layouts, const QString &printer,
               const QString &device = QString());
    bool running() const { return m_timer.isActive(); }

    // Takes the job out of the queue. That works for as long as CUPS still
    // holds it — a printer that is off, a queue that is busy. Once the data is
    // with the printer nothing can call it back; then this returns false and
    // says so through progress(), and the job runs its course.
    bool cancel();

signals:
    void progress(const QString &message);
    void finished(bool ok, const QString &message);

private:
    void poll();
    void pollPrinter();
    QString what() const;
    void succeed(const QString &note = QString());
    void done(bool ok, const QString &message);

    QTimer m_timer;
    QString m_printer;
    QStringList m_jobIds;    // one job, or the chained parts of a split run
    QStringList m_pdfPaths;
    QString m_device;
    double m_tapeMm = 0;                 // length of the whole job
    std::optional<PrintWatch> m_watch;   // set once the queue has let the job go
    QElapsedTimer m_watchClock;
    int m_elapsed = 0;
    int m_copies = 1;
};

// Blocking variant for the command line: prints and waits for completion.
struct PrintResult {
    bool ok = false;
    QString message;
    int lengthPt = 0;
};
// What a queue lets a job choose, as `lpoptions -p queue -l` lists it. Models
// differ: a PT-P950NW has half cut, "cut every" and three resolutions, a
// PT-P710BT none of them. Nothing a queue does not list is offered or sent.
struct QueueOptions {
    QMap<QString, QStringList> choices;    // option -> its values, in the queue's order
    QMap<QString, QString> defaults;       // option -> the value marked as default

    bool has(const QString &option) const { return choices.contains(option); }
    bool offers(const QString &option, const QString &value) const
    {
        return choices.value(option).contains(value);
    }
    int maxCutEvery() const;               // largest "cut every N" a run can ask for
    int maxCutLabel() const;               // largest value of the queue's own counter
    QStringList resolutions() const { return choices.value(QStringLiteral("Resolution")); }
    // The queue's value for "standard", "high", "draft" or one of its own names;
    // empty when it has nothing of the kind. High is the choice with the finer
    // step along the tape (360x720dpi), draft the one with the coarser.
    QString resolution(const QString &wanted) const;
};
QueueOptions parseQueueOptions(const QString &lpoptionsOutput);
QueueOptions queueOptions(const QString &printer);

// Two things the driver offers did not hold up on a PT-P950NW (2026-12-10) and
// are kept out of reach unless PTOUCH_EXPERIMENTAL=1 is set:
//
//   chain printing   the job that followed a chained one lost its print — four
//                    times out of four; why is not known
//   cut every N      the printer's counter takes the leader for a label (four
//                    labels cut every two came out as 1 / 2+3 / 4), and splitting
//                    the run into chained jobs runs into the line above
//
// The resolution choice is not among them. Two 360x720 dpi labels came out blank
// there, but both followed a chained job; printed on its own the same label was
// fine and of the right length.
bool experimentalOptions();

// A run cut after every N labels does not go out as one job. The printer's own
// counter ("cut every") takes the blank leader at the start of a job for a
// label, so four labels cut every two came out as 1 / 2+3 / 4. Instead the run
// is split into jobs of N labels that are chained: a chained job is neither fed
// nor cut at its end, the next one cuts it off and starts without a leader.
// Within each part the counter is set so that its one cut falls at the end:
// N for a chained part, N + 1 for the first, which has the leader in front.
struct JobPart {
    int first = 0;        // index of its first label
    int count = 0;        // labels in it
    int cutLabel = 0;     // value for the printer's counter, 0 = leave it alone
    bool chain = false;   // not fed and cut at its end: another part follows
    bool split = false;   // one of several parts
};
QList<JobPart> planJobParts(int labels, const Spec &spec, const QueueOptions &queue);

// The arguments `lp` gets for a job, or for one part of a split run. Declared
// here for the tests.
QStringList lpArguments(const Spec &spec, const PageSize &page, const QString &printer,
                        const QString &pdfPath, int copies, int pages,
                        const QueueOptions &queue, const JobPart *part = nullptr);

// lp, lpstat and cancel go through this. Tests replace it so that no job ever
// reaches a queue; `exitCode` may be null. An empty function restores the real one.
using CommandRunner =
    std::function<QString(const QString &program, const QStringList &args, int *exitCode)>;
void setCommandRunner(CommandRunner runner);
// For the other places that run lpstat and lpoptions (Config): the stand-in's
// answer where a test has set one, false where the real program is to be run.
bool runThroughCommandRunner(const QString &program, const QStringList &args, QString *output);

PrintResult printAndWait(const Spec &spec, const Layout &layout, const QString &printer,
                         const QString &device = QString(), int timeoutSeconds = 180);
PrintResult printAndWait(const QList<Spec> &specs, const QList<Layout> &layouts,
                         const QString &printer, const QString &device = QString(),
                         int timeoutSeconds = 180);

} // namespace ptouch
