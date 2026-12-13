#include "MainWindow.h"

#include "Log.h"
#include "PreviewWidget.h"
#include "Provision.h"
#include "SetupDialog.h"
#include "Version.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCoreApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTableWidget>
#include <QHeaderView>
#include <QTimer>
#include <QButtonGroup>
#include <QRadioButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace ptouch {
namespace {
constexpr int DefaultPollSeconds = 20;
constexpr int FreshnessMs = 10000;    // how long a tape reading counts as current
constexpr const char *PollSettingKey = "statusPollSeconds";
constexpr const char *GeometryKey = "window/geometry";
constexpr int LongRunLabels = 12;        // a run beyond either is confirmed first
constexpr double LongRunMm = 500.0;
constexpr const char *SplitterKey = "window/divider";   // "window/splitter" was the side-by-side one
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral(PTOUCH_APP_NAME));
    // Tall enough to show every group of controls where the screen allows it.
    const QScreen *screen = QGuiApplication::primaryScreen();
    resize(1040, screen ? std::clamp(screen->availableGeometry().height() - 60, 660, 1030)
                        : 660);

    m_config = Config::load();
    m_pollSeconds = std::max(0, QSettings().value(QString::fromLatin1(PollSettingKey),
                                                  DefaultPollSeconds).toInt());
    m_job = new PrintJob(this);
    connect(m_job, &PrintJob::progress, this, [this](const QString &m) { setBusy(true, m); });
    connect(m_job, &PrintJob::finished, this, [this](bool ok, const QString &message) {
        setBusy(false);
        if (ok)
            statusBar()->showMessage(message, 6000);
        else
            QMessageBox::warning(this, tr("Printing"), message);
        detectTape(true);
    });

    // Top to bottom: the strip as it will leave the printer, what it costs and
    // how it is cut; then the text, and in tabs what is said less often.
    m_splitter = new QSplitter(Qt::Vertical);
    m_splitter->addWidget(buildPreviewArea());
    m_splitter->addWidget(buildEditor());
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 0);
    m_splitter->setCollapsible(0, false);
    m_splitter->setCollapsible(1, false);
    setCentralWidget(m_splitter);

    // Actions are created and connected separately: the addAction() overload
    // taking a functor only exists from Qt 6.3 onwards.
    auto *menu = menuBar()->addMenu(tr("&Printer"));
    QAction *printAction = menu->addAction(tr("&Print"));
    printAction->setShortcut(QKeySequence::Print);
    connect(printAction, &QAction::triggered, this, &MainWindow::doPrint);
    QAction *pdfAction = menu->addAction(tr("Save as PDF …"));
    pdfAction->setShortcut(QKeySequence::Save);
    connect(pdfAction, &QAction::triggered, this, &MainWindow::savePdf);
    menu->addSeparator();
    QAction *setupAction = menu->addAction(tr("&Setup …"));
    connect(setupAction, &QAction::triggered, this, &MainWindow::openSetup);
    QAction *checkAction = menu->addAction(tr("Check tape &now"));
    checkAction->setShortcut(QKeySequence::Refresh);
    connect(checkAction, &QAction::triggered, this, [this] { detectTape(false); });

    // Return alone is a new line in the text; with Ctrl it prints, so a label
    // can be typed and sent without leaving the keyboard.
    for (const QKeySequence &keys : {QKeySequence(Qt::CTRL | Qt::Key_Return),
                                     QKeySequence(Qt::CTRL | Qt::Key_Enter)}) {
        auto *go = new QShortcut(keys, this);
        connect(go, &QShortcut::activated, this, &MainWindow::doPrint);
    }
    auto *list = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_L), this);
    connect(list, &QShortcut::activated, this, &MainWindow::editList);

    // Every check opens the Bluetooth connection and closes it again, and some
    // desktops announce each of those with a notification and a sound. So the
    // background check can be slowed down or switched off; the check before
    // printing happens regardless.
    QMenu *pollMenu = menu->addMenu(tr("Check tape &automatically"));
    auto *pollGroup = new QActionGroup(this);
    struct PollChoice {
        int seconds;
        QString text;
    };
    const PollChoice pollChoices[] = {
        {0, tr("Off — only at start and before printing")},
        {20, tr("Every 20 seconds")},
        {60, tr("Every minute")},
        {300, tr("Every 5 minutes")},
    };
    for (const PollChoice &choice : pollChoices) {
        QAction *a = pollMenu->addAction(choice.text);
        a->setCheckable(true);
        a->setChecked(choice.seconds == m_pollSeconds);
        pollGroup->addAction(a);
        const int seconds = choice.seconds;
        connect(a, &QAction::triggered, this, [this, seconds] { setPollInterval(seconds); });
    }
    menu->addSeparator();
    QAction *quitAction = menu->addAction(tr("&Quit"));
    quitAction->setShortcut(QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, &QWidget::close);

    m_templateMenu = menuBar()->addMenu(tr("&Templates"));
    QAction *saveTpl = m_templateMenu->addAction(tr("&Save current settings …"));
    connect(saveTpl, &QAction::triggered, this, &MainWindow::saveTemplate);
    QAction *manageTpl = m_templateMenu->addAction(tr("&Delete a template …"));
    connect(manageTpl, &QAction::triggered, this, &MainWindow::manageTemplates);
    m_templateMenu->addSeparator();
    connect(m_templateMenu, &QMenu::aboutToShow, this, [this] {
        // Rebuild the list each time — templates may have been added since.
        const QList<QAction *> actions = m_templateMenu->actions();
        for (int i = 3; i < actions.size(); ++i)
            m_templateMenu->removeAction(actions.at(i));
        QSettings s;
        s.beginGroup(QStringLiteral("templates"));
        for (const QString &name : s.childGroups()) {
            QAction *a = m_templateMenu->addAction(name);
            a->setData(name);
            connect(a, &QAction::triggered, this, &MainWindow::loadTemplate);
        }
    });

    auto *help = menuBar()->addMenu(tr("&Help"));
    QAction *diagAction = help->addAction(tr("Save &diagnostics report …"));
    connect(diagAction, &QAction::triggered, this, &MainWindow::saveDiagnostics);
    help->addSeparator();
    QAction *aboutAction =
        help->addAction(tr("About %1").arg(QStringLiteral(PTOUCH_APP_NAME)));
    connect(aboutAction, &QAction::triggered, this, [this] {
        QMessageBox::about(this, QStringLiteral(PTOUCH_APP_NAME),
                           QStringLiteral("<h3>%1 %2</h3>"
                                          "<p>Labels for Brother P-touch tape cassettes.</p>"
                                          "<p><a href=\"%3\">%3</a></p>")
                               .arg(QStringLiteral(PTOUCH_APP_NAME),
                                    QStringLiteral(PTOUCH_VERSION),
                                    QStringLiteral(PTOUCH_HOMEPAGE)));
    });

    buildToolBar();
    applyQueueOptions(queueOptions(m_config.printer));
    restoreSettings();
    artworkKindChanged();           // rows that do not apply start hidden
    {
        // Where the window and its divider were left. Keys of their own: the
        // label settings beside them are older and stay as they are.
        const QSettings s;
        const QByteArray geometry = s.value(QString::fromLatin1(GeometryKey)).toByteArray();
        if (!geometry.isEmpty())
            restoreGeometry(geometry);
        const QByteArray split = s.value(QString::fromLatin1(SplitterKey)).toByteArray();
        if (!split.isEmpty())
            m_splitter->restoreState(split);
    }
    // Ready to type: the example text is selected, so the first key replaces it.
    m_text->setFocus();
    m_text->selectAll();
    m_building = false;
    m_detectedAt.start();
    refresh();

    // Keep an eye on which tape is loaded — only while the window is visible, so
    // the printer is not kept awake needlessly, and never during a job: the CUPS
    // backend is reading the printer's replies on the same port then.
    m_poll = new QTimer(this);
    connect(m_poll, &QTimer::timeout, this, [this] {
        if (isVisible() && !isMinimized() && !m_job->running())
            detectTape(true);
    });
    setPollInterval(m_pollSeconds);

    // Ask the printer what it holds, and look whether everything is set up.
    // Neither on this thread: with the printer switched off each question runs
    // into its timeout, and a window that waits for that stands still - long
    // enough for the desktop to call it unresponsive. And a printer that is
    // merely off is no reason to open the setup dialog.
    QTimer::singleShot(0, this, [this] {
        detectTape(false);
        checkSetupAsync(this, [this](const SetupState &state) {
            if (state.installed())
                return;
            statusBar()->showMessage(tr("Setup incomplete — see Printer → Setup"), 12000);
            QTimer::singleShot(400, this, &MainWindow::openSetup);
        });
    });
}

MainWindow::~MainWindow()
{
    // The status worker talks to a Bluetooth port and can be mid-query when the
    // window closes. Letting it finish avoids tearing a running thread down.
    if (!m_worker)
        return;
    disconnect(m_worker, nullptr, this, nullptr);   // nothing calls into a dying window
    if (m_worker->isRunning() && !m_worker->wait(5000)) {
        // A read that never returns must not take the process down with it. The
        // worker is a child of this window, so it would be destroyed here — and
        // QThread aborts when it is destroyed while still running. Disowning it
        // leaves it to the deleteLater() it is already connected to; should the
        // event loop be gone by then, a leak in a process that is exiting anyway
        // is the cheaper of the two outcomes.
        m_worker->setParent(nullptr);
        m_worker.clear();
    }
}

void MainWindow::demoContent()
{
    m_demoMode = true;              // no printer chatter while posing for the camera
    m_poll->stop();
    m_text->setPlainText(tr("⚡ Fuse box\nF3 · 16 A"));
    m_tape->setCurrentIndex(tapeIndex(12.0));
    m_copies->setValue(2);
    if (qrAvailable()) {
        m_artworkKind->setCurrentIndex(m_artworkKind->findData(int(CodeType::Qr)));
        m_artworkData->setText(QStringLiteral("https://github.com/tombueng/ptouch-studio"));
    }
    m_detected = 12.0;
    m_detectedAt.restart();
    m_status.mediaType = QCoreApplication::translate("Printer", "laminated");
    refresh();
    updateStatusLabel();
    statusBar()->showMessage(tr("Ready"));
}

