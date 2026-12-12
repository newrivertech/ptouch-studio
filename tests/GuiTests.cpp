// Tests of the main window, run without a display:
//
//   QT_QPA_PLATFORM=offscreen ./ptouch-gui-tests
//
// The window is the real one. It is driven from inside — MainWindow names
// MainWindowTest a friend — because what matters is what a click leads to: the
// run that Print would send, the label on show, the state of the controls.
//
// Two things the application does on its own have to be kept out of the way.
// It reads and writes its settings, so everything is pointed at a temporary
// directory before it starts. And without a configured printer it opens the
// setup wizard shortly after start, a modal dialog that would swallow whatever
// the test does next; any dialog the test did not ask for is closed again.
#include "Batch.h"
#include "MainWindow.h"
#include "Printer.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QGroupBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>

#include <cmath>
#include <cstdio>

namespace ptouch {

namespace {

int failures = 0;

void check(bool condition, const QString &what)
{
    std::printf("%s  %s\n", condition ? "ok  " : "FAIL", qPrintable(what));
    if (!condition)
        ++failures;
}

const QString ListDialogTitle = QStringLiteral("List of labels");
QString expectedDialog;   // title of the dialog the test is about to open

// Fills in the dialog the next call opens, and accepts it. The dialog runs its
// own event loop, so this has to be arranged before the call that opens it.
void answerListDialog(const QString &text)
{
    expectedDialog = ListDialogTitle;
    QTimer::singleShot(100, qApp, [text] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->windowTitle() != ListDialogTitle) {
            answerListDialog(text);   // something else is in front; try again
            return;
        }
        dialog->findChild<QPlainTextEdit *>()->setPlainText(text);
        expectedDialog.clear();
        dialog->accept();
    });
}

void spin(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

} // namespace

struct MainWindowTest {
    static void listOfLabels(MainWindow &w);
    static void rowsTable(MainWindow &w);
    static void paste(MainWindow &w);
    static void fields(MainWindow &w);
    static void cancel(MainWindow &w);
    static void printerOptions(MainWindow &w, const QString &shot);
    static void direction(MainWindow &w, const QString &shot);
    static void cableShapes(MainWindow &w, const QString &shot);
};

void MainWindowTest::listOfLabels(MainWindow &w)
{
    w.m_text->setPlainText(QStringLiteral("Shelf"));
    check(w.m_batch.size() == 1, "one label to begin with");

    answerListDialog(QStringLiteral("Kitchen\nGarage | north wall\n# no\n\nAttic"));
    w.editList();
    check(w.m_batch.size() == 3 && w.m_batch.errors.isEmpty(), "three entries make three labels");
    check(w.m_text->toPlainText() == QStringLiteral("{label}"), "the text becomes the list's field");
    check(w.m_batch.specs.value(1).text == QStringLiteral("Garage\nnorth wall"),
          "| starts a new line on the label");
    check(w.m_dataInfo->text().contains(QStringLiteral("3 labels")), "the data line counts them");
    check(w.m_printButton->text().contains(QLatin1Char('3')), "and so does the Print button");
    check(!w.m_runCount->isEnabled() && w.m_dataClear->isVisibleTo(&w),
          "the count is off and Remove is offered");

    w.m_text->setPlainText(QStringLiteral("Room {label}"));
    answerListDialog(QStringLiteral("A\nB"));
    w.editList();
    check(w.m_text->toPlainText() == QStringLiteral("Room {label}")
              && w.m_batch.specs.value(1).text == QStringLiteral("Room B"),
          "text that already uses the field is kept");
    check(w.m_listText == QStringLiteral("A\nB"), "the list is kept for editing again");

    w.m_text->setPlainText(QStringLiteral("{label}"));
    w.clearData();
    check(w.m_batch.size() == 1 && w.m_data.rows.isEmpty()
              && w.m_text->toPlainText() == QStringLiteral("Shelf"),
          "Remove restores the text the list replaced");

    answerListDialog(QStringLiteral("X\nY"));
    w.editList();
    answerListDialog(QString());
    w.editList();
    check(w.m_data.rows.isEmpty() && w.m_listText.isEmpty() && w.m_batch.size() == 1
              && w.m_text->toPlainText() == QStringLiteral("Shelf"),
          "emptying the list takes it away");
}

