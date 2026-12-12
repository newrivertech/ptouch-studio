// Reading the printer status — costs no tape.
//
// A P-touch replies to `ESC i S` with 32 status bytes; byte 10 holds the width of
// the inserted tape in millimetres. Documented in Brother's "Raster Command
// Reference" for the PT-P700 series. Over Bluetooth and USB that dialogue runs on
// the device node; a printer on the network publishes the same 32 bytes over SNMP.
#pragma once

#include <QObject>
#include <QString>
#include <QList>
#include <QStringList>
#include <QThread>

namespace ptouch {

struct Status {
    bool ok = false;             // printer ready, tape inserted, no errors
    int tapeMm = 0;              // as the printer says it: whole millimetres
    int mediaCode = 0;           // byte 11: tape, tube, …
    QString mediaType;
    // Bytes 24 and 25: the cassette's tape and text colour as Brother numbers
    // them (Raster Command Reference, tables 8 and 9); 0 when not reported. A
    // heat-shrink tube says 70h, "white", whatever its colour.
    int tapeColour = 0;
    int textColour = 0;
    // What is loaded, as the layout knows it: 5.8 for a tube reported as 6 mm.
    // 0 when nothing is loaded or the medium is one there are no figures for.
    double widthMm() const;
    QStringList errors;
    // Byte 18 is the kind of reply (0 = answer to a request, 1 = print finished,
    // 2 = error, 6 = phase change), byte 19 says whether the machine is printing.
    // Mixing the two up makes an idle printer look busy.
    int statusType = 0;
    int phase = 0;               // 0 = waiting for data, 1 = printing
    QString error;               // transport level failure (port, timeout)

    bool printing() const { return phase == 1; }
    bool reportsError() const { return statusType == 2 || !errors.isEmpty(); }
};

constexpr int StatusLength = 32;

// A printer on the network is written as `snmp://host` wherever a device node is
// expected, so configuration, command line and status polling need no second path.
bool isNetworkDevice(const QString &device);
QString networkDevice(const QString &host);   // snmp://host
QString networkHost(const QString &device);   // host, empty for a device node

// Model of the P-touch answering at `host` ("PT-P950NW"); empty when nothing
// answers or the device there is not a Brother P-touch.
QString networkPrinterModel(const QString &host);

// One attempt; opening the port is what establishes the Bluetooth connection.
Status queryStatus(const QString &device, int timeoutMs = 4000);

// Several attempts: after closing, the link needs a moment before it accepts again.
Status queryStatusRetry(const QString &device, int attempts = 3);

Status decodeStatus(const QByteArray &data);

// Follows a printer from "job data delivered" to "label out". CUPS' socket
// backend is finished as soon as the bytes have left, while the machine goes on
// printing, feeding and cutting; only its own status says when that is over.
// Feed it one status reading after the other until it leaves Waiting.
class PrintWatch {
public:
    enum class State {
        Waiting,
        Done,     // printed, the machine is idle again
        Failed,   // the printer reported an error — see message()
        GaveUp    // no answer any more, or still printing at the time limit
    };

    // `quietMs`: how long an idle printer is given to start on the job before
    // idle is taken to mean that it has already finished.
    explicit PrintWatch(int timeoutMs, int quietMs = 2500);

    // `elapsedMs` counts from the moment the job data was delivered.
    State feed(const Status &status, int elapsedMs);
    State state() const { return m_state; }
    QString message() const { return m_message; }

private:
    int m_timeoutMs;
    int m_quietMs;
    State m_state = State::Waiting;
    QString m_message;
    bool m_seenPrinting = false;
    int m_idleInARow = 0;
    int m_missed = 0;
};

// Time limit for a job of this many millimetres of tape, generous enough for the
// slowest machine and resolution.
int printWatchTimeoutMs(double tapeMm);

// open() that gives up after `timeoutMs`. On an RFCOMM port a plain open() never
// fails when the printer is switched off: the kernel hangs the half-open port up
// and tty_open() starts over, paging the printer every five seconds for as long
// as nothing interrupts it. On timeout this returns -1 with *error = ETIMEDOUT;
// otherwise *error is the errno of a failed open().
int openWithTimeout(const QByteArray &path, int flags, int timeoutMs, int *error);

// How long a status query waits for the Bluetooth connection. A printer that is
// on connects within two or three seconds; one page attempt takes about five.
constexpr int ConnectTimeoutMs = 8000;

// A character device that speaks the P-touch protocol.
struct Port {
    QString path;     // /dev/usb/lp0, /dev/rfcomm0 or snmp://host
    QString model;    // from the USB device ID, empty over Bluetooth
    bool usb = false;
};

// Ports worth trying, USB before Bluetooth. USB entries are filtered by their
// IEEE 1284 device ID, so other printers sharing /dev/usb/lp* are left alone.
QList<Port> candidatePorts();

// Sends the reset sequence; clears a pending error state without power-cycling.
bool resetPrinter(const QString &device, QString *error = nullptr);

// Queries in the background so the interface stays responsive.
class StatusWorker : public QThread {
    Q_OBJECT
public:
    explicit StatusWorker(QString device, QObject *parent = nullptr)
        : QThread(parent), m_device(std::move(device)) {}

signals:
    // Deliberately not called finished(): QThread already has a signal of that
    // name, emitted once run() has returned and the thread is really done.
    // Shadowing it means a connect() picks this one up instead, and anything
    // waiting for the thread to end — deleteLater() above all — fires while the
    // thread is still running.
    void ready(const ptouch::Status &status);

protected:
    void run() override;

private:
    QString m_device;
};

} // namespace ptouch