// The bar across the top: the one button that spends tape, the picture's zoom,
// and at the right what the printer holds.
void MainWindow::buildToolBar()
{
    QToolBar *bar = addToolBar(tr("Main"));
    bar->setObjectName(QStringLiteral("main"));
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->setToolButtonStyle(Qt::ToolButtonFollowStyle);

    m_printButton = new QPushButton(tr("Print"));
    m_printButton->setDefault(true);
    m_printButton->setIcon(QIcon::fromTheme(QStringLiteral("document-print")));
    QFont strong = m_printButton->font();
    strong.setBold(true);
    m_printButton->setFont(strong);
    m_printButton->setMinimumHeight(m_printButton->sizeHint().height() + 6);
    m_printButton->setMinimumWidth(170);
    m_printButton->setToolTip(tr("Print (Ctrl+P or Ctrl+Return)"));
    connect(m_printButton, &QPushButton::clicked, this, &MainWindow::doPrint);
    bar->addWidget(m_printButton);

    m_cancelButton = new QPushButton(tr("Cancel job"));
    m_cancelButton->setToolTip(tr("Takes the job out of the queue — possible until its "
                                  "data has gone to the printer."));
    connect(m_cancelButton, &QPushButton::clicked, this, [this] { m_job->cancel(); });
    // In a tool bar a widget is shown and hidden through its action.
    m_cancelAction = bar->addWidget(m_cancelButton);
    m_cancelAction->setVisible(false);

    m_pdfButton = new QPushButton(tr("Save as PDF …"));
    m_pdfButton->setIcon(QIcon::fromTheme(QStringLiteral("document-save-as")));
    m_pdfButton->setFlat(true);
    connect(m_pdfButton, &QPushButton::clicked, this, &MainWindow::savePdf);
    bar->addWidget(m_pdfButton);

    auto *templates = new QToolButton;
    templates->setText(tr("Templates"));
    templates->setMenu(m_templateMenu);
    templates->setPopupMode(QToolButton::InstantPopup);
    templates->setToolTip(tr("Settings saved under a name: everything but the text"));
    bar->addWidget(templates);
    bar->addSeparator();

    struct ZoomAction {
        QString text, tip;
        void (PreviewWidget::*slot)();
    };
    const ZoomAction zoomActions[] = {
        {tr("Fit"), tr("The whole strip, as large as the window allows"), &PreviewWidget::zoomFit},
        {tr("1:1"), tr("As large as the tape is (as near as the screen's own figures allow)"),
         &PreviewWidget::zoomActual},
        {tr("−"), tr("Smaller (Ctrl + mouse wheel)"), &PreviewWidget::zoomOut},
        {tr("+"), tr("Larger (Ctrl + mouse wheel)"), &PreviewWidget::zoomIn},
    };
    for (const ZoomAction &z : zoomActions) {
        QAction *a = bar->addAction(z.text);
        a->setToolTip(z.tip);
        connect(a, &QAction::triggered, m_preview, z.slot);
    }

    auto *gap = new QWidget;
    gap->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(gap);

    // The printer, always in sight: what it is, whether it is ready, what it holds.
    m_tapeStatus = new QLabel(tr("Looking for the printer …"));
    m_tapeStatus->setFrameShape(QFrame::StyledPanel);
    m_tapeStatus->setMargin(4);
    m_tapeStatus->setToolTip(tr("What the printer reports. F5 asks again."));
    bar->addWidget(m_tapeStatus);

    auto *tapeLabel = new QLabel(tr("  Lay out for "));
    bar->addWidget(tapeLabel);
    m_tape = new QComboBox;
    for (const Tape &t : tapes())
        m_tape->addItem((t.tube ? tr("%1 mm heat-shrink tube") : tr("%1 mm"))
                            .arg(t.widthMm, 0, 'g', 3), t.widthMm);
    m_tape->setCurrentIndex(3);            // 12 mm
    m_tape->setToolTip(tr("The tape the label is laid out for. It follows the printer "
                          "until another is picked here."));
    connect(m_tape, &QComboBox::currentIndexChanged, this, &MainWindow::tapeChanged);
    bar->addWidget(m_tape);
}

// A strip of colour with a message in it, and room for the button that fixes
// what it says. The colour comes from the palette (see setTone).
static QFrame *messageBar(QLabel *message, QPushButton *action)
{
    auto *bar = new QFrame;
    bar->setFrameShape(QFrame::StyledPanel);
    bar->setAutoFillBackground(true);
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(8, 4, 8, 4);
    message->setWordWrap(true);
    row->addWidget(message, 1);
    if (action)
        row->addWidget(action);
    bar->setVisible(false);
    return bar;
}

QWidget *MainWindow::buildPreviewArea()
{
    auto *pane = new QWidget;
    auto *v = new QVBoxLayout(pane);
    v->setContentsMargins(9, 6, 9, 0);

    m_preview = new PreviewWidget;
    v->addWidget(m_preview, 1);
    // A click on a label of the run makes it the one on show.
    connect(m_preview, &PreviewWidget::labelClicked, this,
            [this](int index) { m_previewIndex->setValue(index + 1); });

    // Under the picture: how the job is cut, what it takes off the cassette,
    // and - for a run - which label is the one on show.
    auto *summary = new QHBoxLayout;
    summary->addWidget(new QLabel(tr("Comes out as")));
    m_comesOut = new QComboBox;
    m_comesOut->setToolTip(tr("One strip cut once at its end wastes the least tape: every "
                              "cut costs the stretch between print head and cutter. "
                              "Scored: the tape is cut, its backing is not, so each label "
                              "peels off the strip."));
    connect(m_comesOut, &QComboBox::activated, this, &MainWindow::comesOutChosen);
    summary->addWidget(m_comesOut);
    summary->addSpacing(10);

    // What the picture cannot say: the label's size, and what the job takes
    // off the cassette. A label, not painted text, so it can be selected.
    m_caption = new QLabel;
    m_caption->setWordWrap(true);
    m_caption->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary->addWidget(m_caption, 1);

    m_previewNav = new QWidget;
    auto *nav = new QHBoxLayout(m_previewNav);
    nav->setContentsMargins(0, 0, 0, 0);
    m_previewIndex = new QSpinBox;
    m_previewIndex->setRange(1, 1);
    m_previewIndex->setEnabled(false);
    m_previewIndex->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_previewIndex->setAlignment(Qt::AlignCenter);
    connect(m_previewIndex, &QSpinBox::valueChanged, this, &MainWindow::refresh);
    auto *before = new QToolButton;
    before->setText(tr("◀"));
    before->setToolTip(tr("The label before"));
    auto *after = new QToolButton;
    after->setText(tr("▶"));
    after->setToolTip(tr("The next label"));
    connect(before, &QToolButton::clicked, m_previewIndex, &QSpinBox::stepDown);
    connect(after, &QToolButton::clicked, m_previewIndex, &QSpinBox::stepUp);
    nav->addWidget(new QLabel(tr("Label")));
    nav->addWidget(before);
    nav->addWidget(m_previewIndex);
    nav->addWidget(after);
    m_previewNav->setVisible(false);
    summary->addWidget(m_previewNav);
    v->addLayout(summary);

    // What "Comes out as" stands for. The three hold the state - templates and
    // settings read and write them as before - and are never shown themselves.
    m_cut = new QCheckBox(tr("Cut automatically"), pane);
    m_cut->setChecked(true);
    m_halfCut = new QCheckBox(tr("Half cut"), pane);
    m_halfCut->setChecked(true);
    for (QCheckBox *c : {m_cut, m_halfCut}) {
        c->setVisible(false);
        connect(c, &QCheckBox::toggled, this, &MainWindow::refresh);
    }

    // Another tape in the printer than the label is laid out for: said here,
    // with the button that settles it, and again before anything is printed.
    m_mismatch = new QLabel;
    m_adopt = new QPushButton;
    connect(m_adopt, &QPushButton::clicked, this, &MainWindow::adoptDetectedTape);
    m_tapeBar = messageBar(m_mismatch, m_adopt);
    v->addWidget(m_tapeBar);

    // What is wrong with the label itself: text too long, a field nobody fills.
    m_warning = new QLabel;
    m_warnBar = messageBar(m_warning, nullptr);
    v->addWidget(m_warnBar);

    m_progress = new QProgressBar;
    m_progress->setRange(0, 0);            // indeterminate
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    m_progress->hide();
    v->addWidget(m_progress);
    return pane;
}