void MainWindowTest::rowsTable(MainWindow &w)
{
    w.m_text->setPlainText(QStringLiteral("{name}\n{id}"));
    w.useData(parseData("name,id,note\nSwitch A,NR-7,\"two\nlines\"\nRouter,NR-8,x\nAP,NR-9,y\n"),
              QStringLiteral("assets.csv"));
    QTableWidget *t = w.m_table;
    check(w.m_rowsPanel->isVisibleTo(&w) && t->rowCount() == 3 && t->columnCount() == 4,
          "the table shows the rows, a tick column and the fields");
    check(t->horizontalHeaderItem(1)->text() == QStringLiteral("name")
              && t->item(1, 1)->text() == QStringLiteral("Router"),
          "cells carry the data");
    check(!(t->item(0, 3)->flags() & Qt::ItemIsEditable)
              && (t->item(1, 3)->flags() & Qt::ItemIsEditable),
          "a cell with a line break is read-only, the others can be edited");
    check(w.m_batch.size() == 3, "every row is printed to begin with");

    t->item(1, 0)->setCheckState(Qt::Unchecked);
    check(w.m_batch.size() == 2 && w.m_batch.specs.value(1).text == QStringLiteral("AP\nNR-9"),
          "an unticked row is left out");
    check(w.m_rowsInfo->text().startsWith(QStringLiteral("2 of 3"))
              && w.m_dataInfo->text().contains(QStringLiteral("2 labels"))
              && w.m_printButton->text().contains(QLatin1Char('2')),
          "the counts follow the ticks");

    t->item(2, 1)->setText(QStringLiteral("Access point"));
    check(w.m_batch.specs.value(1).text == QStringLiteral("Access point\nNR-9"),
          "an edited cell reaches the label");
    check(w.m_previewIndex->value() == 2 && w.m_spec.text.startsWith(QStringLiteral("Access point")),
          "and its row is the one on show");

    t->setCurrentCell(0, 1);
    check(w.m_previewIndex->value() == 1 && w.m_spec.text.startsWith(QStringLiteral("Switch A")),
          "clicking a row shows its label");
    t->setCurrentCell(1, 1);
    check(w.m_previewIndex->value() == 1, "clicking an unticked row changes nothing");
    w.m_copies->setValue(2);
    t->setCurrentCell(2, 1);
    check(w.m_batch.size() == 4 && w.m_previewIndex->value() == 3,
          "with copies a row leads to its first copy");
    w.m_copies->setValue(1);

    w.tickAllRows(false);
    check(w.m_batch.size() == 0 && !w.m_batch.errors.isEmpty()
              && t->item(0, 0)->checkState() == Qt::Unchecked
              && !w.m_warning->text().isEmpty(),
          "None: nothing to print, and the window says so");
    w.tickAllRows(true);
    check(w.m_batch.size() == 3 && w.m_batch.errors.isEmpty()
              && t->item(1, 0)->checkState() == Qt::Checked,
          "All: every row again");

    answerListDialog(QStringLiteral("One\nTwo | below"));
    w.editList();
    check(t->rowCount() == 2 && t->columnCount() == 2
              && t->item(1, 1)->text() == QStringLiteral("Two | below"),
          "a list shows in the table, its line break as |");
    t->item(0, 1)->setText(QStringLiteral("Uno | sotto"));
    check(w.m_batch.specs.value(0).text == QStringLiteral("Uno\nsotto"),
          "a | typed into a list cell is a line break");
    check(w.m_listText == QStringLiteral("Uno | sotto\nTwo | below"),
          "and the list text follows the table");
    w.clearData();
    check(!w.m_rowsPanel->isVisibleTo(&w) && t->rowCount() == 0 && w.m_batch.size() == 1,
          "Remove hides the table");
}

