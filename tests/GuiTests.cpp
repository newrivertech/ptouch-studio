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
#include "PreviewWidget.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QStackedWidget>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QGroupBox>
#include <QInputDialog>
#include <QDialog>
#include <QElapsedTimer>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QTabWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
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
    static void atStart(MainWindow &w);
    static void quiet(MainWindow &w);
    static void quickWins(MainWindow &w, const QString &shot, const QString &darkShot);
    static void strip(MainWindow &w, const QString &shot);
    static void storedOptions(MainWindow &w);
};

// The names options are stored under are a promise to every settings file and
// template already written: they must load, and be written, as before.
void MainWindowTest::storedOptions(MainWindow &w)
{
    w.clearData();
    QSettings settings;

    // What the window was left with.
    w.storeSettings();
    const QStringList expected = {
        QStringLiteral("font"), QStringLiteral("bold"), QStringLiteral("italic"),
        QStringLiteral("autoSize"), QStringLiteral("size"), QStringLiteral("align"),
        QStringLiteral("direction"), QStringLiteral("form"), QStringLiteral("cableMm"),
        QStringLiteral("autoLength"), QStringLiteral("length"), QStringLiteral("margin"),
        QStringLiteral("lineSpacing"), QStringLiteral("frame"), QStringLiteral("cut"),
        QStringLiteral("cutEvery"), QStringLiteral("halfCut"), QStringLiteral("chain"),
        QStringLiteral("resolution"), QStringLiteral("tubeTail"),
        QStringLiteral("previewTapeColour"), QStringLiteral("previewInkColour")};
    QStringList written;
    for (const QString &key : settings.childKeys())
        if (key != QStringLiteral("statusPollSeconds"))
            written << key;
    QStringList missing, extra;
    for (const QString &key : expected)
        if (!written.contains(key))
            missing << key;
    for (const QString &key : std::as_const(written))
        if (!expected.contains(key))
            extra << key;
    check(missing.isEmpty() && extra.isEmpty(),
          QStringLiteral("Settings: written under the names older versions used (missing: %1; new: %2)")
              .arg(missing.join(QLatin1Char(' ')), extra.join(QLatin1Char(' '))));

    // A settings file as an older version left it.
    settings.setValue(QStringLiteral("bold"), false);
    settings.setValue(QStringLiteral("size"), 31.0);
    settings.setValue(QStringLiteral("autoSize"), false);
    settings.setValue(QStringLiteral("align"), 2);         // the third entry: right
    settings.setValue(QStringLiteral("direction"), 1);
    settings.setValue(QStringLiteral("form"), 2);
    settings.setValue(QStringLiteral("cableMm"), 9.5);
    settings.setValue(QStringLiteral("autoLength"), false);
    settings.setValue(QStringLiteral("length"), 77.0);
    settings.setValue(QStringLiteral("margin"), 1.5);
    settings.setValue(QStringLiteral("lineSpacing"), 1.4);
    settings.setValue(QStringLiteral("frame"), true);
    settings.setValue(QStringLiteral("cut"), false);
    settings.setValue(QStringLiteral("halfCut"), false);
    settings.remove(QStringLiteral("italic"));              // never written: stays as built
    w.m_building = true;
    w.m_italic->setChecked(false);
    w.restoreSettings();
    w.m_building = false;
    w.refresh();
    Spec s = w.collectSpec();
    check(!s.bold && !s.italic && !s.autoSize && s.sizePt == 31.0 && s.align == Align::Right
              && s.direction == Direction::Across && s.form == Form::Flag && s.cableMm == 9.5
              && !s.autoLength && s.lengthMm == 77.0 && s.marginMm == 1.5 && s.lineSpacing == 1.4
              && s.frame && !s.autocut && !s.halfCut,
          "Settings: what an older version stored comes back, each into its option");

    // A template as an older version wrote it.
    settings.beginGroup(QStringLiteral("templates/from before"));
    settings.setValue(QStringLiteral("tapeMm"), 24.0);
    settings.setValue(QStringLiteral("family"), QStringLiteral("DejaVu Serif"));
    settings.setValue(QStringLiteral("bold"), true);
    settings.setValue(QStringLiteral("autoSize"), false);
    settings.setValue(QStringLiteral("sizePt"), 18.0);
    settings.setValue(QStringLiteral("align"), 0);
    settings.setValue(QStringLiteral("direction"), 0);
    settings.setValue(QStringLiteral("form"), 0);
    settings.setValue(QStringLiteral("autoLength"), false);
    settings.setValue(QStringLiteral("lengthMm"), 60.0);
    settings.setValue(QStringLiteral("marginMm"), 2.0);
    settings.setValue(QStringLiteral("mirror"), true);
    settings.setValue(QStringLiteral("copies"), 3);
    settings.setValue(QStringLiteral("autocut"), true);
    settings.setValue(QStringLiteral("cutEvery"), 1);
    settings.setValue(QStringLiteral("codeType"), int(CodeType::Code128));
    settings.setValue(QStringLiteral("artworkSide"), int(Spec::Side::Right));
    settings.endGroup();
    QAction pick;
    pick.setData(QStringLiteral("from before"));
    QObject::connect(&pick, &QAction::triggered, &w, &MainWindow::loadTemplate);
    pick.trigger();
    s = w.collectSpec();
    check(s.tapeMm == 24.0 && s.family == QStringLiteral("DejaVu Serif") && s.bold && !s.autoSize
              && s.sizePt == 18.0 && s.align == Align::Left && s.direction == Direction::Along
              && s.form == Form::Plain && s.lengthMm == 60.0 && s.marginMm == 2.0 && s.mirror
              && s.copies == 3 && s.autocut && s.cutEvery == 1 && s.codeType == CodeType::Code128
              && s.artworkSide == Spec::Side::Right,
          "Template: one written by an older version loads, each value into its option");
    check(s.lineSpacing == 1.4 && s.frame && s.cableMm == 9.5,
          "Template: and what it does not name stays as it was");
    check(w.m_manualTape && w.m_comesOut->currentData().toInt() == MainWindow::ComesPieces,
          "Template: its tape counts as picked by hand, and 'Comes out as' follows its cut");

    // And one saved now has the names it always had.
    expectedDialog = QStringLiteral("Save template");
    QTimer::singleShot(150, &w, [] {
        if (auto *ask = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            ask->setTextValue(QStringLiteral("from now"));
            ask->accept();
        }
    });
    w.saveTemplate();
    expectedDialog.clear();
    settings.beginGroup(QStringLiteral("templates/from now"));
    QStringList saved = settings.childKeys();
    settings.endGroup();
    saved.sort();
    QStringList names = {
        QStringLiteral("tapeMm"), QStringLiteral("family"), QStringLiteral("bold"),
        QStringLiteral("italic"), QStringLiteral("autoSize"), QStringLiteral("sizePt"),
        QStringLiteral("align"), QStringLiteral("direction"), QStringLiteral("form"),
        QStringLiteral("cableMm"), QStringLiteral("autoLength"), QStringLiteral("lengthMm"),
        QStringLiteral("marginMm"), QStringLiteral("lineSpacing"), QStringLiteral("frame"),
        QStringLiteral("mirror"), QStringLiteral("copies"), QStringLiteral("autocut"),
        QStringLiteral("cutEvery"), QStringLiteral("halfCut"), QStringLiteral("chain"),
        QStringLiteral("tubeTail"), QStringLiteral("resolution"), QStringLiteral("codeType"),
        QStringLiteral("artworkSide")};
    names.sort();
    check(saved == names, QStringLiteral("Template: saved under the names it always had (%1)")
                              .arg(saved.join(QLatin1Char(' '))));
    check(QSettings().value(QStringLiteral("templates/from now/sizePt")).toDouble() == 18.0
              && QSettings().value(QStringLiteral("templates/from now/copies")).toInt() == 3
              && QSettings().value(QStringLiteral("templates/from now/codeType")).toInt()
                     == int(CodeType::Code128),
          "Template: with the values of the label on show");
}