QWidget *MainWindow::buildEditor()
{
    auto *pane = new QWidget;
    auto *v = new QVBoxLayout(pane);
    v->setContentsMargins(9, 4, 9, 4);

    m_text = new QPlainTextEdit(tr("Example"));
    m_text->setPlaceholderText(tr("Type the label. Each line becomes a line on it."));
    QFont larger = m_text->font();
    larger.setPointSizeF(larger.pointSizeF() + 2);
    m_text->setFont(larger);
    m_text->setMinimumHeight(64);
    m_text->setMaximumHeight(130);
    connect(m_text, &QPlainTextEdit::textChanged, this, &MainWindow::refresh);
    v->addWidget(m_text, 1);

    // One row for how the text looks.
    auto *format = new QHBoxLayout;
    m_font = new QFontComboBox;
    m_font->setMaximumWidth(200);
    m_font->setToolTip(tr("Font"));
    connect(m_font, &QFontComboBox::currentFontChanged, this, &MainWindow::refresh);
    format->addWidget(m_font);

    format->addWidget(new QLabel(tr("Size")));
    m_autoSize = new QCheckBox(tr("Automatic"));
    m_autoSize->setChecked(true);
    m_autoSize->setToolTip(tr("As large as the tape allows"));
    m_size = new QDoubleSpinBox;
    m_size->setRange(4, 200);
    m_size->setValue(20);
    m_size->setSuffix(tr(" pt"));
    connect(m_autoSize, &QCheckBox::toggled, this, &MainWindow::refresh);
    connect(m_size, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    format->addWidget(m_autoSize);
    format->addWidget(m_size);

    m_bold = new QCheckBox(tr("Bold"));
    m_bold->setChecked(true);
    m_italic = new QCheckBox(tr("Italic"));
    for (QCheckBox *c : {m_bold, m_italic}) {
        connect(c, &QCheckBox::toggled, this, &MainWindow::refresh);
        format->addWidget(c);
    }

    m_align = new QComboBox;
    m_align->addItem(tr("Left"), int(Align::Left));
    m_align->addItem(tr("Center"), int(Align::Center));
    m_align->addItem(tr("Right"), int(Align::Right));
    m_align->setCurrentIndex(1);
    m_align->setToolTip(tr("Alignment"));
    connect(m_align, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    format->addWidget(m_align);

    m_direction = new QComboBox;
    m_direction->addItem(tr("Along the tape"), int(Direction::Along));
    m_direction->addItem(tr("Across the tape"), int(Direction::Across));
    m_direction->addItem(tr("Stacked letters"), int(Direction::Stacked));
    m_direction->setToolTip(tr("Across: the text turned a quarter turn and sized to span the "
                               "tape — a word makes a short label, for spines, cable ends and "
                               "wide tape. Stacked: the letters upright, one below the other "
                               "along the tape."));
    connect(m_direction, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    format->addWidget(m_direction);
    format->addStretch(1);

    m_symbolButton = new QPushButton(tr("Insert symbol …"));
    connect(m_symbolButton, &QPushButton::clicked, this, &MainWindow::insertSymbol);
    m_fieldButton = new QPushButton(tr("Insert field …"));
    m_fieldButton->setToolTip(tr("A field is filled in per label of a run: a counter, "
                                 "the date, or a column of the loaded data."));
    connect(m_fieldButton, &QPushButton::clicked, this, &MainWindow::insertField);
    format->addWidget(m_symbolButton);
    format->addWidget(m_fieldButton);
    v->addLayout(format);

    m_tabs = new QTabWidget;
    m_tabLabel = buildLabelTab();
    m_tabCable = buildCableTab();
    m_tabRun = buildRunTab();
    m_tabPrinter = buildPrinterTab();
    m_tabs->addTab(m_tabLabel, tr("Label"));
    m_tabs->addTab(m_tabCable, tr("Cable"));
    m_tabs->addTab(m_tabRun, tr("Run"));
    m_tabs->addTab(m_tabPrinter, tr("Printer"));
    v->addWidget(m_tabs);
    return pane;
}

QWidget *MainWindow::buildLabelTab()
{
    auto *page = new QWidget;
    auto *columns = new QHBoxLayout(page);

    auto *left = new QFormLayout;
    auto *lengthRow = new QHBoxLayout;
    m_autoLength = new QCheckBox(tr("Automatic"));
    m_autoLength->setChecked(true);
    m_length = new QDoubleSpinBox;
    m_length->setRange(8, 500);
    m_length->setValue(50);
    m_length->setSuffix(tr(" mm"));
    connect(m_autoLength, &QCheckBox::toggled, this, &MainWindow::refresh);
    connect(m_length, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    lengthRow->addWidget(m_autoLength);
    lengthRow->addWidget(m_length);
    lengthRow->addStretch(1);
    left->addRow(tr("Length"), lengthRow);

    m_artworkKind = new QComboBox;
    m_artworkKind->addItem(tr("None"), int(CodeType::None));
    m_artworkKind->addItem(tr("Picture …"), -1);          // -1 marks the file case
    m_artworkKind->addItem(tr("QR code"), int(CodeType::Qr));
    m_artworkKind->addItem(tr("Barcode (Code 128)"), int(CodeType::Code128));
    if (!qrAvailable())
        m_artworkKind->removeItem(2);   // built without libqrencode
    connect(m_artworkKind, &QComboBox::currentIndexChanged,
            this, &MainWindow::artworkKindChanged);
    left->addRow(tr("Add QR, barcode or picture"), m_artworkKind);

    m_artworkRow = new QWidget;
    auto *artRow = new QHBoxLayout(m_artworkRow);
    artRow->setContentsMargins(0, 0, 0, 0);
    m_artworkData = new QLineEdit;
    m_artworkData->setPlaceholderText(tr("Content of the code"));
    m_artworkBrowse = new QPushButton(tr("Choose …"));
    connect(m_artworkData, &QLineEdit::textChanged, this, &MainWindow::refresh);
    connect(m_artworkBrowse, &QPushButton::clicked, this, &MainWindow::chooseArtwork);
    artRow->addWidget(m_artworkData, 1);
    artRow->addWidget(m_artworkBrowse);
    m_artworkRowLabel = new QLabel(tr("Content"));
    left->addRow(m_artworkRowLabel, m_artworkRow);

    m_artworkSide = new QComboBox;
    m_artworkSide->addItem(tr("Left"), int(Spec::Side::Left));
    m_artworkSide->addItem(tr("Right"), int(Spec::Side::Right));
    connect(m_artworkSide, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    m_artworkSideLabel = new QLabel(tr("Side"));
    left->addRow(m_artworkSideLabel, m_artworkSide);

    // Heat-shrink tube only, and only for a piece of its own.
    m_tubeTail = new QCheckBox(tr("Center the text on the piece"));
    m_tubeTail->setToolTip(tr("Follows the label with as much blank tube as the printer "
                              "feeds ahead of it (23 mm), so the text sits in the middle of "
                              "the piece and not at its end. For a single label."));
    connect(m_tubeTail, &QCheckBox::toggled, this, &MainWindow::refresh);
    left->addRow(m_tubeTail);
    columns->addLayout(left, 1);
    columns->addSpacing(24);

    auto *right = new QFormLayout;
    m_margin = new QDoubleSpinBox;
    m_margin->setRange(0, 40);
    m_margin->setValue(3);
    m_margin->setSuffix(tr(" mm"));
    connect(m_margin, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    right->addRow(tr("Blank at each end"), m_margin);

    m_lineSpacing = new QDoubleSpinBox;
    m_lineSpacing->setRange(0.6, 3.0);
    m_lineSpacing->setSingleStep(0.05);
    m_lineSpacing->setValue(1.1);
    connect(m_lineSpacing, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    right->addRow(tr("Line spacing"), m_lineSpacing);

    m_frame = new QCheckBox(tr("Frame"));
    m_mirror = new QCheckBox(tr("Mirror (tape read from behind)"));
    for (QCheckBox *c : {m_frame, m_mirror}) {
        connect(c, &QCheckBox::toggled, this, &MainWindow::refresh);
        right->addRow(c);
    }
    columns->addLayout(right, 1);
    return page;
}

QWidget *MainWindow::buildCableTab()
{
    auto *page = new QWidget;
    auto *v = new QVBoxLayout(page);

    // Labels for cables take their length from the cable.
    auto *shapeRow = new QHBoxLayout;
    m_form = new QComboBox;
    m_form->addItem(tr("Flat label"), int(Form::Plain));
    m_form->addItem(tr("Cable wrap"), int(Form::CableWrap));
    m_form->addItem(tr("Cable flag"), int(Form::Flag));
    m_cable = new QDoubleSpinBox;
    m_cable->setRange(0.5, 100);
    m_cable->setDecimals(1);
    m_cable->setValue(6.0);
    m_cable->setPrefix(tr("Cable Ø "));
    m_cable->setSuffix(tr(" mm"));
    m_cable->setToolTip(tr("Diameter of the cable"));
    connect(m_form, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    connect(m_cable, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    shapeRow->addWidget(new QLabel(tr("Shape")));
    shapeRow->addWidget(m_form);
    shapeRow->addWidget(m_cable);
    shapeRow->addStretch(1);
    v->addLayout(shapeRow);

    auto *explain = new QLabel(tr("Cable wrap: winds around the cable — as long as the cable is "
                                  "round, the text along the cable and repeated. Cable flag: folds "
                                  "around the cable and sticks to itself — the text at both ends, "
                                  "blank where it goes around."));
    explain->setWordWrap(true);
    v->addWidget(explain);
    v->addStretch(1);
    return page;
}

// A run: several labels from one text, its fields filled per label.
QWidget *MainWindow::buildRunTab()
{
    auto *page = new QWidget;
    auto *v = new QVBoxLayout(page);

    auto *source = new QHBoxLayout;
    source->addWidget(new QLabel(tr("Labels from")));
    m_runMode = new QButtonGroup(this);
    const QString names[] = {tr("This text"), tr("A counter"), tr("A typed list"),
                             tr("A table (CSV, JSON, pasted)")};
    for (int i = 0; i < 4; ++i) {
        auto *radio = new QRadioButton(names[i]);
        m_runMode->addButton(radio, i);
        source->addWidget(radio);
    }
    m_runMode->button(RunSingle)->setChecked(true);
    connect(m_runMode, &QButtonGroup::idClicked, this, &MainWindow::runModeChosen);
    source->addStretch(1);
    m_copies = new QSpinBox;
    m_copies->setRange(1, 99);
    m_copies->setToolTip(tr("Every label this many times, one after another"));
    connect(m_copies, &QSpinBox::valueChanged, this, &MainWindow::refresh);
    source->addWidget(new QLabel(tr("Copies of each")));
    source->addWidget(m_copies);
    v->addLayout(source);

    m_runStack = new QStackedWidget;
    const auto hint = [](const QString &text) {
        auto *l = new QLabel(text);
        l->setWordWrap(true);
        return l;
    };
    const auto row = [](QWidget *pageWidget) {
        auto *h = new QHBoxLayout(pageWidget);
        h->setContentsMargins(0, 0, 0, 0);
        return h;
    };

    auto *single = new QWidget;
    row(single)->addWidget(hint(tr("One label, from the text above.")), 1);
    m_runStack->addWidget(single);

    auto *counter = new QWidget;
    auto *countRow = row(counter);
    m_runCount = new QSpinBox;
    m_runCount->setRange(1, 999);
    m_runStart = new QSpinBox;
    m_runStart->setRange(-999999, 99999999);
    m_runStart->setValue(1);
    m_runStep = new QSpinBox;
    m_runStep->setRange(-9999, 9999);
    m_runStep->setValue(1);
    countRow->addWidget(new QLabel(tr("Count")));
    countRow->addWidget(m_runCount);
    countRow->addWidget(new QLabel(tr("starting at")));
    countRow->addWidget(m_runStart);
    countRow->addWidget(new QLabel(tr("step")));
    countRow->addWidget(m_runStep);
    countRow->addSpacing(12);
    countRow->addWidget(hint(tr("{n} in the text is the counter; {date} and {time} come from "
                                "the clock.")), 1);
    for (QSpinBox *b : {m_runCount, m_runStart, m_runStep})
        connect(b, &QSpinBox::valueChanged, this, &MainWindow::refresh);
    m_runStack->addWidget(counter);

    auto *list = new QWidget;
    auto *listRow = row(list);
    auto *dataList = new QPushButton(tr("Type a list …"));
    dataList->setToolTip(tr("Type or paste the labels, one per line."));
    connect(dataList, &QPushButton::clicked, this, &MainWindow::editList);
    listRow->addWidget(dataList);
    listRow->addSpacing(12);
    listRow->addWidget(hint(tr("One label per line. The text above shows each entry as "
                               "{label}.")), 1);
    m_runStack->addWidget(list);

    auto *table = new QWidget;
    auto *tableRow = row(table);
    auto *dataImport = new QPushButton(tr("Open CSV/JSON …"));
    dataImport->setToolTip(tr("A CSV or JSON table; its columns become fields."));
    auto *dataPaste = new QPushButton(tr("Paste from spreadsheet"));
    dataPaste->setToolTip(tr("Cells copied from a spreadsheet, first row naming the "
                             "columns — or plain lines, taken as a list."));
    connect(dataImport, &QPushButton::clicked, this, &MainWindow::importData);
    connect(dataPaste, &QPushButton::clicked, this, &MainWindow::pasteData);
    tableRow->addWidget(dataImport);
    tableRow->addWidget(dataPaste);
    tableRow->addSpacing(12);
    tableRow->addWidget(hint(tr("One label per row. Its columns become fields: {column} in "
                                "the text.")), 1);
    m_runStack->addWidget(table);
    m_runStack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    v->addWidget(m_runStack);

    auto *dataRow = new QHBoxLayout;
    m_dataInfo = new QLabel(tr("None"));
    m_dataInfo->setWordWrap(true);
    m_dataInfo->setVisible(false);
    m_dataClear = new QPushButton(tr("Remove"));
    m_dataClear->setVisible(false);
    connect(m_dataClear, &QPushButton::clicked, this, &MainWindow::clearData);
    dataRow->addWidget(m_dataInfo, 1);
    dataRow->addWidget(m_dataClear);
    v->addLayout(dataRow);

    // The rows of an imported table or a typed list: which of them are printed,
    // and what they say. Edits stay in the window; the file is not touched.
    m_rowsPanel = new QWidget;
    auto *rows = new QVBoxLayout(m_rowsPanel);
    rows->setContentsMargins(0, 0, 0, 0);
    auto *rowsHead = new QHBoxLayout;
    m_rowsInfo = new QLabel;
    auto *tickAll = new QPushButton(tr("All"));
    auto *tickNone = new QPushButton(tr("None"));
    tickAll->setToolTip(tr("Print every row"));
    tickNone->setToolTip(tr("Untick every row, to then pick a few"));
    connect(tickAll, &QPushButton::clicked, this, [this] { tickAllRows(true); });
    connect(tickNone, &QPushButton::clicked, this, [this] { tickAllRows(false); });
    rowsHead->addWidget(m_rowsInfo, 1);
    rowsHead->addWidget(tickAll);
    rowsHead->addWidget(tickNone);
    rows->addLayout(rowsHead);
    m_table = new QTableWidget;
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setMinimumHeight(110);
    m_table->setMaximumHeight(230);
    m_table->setToolTip(tr("Ticked rows are printed. Click a row to see its label, "
                           "double-click a cell to change it."));
    connect(m_table, &QTableWidget::itemChanged, this, &MainWindow::rowEdited);
    connect(m_table, &QTableWidget::currentCellChanged, this,
            [this](int row, int, int before, int) { if (row != before) showRow(row); });
    rows->addWidget(m_table);
    m_rowsPanel->setVisible(false);
    v->addWidget(m_rowsPanel);
    v->addStretch(1);
    return page;
}

QWidget *MainWindow::buildPrinterTab()
{
    auto *page = new QWidget;
    auto *columns = new QHBoxLayout(page);

    // What only some printers can do. The queue says which; the group stays
    // hidden when it offers nothing of the kind.
    m_printerGroup = new QGroupBox(tr("What this printer's queue offers"));
    auto *printerForm = new QFormLayout(m_printerGroup);
    m_resolution = new QComboBox;
    m_resolution->setToolTip(tr("Finer along the tape helps small text and codes; "
                                "draft prints faster."));
    m_resolutionLabel = new QLabel(tr("Resolution"));
    // Shown only where the queue cuts by a count - which so far is experimental.
    m_cutEvery = new QComboBox;
    m_cutEvery->addItem(tr("Once, at the end"), 0);
    m_cutEvery->addItem(tr("After every label"), 1);
    m_cutEveryLabel = new QLabel(tr("Cut"));
    m_chain = new QCheckBox(tr("Chain printing"));
    m_chain->setToolTip(tr("Experimental. No feed and cut when the job ends: the last label "
                           "stays in the printer until the next job, or the feed button, "
                           "pushes it out. On a PT-P950NW that next job lost its print."));
    connect(m_cutEvery, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    connect(m_chain, &QCheckBox::toggled, this, &MainWindow::refresh);
    connect(m_resolution, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    printerForm->addRow(m_resolutionLabel, m_resolution);
    printerForm->addRow(m_cutEveryLabel, m_cutEvery);
    printerForm->addRow(m_chain);
    m_printerGroup->setVisible(false);
    columns->addWidget(m_printerGroup, 1);

    // The picture's colors. The printer says what the cassette holds - but a
    // tube is "white" to it whatever its color, and it says nothing while it
    // is off; so both can be picked by hand.
    auto *colorGroup = new QGroupBox(tr("Colors in the preview"));
    auto *colorForm = new QFormLayout(colorGroup);
    m_tapeColour = new QComboBox;
    m_tapeColour->addItem(tr("As the printer says"), 0);
    const QPair<QString, int> tapeChoices[] = {
        {tr("White"), 0x01}, {tr("Yellow"), 0x06}, {tr("Clear"), 0x03}, {tr("Red"), 0x04},
        {tr("Blue"), 0x05}, {tr("Green"), 0x07}, {tr("Black"), 0x08}, {tr("Silver"), 0x22},
        {tr("Gold"), 0x23}};
    for (const auto &c : tapeChoices)
        m_tapeColour->addItem(c.first, c.second);
    m_inkColour = new QComboBox;
    m_inkColour->addItem(tr("As the printer says"), 0);
    const QPair<QString, int> inkChoices[] = {
        {tr("Black"), 0x08}, {tr("White"), 0x01}, {tr("Red"), 0x04},
        {tr("Blue"), 0x05}, {tr("Gold"), 0x0a}};
    for (const auto &c : inkChoices)
        m_inkColour->addItem(c.first, c.second);
    m_tapeColour->setToolTip(tr("Color of the tape in the preview. It changes nothing "
                                "about the print. A heat-shrink tube is reported as white "
                                "whatever its color."));
    m_inkColour->setToolTip(tr("Color of the text in the preview. It changes nothing "
                               "about the print."));
    for (QComboBox *c : {m_tapeColour, m_inkColour}) {
        connect(c, &QComboBox::currentIndexChanged, this, [this] {
            updatePreviewColours();
            if (!m_building)
                storeSettings();
        });
    }
    colorForm->addRow(tr("Tape"), m_tapeColour);
    colorForm->addRow(tr("Text"), m_inkColour);
    columns->addWidget(colorGroup, 1);
    columns->addStretch(1);
    return page;
}

// What "Comes out as" offers depends on the queue (half cut) and on what is
// loaded (a tube has no backing to leave whole).
void MainWindow::rebuildComesOut()
{
    const QSignalBlocker blocker(m_comesOut);
    const Tape *tape = tapeFor(m_tape ? m_tape->currentData().toDouble() : 12.0);
    const bool scored = m_queue.has(QStringLiteral("HalfCut")) && !(tape && tape->tube);
    m_comesOut->clear();
    m_comesOut->addItem(tr("One strip, cut once at the end"), ComesStrip);
    if (scored)
        m_comesOut->addItem(tr("One strip, scored to peel apart"), ComesScored);
    m_comesOut->addItem(tr("Separate pieces (cut after every label)"), ComesPieces);
    m_comesOut->addItem(tr("Not cut — stays in the printer"), ComesUncut);
    syncComesOut();
}

void MainWindow::syncComesOut()
{
    int now = ComesStrip;
    if (!m_cut->isChecked())
        now = ComesUncut;
    else if (m_cutEvery->currentData().toInt() >= 1)
        now = ComesPieces;
    else if (m_halfCut->isChecked() && m_comesOut->findData(ComesScored) >= 0)
        now = ComesScored;
    const QSignalBlocker blocker(m_comesOut);
    m_comesOut->setCurrentIndex(std::max(0, m_comesOut->findData(now)));
}

void MainWindow::comesOutChosen(int index)
{
    const int choice = m_comesOut->itemData(index).toInt();
    const bool wasBuilding = m_building;
    m_building = true;                     // one refresh for the three, below
    m_cut->setChecked(choice != ComesUncut);
    if (choice == ComesPieces) {
        if (m_cutEvery->currentData().toInt() < 1)
            m_cutEvery->setCurrentIndex(m_cutEvery->findData(1));
    } else {
        m_cutEvery->setCurrentIndex(m_cutEvery->findData(0));
    }
    if (choice == ComesScored)
        m_halfCut->setChecked(true);
    else if (choice == ComesStrip && m_comesOut->findData(ComesScored) >= 0)
        m_halfCut->setChecked(false);      // only where "scored" was the alternative
    m_building = wasBuilding;
    refresh();
}

// The radio buttons of the Run tab. They say where the labels come from; the
// state itself stays where it was - the count, the loaded data.
void MainWindow::runModeChosen(int mode)
{
    const bool hasData = !m_data.rows.isEmpty();
    const bool isList = hasData && !m_listText.isEmpty();
    switch (mode) {
    case RunSingle:
        if (hasData)
            clearData();
        m_runCount->setValue(1);
        break;
    case RunCounter:
        if (hasData)
            clearData();
        if (m_runCount->value() < 2)
            m_runCount->setValue(2);
        break;
    case RunList:
        if (hasData && !isList)
            clearData();
        m_runStack->setCurrentIndex(RunList);
        if (!isList)
            editList();
        break;
    case RunTable:
        if (isList)
            clearData();
        break;
    }
    m_runMode->button(mode)->setChecked(true);
    syncRunMode();
}

void MainWindow::syncRunMode()
{
    int mode = m_runMode->checkedId();
    const bool hasData = !m_data.rows.isEmpty();
    if (hasData)
        mode = m_listText.isEmpty() ? RunTable : RunList;
    else if (m_runCount->value() > 1)
        mode = RunCounter;
    m_runMode->button(mode)->setChecked(true);
    m_runStack->setCurrentIndex(mode);
    m_dataInfo->setVisible(hasData);
}

Spec MainWindow::collectSpec() const
{
    Spec s;
    s.text = m_text->toPlainText().isEmpty() ? tr(" ") : m_text->toPlainText();
    s.tapeMm = m_tape->currentData().toDouble();
    s.family = m_font->currentFont().family();
    s.bold = m_bold->isChecked();
    s.italic = m_italic->isChecked();
    s.autoSize = m_autoSize->isChecked();
    s.sizePt = m_size->value();
    s.align = Align(m_align->currentData().toInt());
    s.direction = Direction(m_direction->currentData().toInt());
    s.form = Form(m_form->currentData().toInt());
    s.cableMm = m_cable->value();
    s.autoLength = m_autoLength->isChecked();
    s.lengthMm = m_length->value();
    s.marginMm = m_margin->value();
    s.lineSpacing = m_lineSpacing->value();
    s.frame = m_frame->isChecked();
    s.mirror = m_mirror->isChecked();
    s.autocut = m_cut->isChecked();
    s.copies = m_copies->value();
    s.cutEvery = m_cutEvery->currentData().toInt();
    s.halfCut = m_halfCut->isChecked();
    s.chain = m_chain->isChecked() && s.autocut && experimentalOptions();
    s.resolution = m_resolution->currentData().toString();
    s.tubeTail = m_tubeTail->isChecked();
    s.model = m_config.model;   // decides how much of the tape the head reaches

    const int kind = m_artworkKind->currentData().toInt();
    if (kind == -1)
        s.picturePath = m_artworkData->text();
    else if (kind != int(CodeType::None)) {
        s.codeType = CodeType(kind);
        s.codeData = m_artworkData->text();
    }
    s.artworkSide = Spec::Side(m_artworkSide->currentData().toInt());
    return s;
}

void MainWindow::refresh()
{
    if (m_building)
        return;
    const Spec pattern = collectSpec();
    m_size->setEnabled(!pattern.autoSize);
    m_length->setEnabled(!pattern.autoLength);
    m_cable->setEnabled(pattern.form != Form::Plain);
    m_cable->setVisible(pattern.form != Form::Plain);   // a flat label has no cable
    const Tape *medium = tapeFor(pattern.tapeMm);
    m_tubeTail->setVisible(medium && medium->tube);
    syncComesOut();
    m_cutEvery->setEnabled(pattern.autocut);
    m_chain->setEnabled(pattern.autocut);

    // With a table every row is a label; without one the count decides.
    const bool hasData = !m_data.rows.isEmpty();
    m_runCount->setEnabled(!hasData);
    RunOptions run;
    run.start = m_runStart->value();
    run.step = m_runStep->value();
    run.count = hasData ? 0 : m_runCount->value();
    const DataSet ticked = selectRows(m_data, m_rowOn);
    if (hasData && ticked.rows.isEmpty()) {
        // Without rows buildBatch would print the bare text, braces and all.
        m_batch = Batch();
        m_batch.errors << tr("No row is ticked — nothing to print.");
    } else {
        m_batch = buildBatch(pattern, ticked, run);
    }
    if (hasData) {
        QStringList fields;
        for (const QString &f : std::as_const(m_data.fields))
            fields << QStringLiteral("{%1}").arg(f);
        m_dataInfo->setText(tr("%1 — %2 labels. Fields: %3")
                                .arg(m_dataSource)
                                .arg(ticked.rows.size())
                                .arg(fields.join(QStringLiteral(" "))));
        m_rowsInfo->setText(tr("%1 of %2 rows ticked for printing")
                                .arg(ticked.rows.size()).arg(m_data.rows.size()));
    }

    {
        const QSignalBlocker blocker(m_previewIndex);
        m_previewIndex->setRange(1, std::max(1, m_batch.size()));
        m_previewIndex->setSuffix(m_batch.size() > 1 ? tr(" of %1").arg(m_batch.size())
                                                     : QString());
        m_previewIndex->setEnabled(m_batch.size() > 1);
        m_previewNav->setVisible(m_batch.size() > 1);
    }
    const int shown = std::clamp(m_previewIndex->value() - 1, 0, std::max(0, m_batch.size() - 1));
    m_spec = m_batch.specs.value(shown, pattern);
    m_layout = m_batch.layouts.value(shown);

    m_warning->setText((m_batch.errors + m_batch.warnings).join(tr("  ·  ")));
    setTone(m_warnBar, m_batch.errors.isEmpty() ? Tone::Caution : Tone::Bad);
    m_warnBar->setVisible(!m_warning->text().isEmpty());
    // Blank tube after the label is for a piece of its own.
    m_tubeTail->setEnabled(m_batch.size() <= 1 && pattern.copies == 1 && pattern.autocut);
    syncRunMode();
    if (m_batch.specs.isEmpty()) {
        // Nothing to print (an error, no row ticked): show the text as it stands.
        Batch plain;
        plain.specs << pattern;
        plain.layouts << computeLayout(pattern);
        m_preview->setJob(plain, 0);
    } else {
        m_preview->setJob(m_batch, shown);
    }
    updateCaption();
    if (!m_job->running())
        m_printButton->setText(printButtonText());
    storeSettings();
}

// "Print", how many, and what it costs: the tape is the thing being spent.
QString MainWindow::printButtonText() const
{
    const QString what = m_batch.size() > 1 ? tr("Print %1 labels").arg(m_batch.size())
                                            : tr("Print");
    const TapeUse use = tapeUse(m_batch);
    if (use.labels == 0 || !m_batch.errors.isEmpty())
        return what;
    return tr("%1 · %2 mm").arg(what).arg(use.totalMm(), 0, 'f', 0);
}

void MainWindow::updateCaption()
{
    QString text = tr("%1 × %2 mm · font %3 pt · printable %4 mm")
                       .arg(m_layout.lengthPt / PtPerMm, 0, 'f', 0)
                       .arg(m_spec.tapeMm, 0, 'g', 3)
                       .arg(m_layout.sizePt, 0, 'f', 1)
                       .arg(m_spec.printablePt() / PtPerMm, 0, 'f', 1);
    const TapeUse use = tapeUse(m_batch);
    if (use.labels > 0 && m_batch.errors.isEmpty()) {
        const QString labels = use.labels > 1
                                   ? tr("%1 labels × %2 mm").arg(use.labels).arg(use.labelMm, 0, 'f', 0)
                                   : tr("%1 mm label").arg(use.labelMm, 0, 'f', 0);
        QString line;
        if (use.tube) {
            QStringList parts = {tr("%1 mm blank leader").arg(use.leaderMm, 0, 'f', 0), labels};
            if (use.tailMm > 0)
                parts << tr("%1 mm blank").arg(use.tailMm, 0, 'f', 0);
            line = tr("Tube used: %1 = %2 mm").arg(parts.join(tr(" + ")))
                       .arg(use.totalMm(), 0, 'f', 0);
            line += use.leaderJoined ? tr(" — one piece, the leader stays on it")
                                     : tr(" — the leader is cut off first, then each label");
        } else {
            // The leader on tape was measured between 13 and 24 mm; no figure
            // is better than one that is sometimes wrong by a centimetre.
            line = use.labels > 1
                       ? tr("Tape used: %1 = %2 mm, plus the printer's blank leader")
                             .arg(labels).arg(use.totalMm(), 0, 'f', 0)
                       : tr("Tape used: %1 mm, plus the printer's blank leader")
                             .arg(use.totalMm(), 0, 'f', 0);
        }
        text += QLatin1Char('\n') + line;
    }
    m_caption->setText(text);
}

void MainWindow::updatePreviewColours()
{
    if (!m_preview || !m_tapeColour)
        return;
    const int tape = m_tapeColour->currentData().toInt();
    const int ink = m_inkColour->currentData().toInt();
    m_preview->setColours(tapeColourFor(tape ? tape : m_status.tapeColour),
                          inkColourFor(ink ? ink : m_status.textColour));
}

void MainWindow::setTone(QWidget *widget, Tone tone)
{
    if (!widget)
        return;
    widget->setProperty("tone", int(tone));
    const bool dark = palette().color(QPalette::Window).lightness() < 128;
    QColor color = palette().color(QPalette::WindowText);
    switch (tone) {
    case Tone::Good:    color = dark ? QColor(0x6f, 0xd9, 0x8f) : QColor(0x1a, 0x73, 0x3e); break;
    case Tone::Caution: color = dark ? QColor(0xf2, 0xb8, 0x5c) : QColor(0x8f, 0x5a, 0x06); break;
    case Tone::Bad:     color = dark ? QColor(0xf2, 0x8b, 0x82) : QColor(0xb3, 0x26, 0x1e); break;
    case Tone::Plain:   break;
    }
    QPalette p = palette();
    if (qobject_cast<QLabel *>(widget)) {
        p.setColor(QPalette::WindowText, color);
    } else {
        // A message bar: the tone as a wash over the window's own color, the
        // text left as it is so it stays as readable as everything else.
        const QColor window = p.color(QPalette::Window);
        const double t = dark ? 0.26 : 0.20;
        p.setColor(QPalette::Window,
                   QColor(int(window.red() + (color.red() - window.red()) * t),
                          int(window.green() + (color.green() - window.green()) * t),
                          int(window.blue() + (color.blue() - window.blue()) * t)));
    }
    widget->setPalette(p);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    QSettings s;
    s.setValue(QString::fromLatin1(GeometryKey), saveGeometry());
    s.setValue(QString::fromLatin1(SplitterKey), m_splitter->saveState());
    QMainWindow::closeEvent(event);
}

void MainWindow::importData()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Import data"), QDir::homePath(),
        tr("Tables (*.csv *.tsv *.txt *.json *.jsonl);;All files (*)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Import data"), tr("Cannot read %1.").arg(path));
        return;
    }
    const DataSet data = parseData(file.readAll());
    if (!data.error.isEmpty()) {
        QMessageBox::warning(this, tr("Import data"),
                             QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), data.error));
        return;
    }
    useTable(data, QFileInfo(path).fileName());
}

void MainWindow::pasteData()
{
    const QString text = QGuiApplication::clipboard()->text();
    if (text.trimmed().isEmpty()) {
        QMessageBox::information(this, tr("Paste"),
                                 tr("The clipboard holds no text. Copy the cells in the "
                                    "spreadsheet, header row included, then paste here."));
        return;
    }
    if (pastedKind(text) == Pasted::List) {
        useList(text);
        return;
    }
    const DataSet data = parseData(text.toUtf8());
    if (!data.error.isEmpty()) {
        QMessageBox::warning(this, tr("Paste"), tr("Clipboard: %1").arg(data.error));
        return;
    }
    useTable(data, tr("Clipboard"));
}

// A table with columns of its own replaces whatever was loaded, a list included.
void MainWindow::useTable(const DataSet &data, const QString &source)
{
    leaveList();
    useData(data, source);
}

// Offers what this queue can do and nothing else; what was chosen stays chosen
// where the new queue still has it.
void MainWindow::applyQueueOptions(const QueueOptions &queue)
{
    m_queue = queue;
    const bool wasBuilding = m_building;
    m_building = true;

    const int cutEvery = m_cutEvery->currentData().toInt();
    while (m_cutEvery->count() > 2)
        m_cutEvery->removeItem(m_cutEvery->count() - 1);
    for (int n = 2; n <= queue.maxCutEvery(); ++n)
        m_cutEvery->addItem(tr("after every %1 labels").arg(n), n);
    m_cutEvery->setCurrentIndex(std::max(0, m_cutEvery->findData(cutEvery)));

    const QString resolution = m_resolution->currentData().toString();
    const QString standard = queue.defaults.value(QStringLiteral("Resolution"));
    m_resolution->clear();
    for (const QString &value : queue.resolutions()) {
        // "360x720dpi" -> "360 × 720 dpi", with what it is for.
        QString text = value;
        text.replace(QLatin1Char('x'), QStringLiteral(" × ")).replace(QStringLiteral("dpi"),
                                                                    QStringLiteral(" dpi"));
        if (value == standard)
            text += tr(" (standard)");
        else if (value == queue.resolution(QStringLiteral("high")))
            text += tr(" (fine)");
        else if (value == queue.resolution(QStringLiteral("draft")))
            text += tr(" (draft)");
        // The standard choice is stored as "no wish", so it follows the queue.
        m_resolution->addItem(text, value == standard ? QString() : value);
    }
    m_resolution->setCurrentIndex(std::max(0, m_resolution->findData(resolution)));

    const bool halfCut = queue.has(QStringLiteral("HalfCut"));
    // Chain printing cost the following job its print on a PT-P950NW.
    const bool chain = queue.has(QStringLiteral("AutoEject")) && experimentalOptions();
    const bool resolutions = m_resolution->count() > 1;
    // Cutting by a count is offered only where the queue can (experimental).
    const bool counted = m_cutEvery->count() > 2;
    m_chain->setVisible(chain);
    m_cutEvery->setVisible(counted);
    m_cutEveryLabel->setVisible(counted);
    m_resolution->setVisible(resolutions);
    m_resolutionLabel->setVisible(resolutions);
    m_printerGroup->setVisible(chain || resolutions || counted);
    Q_UNUSED(halfCut);
    rebuildComesOut();

    m_building = wasBuilding;
    refresh();
}

void MainWindow::useData(const DataSet &data, const QString &source)
{
    m_data = data;
    m_dataSource = source;
    m_rowOn = QList<bool>(m_data.rows.size(), true);
    fillTable();
    m_tabs->setCurrentWidget(m_tabRun);    // where the rows are
    m_dataClear->setVisible(true);
    m_rowsPanel->setVisible(true);
    m_previewIndex->setValue(1);
    refresh();
}

namespace {

// A table cell is one line. In a list "|" already stands for a line break; in a
// table from a file it may be data, so there a break is only shown, as "⏎".
QString cellText(const QString &value, bool list)
{
    return QString(value).replace(QLatin1Char('\n'),
                                  list ? QStringLiteral(" | ") : QStringLiteral(" ⏎ "));
}

} // namespace

void MainWindow::fillTable()
{
    const QSignalBlocker blocker(m_table);
    const bool list = !m_listText.isEmpty();
    m_table->clear();
    m_table->setColumnCount(int(m_data.fields.size()) + 1);
    m_table->setRowCount(int(m_data.rows.size()));
    m_table->setHorizontalHeaderLabels(QStringList{tr("Print")} + m_data.fields);
    for (int r = 0; r < m_data.rows.size(); ++r) {
        auto *tick = new QTableWidgetItem;
        tick->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        tick->setCheckState(m_rowOn.value(r, true) ? Qt::Checked : Qt::Unchecked);
        m_table->setItem(r, 0, tick);
        for (int c = 0; c < m_data.fields.size(); ++c) {
            const QString value = m_data.rows.at(r).value(m_data.fields.at(c));
            auto *cell = new QTableWidgetItem(cellText(value, list));
            // A line break from a file cannot be typed back in a one-line cell.
            if (!list && value.contains(QLatin1Char('\n')))
                cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
            m_table->setItem(r, c + 1, cell);
        }
    }
    m_table->resizeColumnsToContents();
}

void MainWindow::rowEdited(QTableWidgetItem *item)
{
    const int r = item->row();
    if (r < 0 || r >= m_data.rows.size())
        return;
    if (item->column() == 0) {
        m_rowOn[r] = item->checkState() == Qt::Checked;
    } else {
        const bool list = !m_listText.isEmpty();
        QString value = item->text();
        if (list) {
            QStringList parts = value.split(QLatin1Char('|'));
            for (QString &part : parts)
                part = part.trimmed();
            value = parts.join(QLatin1Char('\n'));
        }
        m_data.rows[r][m_data.fields.at(item->column() - 1)] = value;
        if (list) {
            // Keep the typed list in step, so "List …" shows what the table says.
            QStringList lines;
            for (const Row &row : std::as_const(m_data.rows))
                lines << cellText(row.value(ListField), true);
            m_listText = lines.join(QLatin1Char('\n'));
        }
        m_table->resizeColumnToContents(item->column());
    }
    refresh();
    showRow(r);
}

// Puts the label of this row into the preview — if it is one that gets printed.
void MainWindow::showRow(int row)
{
    if (row < 0 || row >= m_data.rows.size() || !m_rowOn.value(row, true))
        return;
    int before = 0;
    int ticked = 0;
    for (int i = 0; i < m_data.rows.size(); ++i) {
        if (!m_rowOn.value(i, true))
            continue;
        ++ticked;
        if (i < row)
            ++before;
    }
    // Copies repeat each label, so a row owns that many places in the run.
    const int perRow = ticked > 0 ? std::max(1, m_batch.size() / ticked) : 1;
    m_previewIndex->setValue(before * perRow + 1);
}

void MainWindow::tickAllRows(bool on)
{
    m_rowOn = QList<bool>(m_data.rows.size(), on);
    {
        const QSignalBlocker blocker(m_table);
        for (int r = 0; r < m_table->rowCount(); ++r)
            if (QTableWidgetItem *tick = m_table->item(r, 0))
                tick->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    refresh();
}

// The quick way to a handful of different labels: no file, just the lines.
void MainWindow::editList()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("List of labels"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *hint = new QLabel(tr("One label per line. \"|\" starts a new line within a label; "
                               "lines starting with \"#\" are left out."));
    hint->setWordWrap(true);
    auto *edit = new QPlainTextEdit;
    edit->setPlainText(m_listText);
    edit->setPlaceholderText(tr("Kitchen\nGarage | north wall\nAttic"));
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    edit->setMinimumSize(360, 220);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(hint);
    layout->addWidget(edit, 1);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    useList(edit->toPlainText());
}

void MainWindow::useList(const QString &text)
{
    const DataSet list = parseList(text);
    if (!list.error.isEmpty()) {
        // Emptied on purpose: that is how a list is taken away again.
        if (!m_listText.isEmpty())
            clearData();
        return;
    }
    // The entries reach the label through their field. Text that does not use
    // it would print the same label over and over, so put the field there —
    // and remember what it replaced, for when the list goes away.
    const QString field = QStringLiteral("{%1}").arg(ListField);
    if (!m_text->toPlainText().contains(field, Qt::CaseInsensitive)) {
        if (m_listText.isEmpty())
            m_textBeforeList = m_text->toPlainText();
        const QSignalBlocker blocker(m_text);
        m_text->setPlainText(field);
    }
    m_listText = text;
    useData(list, tr("List"));
}

// A label that still reads "{label}" means nothing without the list.
void MainWindow::leaveList()
{
    if (!m_listText.isEmpty()
        && m_text->toPlainText().trimmed().compare(QStringLiteral("{%1}").arg(ListField),
                                                   Qt::CaseInsensitive) == 0) {
        const QSignalBlocker blocker(m_text);
        m_text->setPlainText(m_textBeforeList);
    }
    m_listText.clear();
    m_textBeforeList.clear();
}

void MainWindow::clearData()
{
    leaveList();
    m_data = DataSet();
    m_rowOn.clear();
    m_dataSource.clear();
    m_dataInfo->setText(tr("None"));
    m_dataClear->setVisible(false);
    m_rowsPanel->setVisible(false);
    {
        const QSignalBlocker blocker(m_table);
        m_table->setRowCount(0);
    }
    m_previewIndex->setValue(1);
    refresh();
}

void MainWindow::tapeChanged()
{
    if (!m_settingTape) {
        // Picking the loaded width again also switches automatic tracking back on.
        m_manualTape = !qFuzzyCompare(m_tape->currentData().toDouble(), m_detected);
    }
    rebuildComesOut();
    refresh();
    updateStatusLabel();
}

void MainWindow::adoptDetectedTape()
{
    if (tapeIndex(m_detected) < 0)
        return;
    m_manualTape = false;
    m_settingTape = true;
    m_tape->setCurrentIndex(tapeIndex(m_detected));
    m_settingTape = false;
    refresh();
    updateStatusLabel();
}

void MainWindow::detectTape(bool quiet)
{
    if (m_demoMode || (m_worker && m_worker->isRunning()))
        return;
    if (!quiet) {
        m_tapeStatus->setText(tr("Asking the printer …"));
        setTone(m_tapeStatus, Tone::Plain);
    }
    m_worker = new StatusWorker(m_config.device, this);
    connect(m_worker, &StatusWorker::ready, this, &MainWindow::statusArrived);
    // QThread::finished, not the worker's own signal: the result is delivered
    // from inside run(), so deleting on it races the thread's own shutdown.
    connect(m_worker, &QThread::finished, m_worker, &QObject::deleteLater);
    m_worker->start();
}

void MainWindow::statusArrived(const Status &status)
{
    m_status = status;
    if (status.error.isEmpty() && status.widthMm() > 0) {
        m_detected = status.widthMm();
        m_detectedAt.restart();
        if (!m_manualTape && tapeIndex(m_detected) >= 0
            && !qFuzzyCompare(m_tape->currentData().toDouble(), m_detected)) {
            m_settingTape = true;
            m_tape->setCurrentIndex(tapeIndex(m_detected));   // follow along quietly
            m_settingTape = false;
            refresh();
        }
    } else {
        m_detected = 0;
    }
    updateStatusLabel();

    if (m_printPending) {                  // a print is waiting for this check
        m_printPending = false;
        confirmAndPrint();
    }
}

void MainWindow::updateStatusLabel()
{
    const double selected = m_tape->currentData().toDouble();
    const bool mismatch = m_detected > 0 && !qFuzzyCompare(selected, m_detected);
    const auto named = [this](double mm) {
        return tapeIndex(mm) >= 0 ? m_tape->itemText(tapeIndex(mm))
                                  : tr("%1 mm").arg(mm, 0, 'g', 3);
    };

    // Another tape in the printer than the label is laid out for.
    m_adopt->setVisible(mismatch && tapeIndex(m_detected) >= 0);
    if (mismatch) {
        m_adopt->setText(tr("Use loaded tape (%1)").arg(named(m_detected)));
        m_mismatch->setText(tr("⚠  The printer holds %1; this label is laid out for %2.")
                                .arg(named(m_detected), named(selected)));
        setTone(m_tapeBar, Tone::Caution);
    }
    m_tapeBar->setVisible(mismatch);
    m_preview->setLoadedWidth(mismatch ? m_detected : 0);
    updatePreviewColours();

    // The printer itself, at the right of the tool bar.
    const QString model = m_config.model.isEmpty() ? tr("Printer") : m_config.model;
    if (m_detected > 0) {
        const Tape *loaded = tapeFor(m_detected);
        const QString holds = loaded && loaded->tube
                                  ? named(m_detected)
                                  : tr("%1 mm %2").arg(m_detected, 0, 'g', 3).arg(m_status.mediaType);
        m_tapeStatus->setText(tr("● %1 ready · %2").arg(model, holds.trimmed()));
        setTone(m_tapeStatus, Tone::Good);
    } else if (!m_status.error.isEmpty() || !m_status.errors.isEmpty()) {
        const QString message = m_status.errors.isEmpty()
                                    ? m_status.error
                                    : m_status.errors.join(tr(", "));
        // A reported error sticks until the printer loses power — saying so
        // saves people from hunting for a reset that does not exist.
        m_tapeStatus->setText(m_status.reportsError()
            ? tr("✗ %1 — switch the printer off and on again").arg(message)
            : tr("✗ %1").arg(message));
        setTone(m_tapeStatus, Tone::Bad);
    } else {
        // Nothing heard yet, and nothing wrong either.
        m_tapeStatus->setText(tr("○ %1 · tape not known yet").arg(model));
        setTone(m_tapeStatus, Tone::Plain);
    }
}

void MainWindow::setBusy(bool busy, const QString &message)
{
    m_printButton->setEnabled(!busy);
    m_pdfButton->setEnabled(!busy);
    m_progress->setVisible(busy);
    m_cancelAction->setVisible(busy);
    m_printButton->setText(busy ? tr("Printing …") : printButtonText());
    if (busy && !message.isEmpty())
        statusBar()->showMessage(message);
    else if (!busy)
        statusBar()->clearMessage();
}

void MainWindow::doPrint()
{
    if (m_job->running())
        return;
    if (!m_batch.errors.isEmpty()) {
        QMessageBox::warning(this, tr("Run of labels"),
                             m_batch.errors.join(QLatin1Char('\n')));
        return;
    }
    const bool overflow = std::any_of(m_batch.layouts.begin(), m_batch.layouts.end(),
                                      [](const Layout &l) { return l.overflow; });
    if (overflow
        && QMessageBox::question(this, tr("Text too long"),
                                 tr("The text does not fit the chosen length "
                                    "and will be cut off.\nPrint anyway?"))
               != QMessageBox::Yes)
        return;

    // Make sure the tape reading is fresh before committing material.
    if (!m_detectedAt.isValid() || m_detectedAt.elapsed() > FreshnessMs) {
        m_printPending = true;
        setBusy(true, tr("Checking the loaded tape …"));
        detectTape(true);
        return;
    }
    confirmAndPrint();
}

void MainWindow::confirmAndPrint()
{
    setBusy(false);
    const double selected = m_spec.tapeMm;

    if (m_detected > 0 && !qFuzzyCompare(selected, m_detected)) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(tr("Wrong tape width"));
        box.setText(tr("The printer holds %1 mm tape, the label is laid out "
                       "for %2 mm.")
                        .arg(m_detected, 0, 'g', 3).arg(selected, 0, 'g', 3));
        box.setInformativeText(tr("Printers usually refuse labels whose tape "
                                  "width does not match."));
        QPushButton *adopt = box.addButton(
            tr("Switch to %1 mm").arg(m_detected, 0, 'g', 3),
            QMessageBox::AcceptRole);
        QPushButton *anyway = box.addButton(tr("Print anyway"),
                                            QMessageBox::DestructiveRole);
        box.addButton(tr("Cancel"), QMessageBox::RejectRole);
        box.setDefaultButton(adopt);
        box.exec();
        if (box.clickedButton() == adopt)
            adoptDetectedTape();
        else if (box.clickedButton() != anyway)
            return;
    } else if (m_detected <= 0 && (!m_status.error.isEmpty() || !m_status.errors.isEmpty())) {
        const QString message = m_status.errors.isEmpty()
                                    ? m_status.error
                                    : m_status.errors.join(tr(", "));
        if (QMessageBox::question(this, tr("Printer not ready"),
                                  tr("%1\n\nSubmit the job anyway? It will be "
                                     "printed as soon as the printer is "
                                     "reachable again.").arg(message),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
            != QMessageBox::Yes)
            return;
    }

    // A run commits a lot of tape at once — say how much before it leaves.
    // The button already says how many and how much; ask only where a slip
    // would cost a lot of it.
    const int labels = m_batch.size();
    if ((labels > LongRunLabels || tapeUse(m_batch).totalMm() > LongRunMm)
        && QMessageBox::question(
               this, tr("Run of labels"),
               tr("Print %1 labels of %2 mm each — about %3 mm of tape?")
                   .arg(labels)
                   .arg(m_batch.lengthPt() / PtPerMm, 0, 'f', 0)
                   .arg(tapeUse(m_batch).totalMm(), 0, 'f', 0))
               != QMessageBox::Yes)
        return;

    setBusy(true, tr("Submitting job …"));
    m_job->start(m_batch.specs, m_batch.layouts, m_config.printer, m_config.device);
}

// The fields the text can use right now: the built-ins, then the columns of the
// loaded data, in its order.
QStringList MainWindow::fieldChoices() const
{
    QStringList choices = {QStringLiteral("{n}"), QStringLiteral("{n:03}"),
                           QStringLiteral("{date}"), QStringLiteral("{time}")};
    for (const QString &field : m_data.fields) {
        // Braces in a column name would end the field early; such a column
        // cannot be named in the text at all, so it is not offered.
        if (!field.contains(QLatin1Char('{')) && !field.contains(QLatin1Char('}')))
            choices << QStringLiteral("{%1}").arg(field);
    }
    return choices;
}

void MainWindow::insertField()
{
    const QStringList choices = fieldChoices();
    const QStringList notes = {tr("counter: 1, 2, 3 …"), tr("counter with leading zeros: 001"),
                               tr("today's date"), tr("the time now")};
    QMenu menu(this);
    for (int i = 0; i < choices.size(); ++i) {
        if (i == notes.size())
            menu.addSeparator();
        const QString field = choices.at(i);
        const QString note = i < notes.size() ? notes.at(i)
                                              : tr("column of %1").arg(m_dataSource);
        QAction *action = menu.addAction(QStringLiteral("%1    %2").arg(field, note));
        connect(action, &QAction::triggered, this, [this, field] {
            m_text->insertPlainText(field);
            m_text->setFocus();
        });
    }
    if (choices.size() == notes.size()) {
        menu.addSeparator();
        QAction *hint = menu.addAction(tr("Columns appear here once a list or table is loaded"));
        hint->setEnabled(false);
    }
    menu.exec(m_fieldButton->mapToGlobal(QPoint(0, m_fieldButton->height())));
}

void MainWindow::insertSymbol()
{
    // Outline symbols first: those print as crisp vectors. The pictographs below
    // come from a colour font and take the image path, which is coarser on tape.
    static const QStringList outlines = {
        QStringLiteral("→"), QStringLiteral("←"), QStringLiteral("↑"), QStringLiteral("↓"),
        QStringLiteral("★"), QStringLiteral("☆"), QStringLiteral("●"), QStringLiteral("■"),
        QStringLiteral("✓"), QStringLiteral("✗"), QStringLiteral("⚠"), QStringLiteral("⚡"),
        QStringLiteral("☎"), QStringLiteral("✉"), QStringLiteral("♻"), QStringLiteral("☣"),
        QStringLiteral("°"), QStringLiteral("±"), QStringLiteral("µ"), QStringLiteral("Ω"),
        QStringLiteral("€"), QStringLiteral("§"), QStringLiteral("№"), QStringLiteral("⌀"),
    };
    static const QStringList pictographs = {
        QStringLiteral("🔧"), QStringLiteral("🔌"), QStringLiteral("💡"), QStringLiteral("🔋"),
        QStringLiteral("📦"), QStringLiteral("🗄"), QStringLiteral("🔑"), QStringLiteral("🧰"),
        QStringLiteral("🧪"), QStringLiteral("🌡"), QStringLiteral("❄"), QStringLiteral("🔥"),
    };

    QMenu menu(this);
    const auto addRow = [&menu, this](const QStringList &items) {
        for (const QString &symbol : items) {
            QAction *action = menu.addAction(symbol);
            connect(action, &QAction::triggered, this, [this, symbol] {
                m_text->insertPlainText(symbol);
                m_text->setFocus();
            });
        }
    };
    addRow(outlines);
    menu.addSeparator();
    QAction *note = menu.addAction(tr("— printed as an image —"));
    note->setEnabled(false);
    addRow(pictographs);

    QFont big = menu.font();
    big.setPointSizeF(big.pointSizeF() * 1.4);
    menu.setFont(big);
    menu.exec(m_symbolButton->mapToGlobal(QPoint(0, m_symbolButton->height())));
}

void MainWindow::saveTemplate()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save template"),
                                               tr("Name:"), QLineEdit::Normal,
                                               QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;

    const Spec s = collectSpec();
    QSettings settings;
    settings.beginGroup(QStringLiteral("templates"));
    settings.beginGroup(name);
    settings.setValue(QStringLiteral("tapeMm"), s.tapeMm);
    settings.setValue(QStringLiteral("family"), s.family);
    settings.setValue(QStringLiteral("bold"), s.bold);
    settings.setValue(QStringLiteral("italic"), s.italic);
    settings.setValue(QStringLiteral("autoSize"), s.autoSize);
    settings.setValue(QStringLiteral("sizePt"), s.sizePt);
    settings.setValue(QStringLiteral("align"), int(s.align));
    settings.setValue(QStringLiteral("direction"), int(s.direction));
    settings.setValue(QStringLiteral("form"), int(s.form));
    settings.setValue(QStringLiteral("cableMm"), s.cableMm);
    settings.setValue(QStringLiteral("autoLength"), s.autoLength);
    settings.setValue(QStringLiteral("lengthMm"), s.lengthMm);
    settings.setValue(QStringLiteral("marginMm"), s.marginMm);
    settings.setValue(QStringLiteral("lineSpacing"), s.lineSpacing);
    settings.setValue(QStringLiteral("frame"), s.frame);
    settings.setValue(QStringLiteral("mirror"), s.mirror);
    settings.setValue(QStringLiteral("copies"), s.copies);
    settings.setValue(QStringLiteral("autocut"), s.autocut);
    settings.setValue(QStringLiteral("cutEvery"), s.cutEvery);
    settings.setValue(QStringLiteral("halfCut"), s.halfCut);
    settings.setValue(QStringLiteral("chain"), s.chain);
    settings.setValue(QStringLiteral("tubeTail"), s.tubeTail);
    settings.setValue(QStringLiteral("resolution"), s.resolution);
    settings.setValue(QStringLiteral("codeType"), int(s.codeType));
    settings.setValue(QStringLiteral("artworkSide"), int(s.artworkSide));
    statusBar()->showMessage(tr("Template \"%1\" saved.").arg(name), 5000);
}

void MainWindow::loadTemplate()
{
    auto *action = qobject_cast<QAction *>(sender());
    if (!action)
        return;
    const QString name = action->data().toString();

    QSettings settings;
    settings.beginGroup(QStringLiteral("templates"));
    settings.beginGroup(name);

    Spec s = collectSpec();
    s.tapeMm = settings.value(QStringLiteral("tapeMm"), s.tapeMm).toDouble();
    s.family = settings.value(QStringLiteral("family"), s.family).toString();
    s.bold = settings.value(QStringLiteral("bold"), s.bold).toBool();
    s.italic = settings.value(QStringLiteral("italic"), s.italic).toBool();
    s.autoSize = settings.value(QStringLiteral("autoSize"), s.autoSize).toBool();
    s.sizePt = settings.value(QStringLiteral("sizePt"), s.sizePt).toDouble();
    s.align = Align(settings.value(QStringLiteral("align"), int(s.align)).toInt());
    s.direction = Direction(std::clamp(
        settings.value(QStringLiteral("direction"), int(s.direction)).toInt(), 0, 2));
    s.form = Form(std::clamp(settings.value(QStringLiteral("form"), int(s.form)).toInt(), 0, 2));
    s.cableMm = settings.value(QStringLiteral("cableMm"), s.cableMm).toDouble();
    s.autoLength = settings.value(QStringLiteral("autoLength"), s.autoLength).toBool();
    s.lengthMm = settings.value(QStringLiteral("lengthMm"), s.lengthMm).toDouble();
    s.marginMm = settings.value(QStringLiteral("marginMm"), s.marginMm).toDouble();
    s.lineSpacing = settings.value(QStringLiteral("lineSpacing"), s.lineSpacing).toDouble();
    s.frame = settings.value(QStringLiteral("frame"), s.frame).toBool();
    s.mirror = settings.value(QStringLiteral("mirror"), s.mirror).toBool();
    s.copies = settings.value(QStringLiteral("copies"), s.copies).toInt();
    s.autocut = settings.value(QStringLiteral("autocut"), s.autocut).toBool();
    s.cutEvery = settings.value(QStringLiteral("cutEvery"), s.cutEvery).toInt();
    s.halfCut = settings.value(QStringLiteral("halfCut"), s.halfCut).toBool();
    s.chain = settings.value(QStringLiteral("chain"), s.chain).toBool();
    s.tubeTail = settings.value(QStringLiteral("tubeTail"), s.tubeTail).toBool();
    s.resolution = settings.value(QStringLiteral("resolution"), s.resolution).toString();
    s.codeType = CodeType(settings.value(QStringLiteral("codeType"),
                                         int(s.codeType)).toInt());
    s.artworkSide = Spec::Side(settings.value(QStringLiteral("artworkSide"),
                                              int(s.artworkSide)).toInt());
    applySpec(s);
    statusBar()->showMessage(tr("Template \"%1\" loaded.").arg(name), 5000);
}

void MainWindow::manageTemplates()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("templates"));
    const QStringList names = settings.childGroups();
    if (names.isEmpty()) {
        QMessageBox::information(this, tr("Templates"), tr("No templates saved yet."));
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getItem(this, tr("Delete a template"),
                                               tr("Template:"), names, 0, false, &ok);
    if (ok && !name.isEmpty()) {
        settings.remove(name);
        statusBar()->showMessage(tr("Template \"%1\" deleted.").arg(name), 5000);
    }
}

void MainWindow::applySpec(const Spec &spec)
{
    m_building = true;                 // one refresh at the end, not per widget
    if (tapeIndex(spec.tapeMm) >= 0) {
        m_manualTape = true;
        m_settingTape = true;
        m_tape->setCurrentIndex(tapeIndex(spec.tapeMm));
        m_settingTape = false;
    }
    m_font->setCurrentFont(QFont(spec.family));
    m_bold->setChecked(spec.bold);
    m_italic->setChecked(spec.italic);
    m_autoSize->setChecked(spec.autoSize);
    m_size->setValue(spec.sizePt);
    m_align->setCurrentIndex(m_align->findData(int(spec.align)));
    m_direction->setCurrentIndex(std::max(0, m_direction->findData(int(spec.direction))));
    m_form->setCurrentIndex(std::max(0, m_form->findData(int(spec.form))));
    m_cable->setValue(spec.cableMm);
    m_autoLength->setChecked(spec.autoLength);
    m_length->setValue(spec.lengthMm);
    m_margin->setValue(spec.marginMm);
    m_lineSpacing->setValue(spec.lineSpacing);
    m_frame->setChecked(spec.frame);
    m_mirror->setChecked(spec.mirror);
    m_cut->setChecked(spec.autocut);
    m_cutEvery->setCurrentIndex(std::max(0, m_cutEvery->findData(spec.cutEvery)));
    m_halfCut->setChecked(spec.halfCut);
    m_chain->setChecked(spec.chain);
    m_tubeTail->setChecked(spec.tubeTail);
    m_resolution->setCurrentIndex(std::max(0, m_resolution->findData(spec.resolution)));
    m_copies->setValue(spec.copies);
    m_artworkKind->setCurrentIndex(std::max(0, m_artworkKind->findData(int(spec.codeType))));
    m_artworkSide->setCurrentIndex(m_artworkSide->findData(int(spec.artworkSide)));
    m_building = false;
    refresh();
    updateStatusLabel();
}

void MainWindow::artworkKindChanged()
{
    const int kind = m_artworkKind->currentData().toInt();
    const bool isPicture = kind == -1;
    const bool none = kind == int(CodeType::None);
    m_artworkBrowse->setVisible(isPicture);
    // With nothing to place there is nothing to ask about it.
    for (QWidget *w : {m_artworkRow, static_cast<QWidget *>(m_artworkRowLabel),
                       static_cast<QWidget *>(m_artworkSideLabel),
                       static_cast<QWidget *>(m_artworkSide)})
        w->setVisible(!none);
    m_artworkData->setEnabled(!none);
    m_artworkData->setPlaceholderText(isPicture ? tr("Path to the picture")
                                                : tr("Content of the code"));
    m_artworkSide->setEnabled(!none);
    if (isPicture && m_artworkData->text().isEmpty())
        chooseArtwork();
    refresh();
}

void MainWindow::chooseArtwork()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a picture"), QDir::homePath(),
        tr("Pictures (*.png *.jpg *.jpeg *.bmp *.gif *.svg)"));
    if (!path.isEmpty()) {
        m_artworkData->setText(path);
        refresh();
    }
}

void MainWindow::savePdf()
{
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save label"),
        QDir::homePath() + QStringLiteral("/label.pdf"), QStringLiteral("PDF (*.pdf)"));
    if (path.isEmpty())
        return;
    if (m_batch.size() == 0) {
        QMessageBox::warning(this, tr("Save label"), m_batch.errors.join(QLatin1Char('\n')));
        return;
    }
    writePdf(path, m_batch.specs, m_batch.layouts);
    statusBar()->showMessage(tr("saved: %1").arg(path), 6000);
}

void MainWindow::openSetup()
{
    SetupDialog dialog(this);
    dialog.exec();
    m_config = Config::load();
    applyQueueOptions(queueOptions(m_config.printer));
    detectTape(false);
}

void MainWindow::saveDiagnostics()
{
    // Collecting runs a batch of read-only system queries; it takes a moment.
    log::section(QStringLiteral("diagnostics report requested from the interface"));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    statusBar()->showMessage(tr("Collecting diagnostics …"));
    const QString report = log::collectDiagnostics();
    QApplication::restoreOverrideCursor();
    statusBar()->clearMessage();

    const QString suggested =
        QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation))
            .filePath(QStringLiteral("ptouch-studio-diagnostics-%1.txt")
                          .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));

    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save diagnostics report"), suggested,
        tr("Text files (*.txt);;All files (*)"));
    if (path.isEmpty())
        return;

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("Could not save"),
                             tr("Writing %1 failed: %2").arg(path, f.errorString()));
        return;
    }
    f.write(report.toUtf8());
    f.close();

    QMessageBox box(this);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle(tr("Diagnostics saved"));
    box.setText(tr("Saved to:\n%1").arg(path));
    box.setInformativeText(tr("Attach this file to the bug report. It describes the "
                              "printer, the driver, the print queue and the last jobs — "
                              "no personal documents."));
    box.exec();
}