void MainWindowTest::paste(MainWindow &w)
{
    QClipboard *clipboard = QGuiApplication::clipboard();
    w.m_text->setPlainText(QStringLiteral("Shelf"));

    // What LibreOffice and Excel put on the clipboard for a block of cells.
    clipboard->setText(QStringLiteral("name\tbin\nScrews M4\t12\nWashers\t13\n"));
    w.m_text->setPlainText(QStringLiteral("{name}\nBin {bin}"));
    w.pasteData();
    check(w.m_data.fields == QStringList({QStringLiteral("name"), QStringLiteral("bin")})
              && w.m_batch.size() == 2 && w.m_batch.errors.isEmpty()
              && w.m_batch.specs.value(1).text == QStringLiteral("Washers\nBin 13"),
          "cells from a spreadsheet become the run, first row naming the fields");
    check(w.m_dataInfo->text().startsWith(QStringLiteral("Clipboard")) && w.m_table->rowCount() == 2,
          "the window says where they came from and shows them");

    // Plain lines: a list, as if typed into the list box.
    w.m_text->setPlainText(QStringLiteral("Shelf"));
    clipboard->setText(QStringLiteral("Kitchen\nGarage\nAttic\n"));
    w.pasteData();
    check(w.m_batch.size() == 3 && w.m_text->toPlainText() == QStringLiteral("{label}")
              && w.m_listText.contains(QStringLiteral("Garage")),
          "plain lines are pasted as a list");

    // A table after a list: the list's field must not be left behind in the text.
    clipboard->setText(QStringLiteral("name\tbin\nNuts\t14\n"));
    w.pasteData();
    check(w.m_listText.isEmpty() && w.m_text->toPlainText() == QStringLiteral("Shelf")
              && w.m_batch.size() == 1 && w.m_batch.errors.isEmpty(),
          "a table replaces a list and gives the text back");

    // A header without rows: an error, and what was loaded stays.
    clipboard->setText(QStringLiteral("name\tbin\n"));
    w.pasteData();   // the message box is closed by the bouncer
    check(w.m_data.rows.size() == 1 && w.m_dataInfo->text().startsWith(QStringLiteral("Clipboard")),
          "a paste that cannot be read leaves the loaded data alone");
    clipboard->clear();
    w.pasteData();
    check(w.m_data.rows.size() == 1, "and so does an empty clipboard");
    w.clearData();
}

void MainWindowTest::fields(MainWindow &w)
{
    w.clearData();
    check(w.fieldChoices() == QStringList({QStringLiteral("{n}"), QStringLiteral("{n:03}"),
                                           QStringLiteral("{date}"), QStringLiteral("{time}")}),
          "without data the built-in fields are offered");

    w.useData(parseData("name,asset id,odd{col\nSwitch,NR-7,x\n"), QStringLiteral("assets.csv"));
    const QStringList choices = w.fieldChoices();
    check(choices.mid(4) == QStringList({QStringLiteral("{name}"), QStringLiteral("{asset id}")}),
          "with data its columns follow, except one that cannot be written as a field");

    // The menu itself: pick the last entry, as a click would.
    w.m_text->setPlainText(QStringLiteral("ID "));
    w.m_text->moveCursor(QTextCursor::End);
    QTimer::singleShot(100, qApp, [] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) {
            check(false, "the field menu opens");
            return;
        }
        QList<QAction *> entries;
        for (QAction *a : menu->actions())
            if (!a->isSeparator() && a->isEnabled())
                entries << a;
        check(entries.size() == 6 && entries.first()->text().startsWith(QStringLiteral("{n}")),
              "the menu lists every choice");
        entries.last()->trigger();
        menu->close();
    });
    w.insertField();
    check(w.m_text->toPlainText() == QStringLiteral("ID {asset id}")
              && w.m_batch.specs.value(0).text == QStringLiteral("ID NR-7"),
          "a pick lands at the cursor and is filled in");

    // A slip of the keyboard shows up at once, not when Print is pressed.
    w.m_text->setPlainText(QStringLiteral("{nmae}"));
    check(!w.m_batch.errors.isEmpty() && w.m_warning->text().contains(QStringLiteral("nmae")),
          "a field the data does not have is named as a problem while typing");
    w.clearData();
}

void MainWindowTest::cancel(MainWindow &w)
{
    // The print commands are played by a stand-in: nothing reaches a queue.
    bool queued = true;
    bool cancelled = false;
    setCommandRunner([&](const QString &program, const QStringList &args, int *) {
        if (program == QStringLiteral("lp"))
            return QStringLiteral("request id is no-such-queue-7 (1 file(s))\n");
        if (program == QStringLiteral("lpstat") && args.contains(QStringLiteral("-o")))
            return queued ? QStringLiteral("no-such-queue-7 someone 1024\n") : QString();
        if (program == QStringLiteral("cancel")) {
            cancelled = true;
            queued = false;
        }
        return QString();
    });
    w.clearData();
    w.m_text->setPlainText(QStringLiteral("x"));
    check(!w.m_cancelButton->isVisibleTo(&w), "no Cancel button while nothing prints");
    w.m_job->start(w.m_batch.specs, w.m_batch.layouts, QStringLiteral("no-such-queue"));
    check(w.m_cancelButton->isVisibleTo(&w) && !w.m_printButton->isEnabled(),
          "a running job offers Cancel and holds Print back");
    w.m_cancelButton->click();
    check(cancelled && !w.m_job->running(), "Cancel takes the job out of the queue");
    check(!w.m_cancelButton->isVisibleTo(&w) && w.m_printButton->isEnabled()
              && w.statusBar()->currentMessage().contains(QStringLiteral("Cancelled")),
          "and the window is ready again, saying what happened");
    setCommandRunner({});
}