// The preview as the strip that leaves the printer.
void MainWindowTest::strip(MainWindow &w, const QString &shot)
{
    w.clearData();
    w.m_detected = 0;
    w.updateStatusLabel();
    w.m_copies->setValue(1);
    w.m_runCount->setValue(1);
    w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(0));
    w.m_form->setCurrentIndex(w.m_form->findData(int(Form::Plain)));
    w.m_tape->setCurrentIndex(w.m_tape->findData(5.8));
    w.m_text->setPlainText(QStringLiteral("W{n} BK/LB"));
    PreviewWidget *pv = w.m_preview;
    pv->zoomFit();

    check(pv->strip().tube && pv->strip().parts.size() == 2
              && pv->strip().parts.at(0).kind == StripPart::Kind::Leader
              && pv->strip().cuts.size() == 1,
          "Strip: one tube label is drawn as leader and label, with the cut at the end");

    w.m_runCount->setValue(3);
    check(pv->strip().parts.size() == 4 && pv->strip().cuts.size() == 1,
          "Strip: a run of three is one strip behind one leader");
    w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(1));
    check(pv->strip().leaderWaste && pv->strip().cuts.size() == 4,
          "Strip: cut after every label, the leader is cut off too");

    // A click on a label of the run shows that one.
    const QRectF second = pv->labelRect(2);
    check(pv->labelAt(second.center()) == 1 && pv->labelAt(pv->labelRect(0).center()) == -1,
          "Strip: a point on the second label is the second label; the leader is none");
    QMouseEvent press(QEvent::MouseButtonPress, second.center(), pv->canvas()->mapToGlobal(second.center()),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, second.center(), pv->canvas()->mapToGlobal(second.center()),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(pv->canvas(), &press);
    QApplication::sendEvent(pv->canvas(), &release);
    check(w.m_previewIndex->value() == 2 && w.m_spec.text.startsWith(QStringLiteral("W2")),
          "Strip: clicking it puts it on show");

    // "Comes out as" stands for the three cut settings.
    w.applyQueueOptions(parseQueueOptions(QStringLiteral(
        "HalfCut/Half Cut (Crack & Peel): *True False\nAutoCut/Auto Cut: *True False\n")));
    check(w.m_comesOut->findData(MainWindow::ComesScored) < 0,
          "Comes out as: a tube is never scored, whatever the queue can do");
    w.m_comesOut->setCurrentIndex(w.m_comesOut->findData(MainWindow::ComesStrip));
    w.comesOutChosen(w.m_comesOut->currentIndex());
    check(w.m_cut->isChecked() && w.m_cutEvery->currentData().toInt() == 0
              && w.m_previewIndex->value() == 2 && !pv->strip().leaderWaste,
          "Comes out as: one strip - cut once, the leader stays on");
    w.m_comesOut->setCurrentIndex(w.m_comesOut->findData(MainWindow::ComesUncut));
    w.comesOutChosen(w.m_comesOut->currentIndex());
    check(!w.m_cut->isChecked() && !pv->strip().cutAtEnd, "Comes out as: not cut at all");
    w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
    check(w.m_comesOut->findData(MainWindow::ComesScored) >= 0,
          "Comes out as: on tape the queue's half cut is on offer");
    w.m_comesOut->setCurrentIndex(w.m_comesOut->findData(MainWindow::ComesScored));
    w.comesOutChosen(w.m_comesOut->currentIndex());
    check(w.m_cut->isChecked() && w.m_halfCut->isChecked() && w.collectSpec().halfCut
              && w.m_cutEvery->currentData().toInt() == 0,
          "Comes out as: scored to peel apart is the half cut");
    w.m_comesOut->setCurrentIndex(w.m_comesOut->findData(MainWindow::ComesStrip));
    w.comesOutChosen(w.m_comesOut->currentIndex());
    check(!w.collectSpec().halfCut, "Comes out as: one plain strip switches it off");
    w.m_halfCut->setChecked(true);
    check(w.m_comesOut->currentData().toInt() == MainWindow::ComesScored,
          "Comes out as: and it follows the settings when a template changes them");
    w.m_comesOut->setCurrentIndex(w.m_comesOut->findData(MainWindow::ComesPieces));
    w.comesOutChosen(w.m_comesOut->currentIndex());
    check(w.m_cutEvery->currentData().toInt() == 1, "Comes out as: separate pieces cuts after every label");
    w.m_tape->setCurrentIndex(w.m_tape->findData(5.8));

    // Centering on the piece: a tube's single label only.
    w.m_tabs->setCurrentWidget(w.m_tabLabel);
    check(w.m_tubeTail->isVisibleTo(&w) && !w.m_tubeTail->isEnabled(),
          "Center on the piece: offered for a tube, but not for a run");
    w.m_runCount->setValue(1);
    w.m_tubeTail->setChecked(true);
    check(w.m_tubeTail->isEnabled() && w.collectSpec().tubeTail && pv->strip().parts.size() == 3
              && w.m_caption->text().contains(QStringLiteral("23 mm blank")),
          "Center on the piece: one label gets its blank tail, in the picture and the sum");
    w.m_tubeTail->setChecked(false);
    w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
    check(!w.m_tubeTail->isVisibleTo(&w), "Center on the piece: not there for tape");
    w.m_tape->setCurrentIndex(w.m_tape->findData(5.8));
    w.m_runCount->setValue(3);

    // Where the labels come from.
    w.m_tabs->setCurrentWidget(w.m_tabRun);
    check(w.m_runMode->checkedId() == MainWindow::RunCounter && w.m_runCount->isVisibleTo(&w),
          "Run: a count above one is 'a counter', its fields on show");
    w.runModeChosen(MainWindow::RunSingle);
    check(w.m_runCount->value() == 1 && w.m_batch.size() == 1 && !w.m_runCount->isVisibleTo(&w),
          "Run: 'this text' is one label again");
    w.runModeChosen(MainWindow::RunCounter);
    check(w.m_runCount->value() == 2 && w.m_batch.size() == 2, "Run: 'a counter' starts with two");
    w.useList(QStringLiteral("Kitchen\nHall"));
    check(w.m_runMode->checkedId() == MainWindow::RunList && w.m_dataClear->isVisibleTo(&w),
          "Run: a typed list says so, and can be removed");
    w.runModeChosen(MainWindow::RunCounter);
    check(w.m_data.rows.isEmpty() && w.m_runMode->checkedId() == MainWindow::RunCounter,
          "Run: choosing the counter takes the list away");
    w.m_text->setPlainText(QStringLiteral("W{n} BK/LB"));
    w.m_runCount->setValue(3);
    w.m_previewIndex->setValue(2);
    w.m_comesOut->setCurrentIndex(w.m_comesOut->findData(MainWindow::ComesPieces));
    w.comesOutChosen(w.m_comesOut->currentIndex());

    // How close to look.
    const double fit = pv->pixelsPerMm();
    pv->zoomActual();
    check(qAbs(pv->pixelsPerMm() - pv->logicalDpiX() / 25.4) < 0.001, "Zoom: 1:1 is the screen's own scale");
    pv->zoomIn();
    const double larger = pv->pixelsPerMm();
    pv->zoomOut();
    pv->zoomOut();
    check(larger > pv->logicalDpiX() / 25.4 && pv->pixelsPerMm() < larger
              && pv->zoom() == PreviewWidget::Zoom::Custom,
          "Zoom: + and - step away from it");
    pv->zoomFit();
    check(qAbs(pv->pixelsPerMm() - fit) < 0.001, "Zoom: Fit comes back to the whole strip");
    check(pv->strip().totalMm * fit <= pv->width(), "Zoom: which fits the window");
    w.m_runCount->setValue(60);
    check(pv->pixelsPerMm() * 5.64 >= 27 && pv->canvas()->width() > pv->width(),
          "Zoom: a long run keeps the tape readable and scrolls instead");
    w.m_runCount->setValue(3);

    // Colours: the cassette's, or picked by hand.
    check(tapeColourFor(0x06).isValid() && tapeColourFor(0x06).yellow() > 150
              && tapeColourFor(0x70) == tapeColourFor(0x01) && !tapeColourFor(0xff).isValid()
              && inkColourFor(0x01).lightness() > 200 && inkColourFor(0x08).lightness() < 60,
          "Colours: Brother's codes map to tape and text colours; a tube reports white");
    w.m_tapeColour->setCurrentIndex(0);
    w.m_inkColour->setCurrentIndex(0);
    w.m_status.tapeColour = 0x08;
    w.m_status.textColour = 0x01;
    w.updatePreviewColours();
    check(pv->tapeColour() == tapeColourFor(0x08) && pv->inkColour() == inkColourFor(0x01),
          "Colours: the preview takes what the printer reports");
    w.m_tapeColour->setCurrentIndex(w.m_tapeColour->findData(0x06));
    w.m_inkColour->setCurrentIndex(w.m_inkColour->findData(0x08));
    check(pv->tapeColour() == tapeColourFor(0x06) && pv->inkColour() == inkColourFor(0x08),
          "Colours: unless they are picked by hand");
    spin(50);
    const QImage picture = pv->canvas()->grab().toImage();
    const QRectF firstLabel = pv->labelRect(1);
    const QColor blank = picture.pixelColor(int(firstLabel.left() + 3), int(firstLabel.center().y()));
    check(qAbs(blank.red() - 0xf7) < 12 && qAbs(blank.green() - 0xd1) < 12 && blank.blue() < 80,
          "Colours: and the tape is painted in them");
    check(QSettings().value(QStringLiteral("previewTapeColour")).toInt() == 0x06,
          "Colours: the choice is kept");
    if (!shot.isEmpty()) {
        spin(100);
        w.grab().save(shot);
        w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(0));
        w.m_runCount->setValue(1);
        w.m_text->setPlainText(QStringLiteral("DOME FEED BK/LB"));
        spin(100);
        w.grab().save(shot + QStringLiteral(".single.png"));
    }
    w.m_status.tapeColour = 0;
    w.m_status.textColour = 0;
    w.m_tapeColour->setCurrentIndex(0);
    w.m_inkColour->setCurrentIndex(0);
    w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(0));
    w.m_runCount->setValue(1);
    w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
}