void MainWindow::changeEvent(QEvent *event)
{
    // Check again when the window is activated — the tape may have been swapped
    // while it was hidden. Only as often as the background check would, so
    // switching windows does not open a connection each time.
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && m_pollSeconds > 0
        && m_poll && !m_job->running() && m_detectedAt.isValid()
        && m_detectedAt.elapsed() > std::max(5, m_pollSeconds) * 1000LL) {
        detectTape(true);
    }
    // A new desktop theme: the colours that say something are picked per theme.
    if (event->type() == QEvent::PaletteChange && !m_building) {
        for (QWidget *toned : {static_cast<QWidget *>(m_tapeStatus), static_cast<QWidget *>(m_tapeBar),
                               static_cast<QWidget *>(m_warnBar)})
            if (toned)
                setTone(toned, Tone(toned->property("tone").toInt()));
    }
    QMainWindow::changeEvent(event);
}

void MainWindow::setPollInterval(int seconds)
{
    m_pollSeconds = std::max(0, seconds);
    QSettings().setValue(QString::fromLatin1(PollSettingKey), m_pollSeconds);
    if (m_pollSeconds > 0 && !m_demoMode) {
        m_poll->setInterval(m_pollSeconds * 1000);
        m_poll->start();
    } else {
        m_poll->stop();
    }
    log::field(QStringLiteral("automatic tape check"),
               m_pollSeconds > 0 ? QStringLiteral("every %1 s").arg(m_pollSeconds)
                                 : QStringLiteral("off"));
}