void MainWindowTest::printerOptions(MainWindow &w, const QString &shot)
{
    // As `lpoptions -l` lists them for a PT-P950NW and for a PT-P710BT.
    const QueueOptions big = parseQueueOptions(QStringLiteral(
        "Resolution/Resolution: *360dpi 360x180dpi 360x720dpi\n"
        "AutoCut/Auto Cut: *True False\n"
        "AutoEject/Auto Eject: *True False\n"
        "CutLabel/Cut every: *0 1 2 3 4 5 6 7 8 9 10\n"
        "HalfCut/Half Cut (Crack & Peel): *True False\n"));
    const QueueOptions small = parseQueueOptions(QStringLiteral(
        "AutoCut/Auto Cut: *True False\n"
        "AutoEject/Auto Eject: *True False\n"));

    // The machine running the tests may have a printer of its own set up;
    // which model the window believes in is decided here.
    w.m_config.model.clear();

    w.applyQueueOptions(QueueOptions());
    check(!w.m_printerGroup->isVisibleTo(&w) && w.m_cutEvery->count() == 2,
          "a queue that offers nothing shows no printer options");
    Spec s = w.collectSpec();
    check(s.halfCut && !s.chain && s.resolution.isEmpty() && s.cutEvery == 0,
          "and the label goes out with the driver's defaults");

    // What misprinted on the device is not offered: chain printing and a cut
    // every N labels.
    qunsetenv("PTOUCH_EXPERIMENTAL");
    w.applyQueueOptions(big);
    check(w.m_printerGroup->isVisibleTo(&w) && w.m_halfCut->isVisibleTo(&w)
              && !w.m_chain->isVisibleTo(&w) && w.m_cutEvery->count() == 2
              && w.m_resolution->isVisibleTo(&w),
          "by default: half cut and resolution, no chain printing, no cut every N");
    w.m_config.model = QStringLiteral("PT-P950NW");
    w.applyQueueOptions(big);
    check(w.m_resolution->isVisibleTo(&w) && w.m_resolution->count() == 3,
          "by default: a PT-P950NW has its three resolutions to choose from");
    w.m_config.model.clear();

    // With the switch for trying things out, everything the queue lists.
    qputenv("PTOUCH_EXPERIMENTAL", "1");
    w.applyQueueOptions(big);
    check(w.m_printerGroup->isVisibleTo(&w) && w.m_halfCut->isVisibleTo(&w)
              && w.m_chain->isVisibleTo(&w) && w.m_resolution->isVisibleTo(&w),
          "a PT-P950NW queue offers half cut, chain printing and resolution");
    check(w.m_cutEvery->count() == 10 && w.m_resolution->count() == 3
              && w.m_resolution->itemText(0).contains(QStringLiteral("standard"))
              && w.m_resolution->currentData().toString().isEmpty(),
          "with cuts up to every 9 labels and three resolutions, the standard one chosen");

    w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(3));
    w.m_halfCut->setChecked(false);
    w.m_chain->setChecked(true);
    w.m_resolution->setCurrentIndex(w.m_resolution->findData(QStringLiteral("360x720dpi")));
    s = w.collectSpec();
    check(s.cutEvery == 3 && !s.halfCut && s.chain && s.resolution == QStringLiteral("360x720dpi"),
          "the choices reach the label");
    check(w.m_batch.specs.value(0).resolution == QStringLiteral("360x720dpi"),
          "and the run that Print sends");
    if (!shot.isEmpty()) {
        QApplication::processEvents();
        w.m_printerGroup->grab().save(shot);
    }

    w.m_cut->setChecked(false);
    check(!w.m_chain->isEnabled() && !w.m_cutEvery->isEnabled() && !w.collectSpec().chain,
          "without cutting there is nothing to chain or to count");
    w.m_cut->setChecked(true);

    // Another printer: what it lacks goes away, what it has stays as chosen.
    w.applyQueueOptions(small);
    check(w.m_printerGroup->isVisibleTo(&w) && !w.m_halfCut->isVisibleTo(&w)
              && !w.m_resolution->isVisibleTo(&w) && w.m_chain->isVisibleTo(&w)
              && w.m_chain->isChecked(),
          "a PT-P710BT queue keeps chain printing and drops the rest");
    s = w.collectSpec();
    check(s.cutEvery == 0 && s.resolution.isEmpty(),
          "a cut count and a resolution the queue lacks are not asked for");

    w.m_chain->setChecked(false);
    w.m_halfCut->setChecked(true);
    qunsetenv("PTOUCH_EXPERIMENTAL");
    w.applyQueueOptions(QueueOptions());
}