// No more questions to the printer: their answers would arrive in the middle
// of a test and move the tape it has just set.
void MainWindowTest::quiet(MainWindow &w)
{
    w.m_demoMode = true;
    w.m_poll->stop();
    for (int i = 0; i < 200 && w.m_worker; ++i)   // the one asked at start: let it end
        spin(50);
    check(!w.m_worker, "Start: the question to the silent printer has ended by itself");
    w.m_detected = 0;
    w.m_status = Status();
    w.updateStatusLabel();
}

// Before anything has been touched: where the cursor is, what is on show.
void MainWindowTest::atStart(MainWindow &w)
{
    check(w.focusWidget() == w.m_text && w.m_text->textCursor().hasSelection(),
          "Start: the cursor is in the text, the example selected to be typed over");
    check(!w.m_artworkRow->isVisibleTo(&w) && !w.m_artworkSide->isVisibleTo(&w)
              && !w.m_artworkRowLabel->isVisibleTo(&w) && !w.m_artworkSideLabel->isVisibleTo(&w),
          "Start: with no picture or code, nothing asks for its content or side");
    check(!w.m_previewNav->isVisibleTo(&w), "Start: one label, so no choice of which to show");
}

void MainWindowTest::quickWins(MainWindow &w, const QString &shot, const QString &darkShot)
{
    w.clearData();
    w.m_runCount->setValue(1);
    w.m_copies->setValue(1);
    w.m_form->setCurrentIndex(w.m_form->findData(int(Form::Plain)));
    w.m_direction->setCurrentIndex(w.m_direction->findData(int(Direction::Along)));
    w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(0));
    w.m_cut->setChecked(true);

    // Keys: print, save, check the tape — in the menu, where they can be found.
    QList<QKeySequence> keys;
    for (QAction *menu : w.menuBar()->actions())
        if (menu->menu())
            for (QAction *a : menu->menu()->actions())
                keys << a->shortcut();
    check(keys.contains(QKeySequence(QKeySequence::Print)) && keys.contains(QKeySequence(QKeySequence::Save))
              && keys.contains(QKeySequence(QKeySequence::Refresh)),
          "Keys: Print, Save as PDF and Check tape have their shortcuts in the menu");

    // The divider: the column of controls is no longer a fixed width.
    check(w.m_splitter && w.m_splitter->count() == 2 && w.m_splitter->orientation() == Qt::Vertical
              && !w.m_splitter->isCollapsible(0) && !w.m_splitter->isCollapsible(1),
          "Divider: the preview above, the text and tabs below, neither can be folded away");
    QCloseEvent closing;
    w.closeEvent(&closing);
    check(!QSettings().value(QStringLiteral("window/geometry")).toByteArray().isEmpty()
              && !QSettings().value(QStringLiteral("window/divider")).toByteArray().isEmpty(),
          "Window: its size and the divider are kept on closing");

    // Rows that do not apply are not there.
    w.m_tabs->setCurrentWidget(w.m_tabLabel);
    w.m_artworkKind->setCurrentIndex(w.m_artworkKind->findData(int(CodeType::Code128)));
    w.m_artworkData->setText(QStringLiteral("SW-07"));
    check(w.m_artworkRow->isVisibleTo(&w) && w.m_artworkSide->isVisibleTo(&w),
          "Code: choosing a barcode brings its content and side");
    w.m_artworkData->clear();
    w.m_artworkKind->setCurrentIndex(w.m_artworkKind->findData(int(CodeType::None)));
    check(!w.m_artworkRow->isVisibleTo(&w), "Code: and 'none' takes them away again");
    w.m_tabs->setCurrentWidget(w.m_tabCable);
    check(!w.m_cable->isVisibleTo(&w), "Shape: a plain label shows no cable diameter");
    w.m_form->setCurrentIndex(w.m_form->findData(int(Form::Flag)));
    check(w.m_cable->isVisibleTo(&w), "Shape: a cable flag does");
    w.m_form->setCurrentIndex(w.m_form->findData(int(Form::Plain)));

    // What the job costs: under the preview and on the button.
    w.m_text->setPlainText(QStringLiteral("SW-07"));
    w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
    const int tapeLabel = int(qRound(w.m_layout.lengthPt / PtPerMm));
    check(w.m_caption->text().contains(QStringLiteral("12 mm"))
              && w.m_caption->text().contains(QStringLiteral("Tape used"))
              && w.m_caption->text().contains(QStringLiteral("leader")),
          "Caption: on tape, the label's size and that a leader comes on top");
    check(w.m_printButton->text().contains(QStringLiteral("%1 mm").arg(tapeLabel)),
          "Caption: the Print button says how much tape");

    w.m_tape->setCurrentIndex(w.m_tape->findData(5.8));
    const int tubeLabel = int(qRound(w.m_layout.lengthPt / PtPerMm));
    check(w.m_caption->text().contains(QStringLiteral("23 mm blank leader"))
              && w.m_caption->text().contains(QStringLiteral("= %1 mm").arg(23 + tubeLabel))
              && w.m_caption->text().contains(QStringLiteral("one piece")),
          "Caption: on a tube, leader + label = the piece that comes out");
    check(w.m_printButton->text().contains(QStringLiteral("%1 mm").arg(23 + tubeLabel)),
          "Caption: and the button counts the leader in");
    w.m_runCount->setValue(3);
    check(w.m_previewNav->isVisibleTo(&w) && w.m_previewIndex->isEnabled()
              && w.m_caption->text().contains(QStringLiteral("3 labels"))
              && w.m_printButton->text().contains(QLatin1Char('3')),
          "Run: three labels - their count in the caption, and a choice of which to show");
    w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(1));
    check(w.m_caption->text().contains(QStringLiteral("cut off first")),
          "Run: cut after every label, the caption says the tube's leader is cut off");
    w.m_cutEvery->setCurrentIndex(w.m_cutEvery->findData(0));
    w.m_runCount->setValue(1);
    check(!w.m_previewNav->isVisibleTo(&w), "Run: back to one label, the choice goes");

    // Colours that mean something follow the theme.
    w.m_detected = 12.0;
    w.updateStatusLabel();                       // 5.8 selected, 12 loaded: a caution
    const QColor onLight = w.m_tapeStatus->palette().color(QPalette::WindowText);
    if (!shot.isEmpty()) {
        w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
        w.m_text->setPlainText(QStringLiteral("Fuse box\nF3 16 A"));
        w.m_detected = 12.0;
        w.m_status.mediaType = QStringLiteral("laminated");
        w.updateStatusLabel();
        spin(100);
        w.grab().save(shot);
        for (int tab = 1; tab < w.m_tabs->count(); ++tab) {
            w.m_tabs->setCurrentIndex(tab);
            spin(60);
            w.grab().save(shot + QStringLiteral(".tab%1.png").arg(tab));
        }
        w.m_tabs->setCurrentWidget(w.m_tabLabel);
        w.m_tape->setCurrentIndex(w.m_tape->findData(5.8));
        w.updateStatusLabel();
    }
    QPalette night = w.palette();
    night.setColor(QPalette::Window, QColor(0x2a, 0x2e, 0x32));
    night.setColor(QPalette::WindowText, QColor(0xfc, 0xfc, 0xfc));
    night.setColor(QPalette::Base, QColor(0x1b, 0x1e, 0x20));
    night.setColor(QPalette::Text, QColor(0xfc, 0xfc, 0xfc));
    night.setColor(QPalette::Button, QColor(0x31, 0x36, 0x3b));
    night.setColor(QPalette::ButtonText, QColor(0xfc, 0xfc, 0xfc));
    night.setColor(QPalette::Mid, QColor(0x55, 0x5a, 0x5f));
    const QPalette day = QApplication::palette();
    QApplication::setPalette(night);
    spin(50);
    const QColor onDark = w.m_tapeStatus->palette().color(QPalette::WindowText);
    check(onLight.lightness() < 110 && onDark.lightness() > 150 && onLight != onDark,
          "Colours: the tape warning is dark on a light desktop and light on a dark one");
    check(w.m_warning->palette().color(QPalette::WindowText).lightness() > 150,
          "Colours: and so is the warning under the preview");
    if (!darkShot.isEmpty()) {
        spin(100);
        w.grab().save(darkShot);
    }
    QApplication::setPalette(day);
    spin(50);
    w.m_detected = 0;
    w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
}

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
    spin(30);    // a tool bar shows and hides its widgets when it is next laid out
    check(w.m_cancelButton->isVisibleTo(&w) && !w.m_printButton->isEnabled(),
          "a running job offers Cancel and holds Print back");
    w.m_cancelButton->click();
    spin(30);
    check(cancelled && !w.m_job->running(), "Cancel takes the job out of the queue");
    check(!w.m_cancelButton->isVisibleTo(&w) && w.m_printButton->isEnabled()
              && w.statusBar()->currentMessage().contains(QStringLiteral("Canceled")),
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

    w.m_tabs->setCurrentWidget(w.m_tabPrinter);
    // Not whatever cassette is in the printer: a tube is never scored.
    w.m_tape->setCurrentIndex(w.m_tape->findData(12.0));
    w.applyQueueOptions(QueueOptions());
    check(w.m_comesOut->findData(MainWindow::ComesScored) < 0
              && w.m_comesOut->findData(MainWindow::ComesPieces) >= 0,
          "a queue that offers nothing: one strip or separate pieces, nothing scored");
    check(!w.m_printerGroup->isVisibleTo(&w) && w.m_cutEvery->count() == 2,
          "a queue that offers nothing shows no printer options");
    Spec s = w.collectSpec();
    check(s.halfCut && !s.chain && s.resolution.isEmpty() && s.cutEvery == 0,
          "and the label goes out with the driver's defaults");

    // What misprinted on the device is not offered: chain printing and a cut
    // every N labels.
    qunsetenv("PTOUCH_EXPERIMENTAL");
    w.applyQueueOptions(big);
    check(w.m_printerGroup->isVisibleTo(&w) && w.m_comesOut->findData(MainWindow::ComesScored) >= 0
              && !w.m_chain->isVisibleTo(&w) && w.m_cutEvery->count() == 2
              && !w.m_cutEvery->isVisibleTo(&w) && w.m_resolution->isVisibleTo(&w),
          "by default: half cut and resolution, no chain printing, no cut every N");
    w.m_config.model = QStringLiteral("PT-P950NW");
    w.applyQueueOptions(big);
    check(w.m_resolution->isVisibleTo(&w) && w.m_resolution->count() == 3,
          "by default: a PT-P950NW has its three resolutions to choose from");
    w.m_config.model.clear();

    // With the switch for trying things out, everything the queue lists.
    qputenv("PTOUCH_EXPERIMENTAL", "1");
    w.applyQueueOptions(big);
    check(w.m_printerGroup->isVisibleTo(&w) && w.m_comesOut->findData(MainWindow::ComesScored) >= 0
              && w.m_chain->isVisibleTo(&w) && w.m_cutEvery->isVisibleTo(&w)
              && w.m_resolution->isVisibleTo(&w),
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

    // The other resolutions are for laminated tape: with something else in
    // the printer the choice is shown but not to be had, and not sent.
    w.m_detected = 12.0;
    w.m_status.mediaCode = 0x03;
    w.m_status.mediaType = QStringLiteral("non-laminated");
    w.updateStatusLabel();
    check(!w.m_resolution->isEnabled() && w.collectSpec().resolution.isEmpty()
              && w.m_batch.specs.value(0).resolution.isEmpty()
              && w.m_resolution->toolTip().contains(QStringLiteral("non-laminated")),
          "Resolution: non-laminated tape loaded - the fine one is chosen but not sent");
    w.m_status.mediaCode = MediaLaminated;
    w.m_status.mediaType = QStringLiteral("laminated");
    w.updateStatusLabel();
    check(w.m_resolution->isEnabled()
              && w.collectSpec().resolution == QStringLiteral("360x720dpi")
              && w.m_batch.specs.value(0).resolution == QStringLiteral("360x720dpi"),
          "Resolution: laminated tape - it is sent again");
    w.m_detected = 0;
    w.m_status = Status();
    w.updateStatusLabel();
    check(w.m_resolution->isEnabled(), "Resolution: a printer that says nothing leaves the choice open");

    w.m_cut->setChecked(false);
    check(!w.m_chain->isEnabled() && !w.m_cutEvery->isEnabled() && !w.collectSpec().chain,
          "without cutting there is nothing to chain or to count");
    w.m_cut->setChecked(true);

    // Another printer: what it lacks goes away, what it has stays as chosen.
    w.applyQueueOptions(small);
    check(w.m_printerGroup->isVisibleTo(&w) && w.m_comesOut->findData(MainWindow::ComesScored) < 0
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

    // A printer that does not answer - switched off, as they do by themselves.
    // 192.0.2.1 is reserved for documentation; nothing is there. It also keeps
    // the tests from depending on whether this machine's printer is on.
    qputenv("PTOUCH_DEVICE", "snmp://192.0.2.1");
    QElapsedTimer starting;
    starting.start();
    MainWindow window;
    window.show();
    const qint64 built = starting.elapsed();
    int beats = 0;
    QTimer heart;
    QObject::connect(&heart, &QTimer::timeout, &app, [&beats] { ++beats; });
    heart.start(50);
    spin(1500);   // the start-up check and what it opens
    heart.stop();
    // Seen 2026-12-13: with the printer off the window took half a minute to
    // appear and the desktop called it unresponsive - every question to the
    // printer was asked on this thread and ran into its timeout.
    check(built < 1200, qPrintable(QStringLiteral("Start: the window is there at once though the "
                                                  "printer is silent (%1 ms)").arg(built)));
    check(beats >= 20, qPrintable(QStringLiteral("Start: and stays responsive while the printer "
                                                 "is being asked (%1 of 30 beats)").arg(beats)));
    MainWindowTest::quiet(window);

    MainWindowTest::atStart(window);
    MainWindowTest::listOfLabels(window);
    MainWindowTest::rowsTable(window);
    MainWindowTest::paste(window);
    MainWindowTest::fields(window);
    MainWindowTest::cancel(window);
    MainWindowTest::printerOptions(window, argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString());
    MainWindowTest::direction(window, argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString());
    MainWindowTest::cableShapes(window, argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString());
    MainWindowTest::quickWins(window, argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString(),
                              argc > 5 ? QString::fromLocal8Bit(argv[5]) : QString());
    MainWindowTest::strip(window, argc > 6 ? QString::fromLocal8Bit(argv[6]) : QString());
    MainWindowTest::storedOptions(window);

    std::printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures == 0 ? 0 : 1;
}