void MainWindow::storeSettings() const
{
    QSettings s;
    s.setValue(QStringLiteral("font"), m_font->currentFont().family());
    s.setValue(QStringLiteral("bold"), m_bold->isChecked());
    s.setValue(QStringLiteral("italic"), m_italic->isChecked());
    s.setValue(QStringLiteral("autoSize"), m_autoSize->isChecked());
    s.setValue(QStringLiteral("size"), m_size->value());
    s.setValue(QStringLiteral("align"), m_align->currentIndex());
    s.setValue(QStringLiteral("direction"), m_direction->currentIndex());
    s.setValue(QStringLiteral("form"), m_form->currentIndex());
    s.setValue(QStringLiteral("cableMm"), m_cable->value());
    s.setValue(QStringLiteral("autoLength"), m_autoLength->isChecked());
    s.setValue(QStringLiteral("length"), m_length->value());
    s.setValue(QStringLiteral("margin"), m_margin->value());
    s.setValue(QStringLiteral("lineSpacing"), m_lineSpacing->value());
    s.setValue(QStringLiteral("frame"), m_frame->isChecked());
    s.setValue(QStringLiteral("cut"), m_cut->isChecked());
    s.setValue(QStringLiteral("cutEvery"), m_cutEvery->currentData().toInt());
    s.setValue(QStringLiteral("halfCut"), m_halfCut->isChecked());
    s.setValue(QStringLiteral("chain"), m_chain->isChecked());
    s.setValue(QStringLiteral("resolution"), m_resolution->currentData().toString());
    s.setValue(QStringLiteral("tubeTail"), m_tubeTail->isChecked());
    s.setValue(QStringLiteral("previewTapeColour"), m_tapeColour->currentData().toInt());
    s.setValue(QStringLiteral("previewInkColour"), m_inkColour->currentData().toInt());
}