void MainWindowTest::direction(MainWindow &w, const QString &shot)
{
    w.clearData();
    // Not whatever cassette happens to be in the printer: a tube has a shortest
    // label of its own, and the window starts with the loaded width.
    w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
    w.m_text->setPlainText(QStringLiteral("Storage"));
    w.m_direction->setCurrentIndex(w.m_direction->findData(int(Direction::Along)));
    const double alongLength = w.m_layout.lengthPt;

    w.m_direction->setCurrentIndex(w.m_direction->findData(int(Direction::Across)));
    check(w.m_spec.direction == Direction::Across && w.m_layout.lengthPt < alongLength / 2
              && w.m_batch.specs.value(0).direction == Direction::Across,
          "Direction: across the tape makes the short label, in the preview and the run");
    if (!shot.isEmpty()) {
        QApplication::processEvents();
        w.grab().save(shot);
    }

    w.m_direction->setCurrentIndex(w.m_direction->findData(int(Direction::Stacked)));
    check(w.m_spec.lines().size() == 7 && w.m_layout.lengthPt > alongLength / 2,
          "Direction: stacked puts each letter on its own line");

    // Saved with a template and brought back by it.
    w.applySpec(w.collectSpec());
    check(w.m_direction->currentData().toInt() == int(Direction::Stacked),
          "Direction: survives being applied from a template");
    w.m_direction->setCurrentIndex(0);
}

void MainWindowTest::cableShapes(MainWindow &w, const QString &shot)
{
    w.clearData();
    w.m_text->setPlainText(QStringLiteral("SW-07"));
    w.m_direction->setCurrentIndex(0);
    w.m_form->setCurrentIndex(w.m_form->findData(int(Form::Plain)));
    check(!w.m_cable->isEnabled(), "Shape: a plain label asks for no cable");
    const double plain = w.m_layout.lengthPt;

    w.m_form->setCurrentIndex(w.m_form->findData(int(Form::Flag)));
    w.m_cable->setValue(10.0);
    check(w.m_cable->isEnabled()
              && std::abs(w.m_layout.lengthPt - (2 * plain + M_PI * 10.0 * PtPerMm)) < 0.5
              && w.m_batch.specs.value(0).form == Form::Flag,
          "Shape: a flag is two labels and the cable's circumference long");
    if (!shot.isEmpty()) {
        QApplication::processEvents();
        w.grab().save(shot);
    }

    w.m_form->setCurrentIndex(w.m_form->findData(int(Form::CableWrap)));
    check(std::abs(w.m_layout.lengthPt - M_PI * 10.0 * PtPerMm) < 0.5
              && w.m_layout.sectionOffsets.size() >= 1,
          "Shape: a wrap is as long as the cable is round");
    w.m_cable->setValue(20.0);
    check(std::abs(w.m_layout.lengthPt - M_PI * 20.0 * PtPerMm) < 0.5,
          "Shape: and follows the diameter");

    w.applySpec(w.collectSpec());
    check(w.m_form->currentData().toInt() == int(Form::CableWrap) && w.m_cable->value() == 20.0,
          "Shape: survives being applied from a template");
    w.m_form->setCurrentIndex(0);
}

} // namespace ptouch

int main(int argc, char *argv[])
{
    using namespace ptouch;
    setvbuf(stdout, nullptr, _IONBF, 0);

    // Settings, configuration and the session log of whoever runs the tests
    // stay untouched.
    QTemporaryDir home;
    for (const char *var : {"XDG_CONFIG_HOME", "XDG_STATE_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"})
        qputenv(var, home.path().toLocal8Bit());

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("ptouch-studio-tests"));
    QApplication::setApplicationName(QStringLiteral("gui-tests"));

    // Whatever the application opens by itself — the setup wizard, a question
    // about the tape — is closed, so it cannot stand in front of the test.
    QTimer bouncer;
    QObject::connect(&bouncer, &QTimer::timeout, &app, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (dialog && (expectedDialog.isEmpty() || dialog->windowTitle() != expectedDialog))
            dialog->reject();
    });
    bouncer.start(50);

    MainWindow window;
    window.show();
    spin(1500);   // the start-up check and what it opens

    MainWindowTest::listOfLabels(window);
    MainWindowTest::rowsTable(window);
    MainWindowTest::paste(window);
    MainWindowTest::fields(window);
    MainWindowTest::cancel(window);
    MainWindowTest::printerOptions(window, argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString());
    MainWindowTest::direction(window, argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString());
    MainWindowTest::cableShapes(window, argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString());

    std::printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures == 0 ? 0 : 1;
}