void MainWindow::restoreSettings()
{
    QSettings s;
    if (s.contains(QStringLiteral("font")))
        m_font->setCurrentFont(QFont(s.value(QStringLiteral("font")).toString()));
    else
        m_font->setCurrentFont(QFont(tr("DejaVu Sans")));
    m_bold->setChecked(s.value(QStringLiteral("bold"), true).toBool());
    m_italic->setChecked(s.value(QStringLiteral("italic"), false).toBool());
    m_autoSize->setChecked(s.value(QStringLiteral("autoSize"), true).toBool());
    m_size->setValue(s.value(QStringLiteral("size"), 20.0).toDouble());
    m_align->setCurrentIndex(s.value(QStringLiteral("align"), 1).toInt());
    m_direction->setCurrentIndex(std::clamp(s.value(QStringLiteral("direction"), 0).toInt(), 0, 2));
    m_form->setCurrentIndex(std::clamp(s.value(QStringLiteral("form"), 0).toInt(), 0, 2));
    m_cable->setValue(s.value(QStringLiteral("cableMm"), 6.0).toDouble());
    m_autoLength->setChecked(s.value(QStringLiteral("autoLength"), true).toBool());
    m_length->setValue(s.value(QStringLiteral("length"), 50.0).toDouble());
    m_margin->setValue(s.value(QStringLiteral("margin"), 3.0).toDouble());
    m_lineSpacing->setValue(s.value(QStringLiteral("lineSpacing"), 1.1).toDouble());
    m_frame->setChecked(s.value(QStringLiteral("frame"), false).toBool());
    m_cut->setChecked(s.value(QStringLiteral("cut"), true).toBool());
    m_cutEvery->setCurrentIndex(
        std::max(0, m_cutEvery->findData(s.value(QStringLiteral("cutEvery"), 0).toInt())));
    m_halfCut->setChecked(s.value(QStringLiteral("halfCut"), true).toBool());
    m_chain->setChecked(s.value(QStringLiteral("chain"), false).toBool());
    m_resolution->setCurrentIndex(
        std::max(0, m_resolution->findData(s.value(QStringLiteral("resolution")).toString())));
    m_tubeTail->setChecked(s.value(QStringLiteral("tubeTail"), false).toBool());
    m_tapeColour->setCurrentIndex(
        std::max(0, m_tapeColour->findData(s.value(QStringLiteral("previewTapeColour"), 0).toInt())));
    m_inkColour->setCurrentIndex(
        std::max(0, m_inkColour->findData(s.value(QStringLiteral("previewInkColour"), 0).toInt())));
}

} // namespace ptouch
