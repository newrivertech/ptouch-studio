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
#include <QToolButton>
#include <QVBoxLayout>

namespace ptouch {
namespace {
constexpr int DefaultPollSeconds = 20;
constexpr int FreshnessMs = 10000;    // how long a tape reading counts as current
constexpr const char *PollSettingKey = "statusPollSeconds";
constexpr const char *GeometryKey = "window/geometry";
constexpr const char *SplitterKey = "window/splitter";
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

    QWidget *controls = buildControls();

    auto *rightPane = new QWidget;
    auto *right = new QVBoxLayout(rightPane);
    m_preview = new PreviewWidget;
    right->addWidget(m_preview, 1);
    // A click on a label of the run makes it the one on show.
    connect(m_preview, &PreviewWidget::labelClicked, this,
            [this](int index) { m_previewIndex->setValue(index + 1); });

    // What the picture cannot say: the label's size, and what the job takes
    // off the cassette. A label, not painted text, so it can be selected.
    m_caption = new QLabel;
    m_caption->setAlignment(Qt::AlignCenter);
    m_caption->setWordWrap(true);
    m_caption->setTextInteractionFlags(Qt::TextSelectableByMouse);
    right->addWidget(m_caption);

    // How close to look, and - for a run - which label is the one on show.
    auto *previewBar = new QHBoxLayout;
    struct ZoomButton {
        QString text, tip;
        void (PreviewWidget::*slot)();
    };
    const ZoomButton zoomButtons[] = {
        {tr("Fit"), tr("The whole strip, as large as the window allows"), &PreviewWidget::zoomFit},
        {tr("1:1"), tr("As large as the tape is (as near as the screen's own figures allow)"),
         &PreviewWidget::zoomActual},
        {tr("−"), tr("Smaller (Ctrl + mouse wheel)"), &PreviewWidget::zoomOut},
        {tr("+"), tr("Larger (Ctrl + mouse wheel)"), &PreviewWidget::zoomIn},
    };
    for (const ZoomButton &z : zoomButtons) {
        auto *b = new QToolButton;
        b->setText(z.text);
        b->setToolTip(z.tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, m_preview, z.slot);
        previewBar->addWidget(b);
    }
    previewBar->addStretch(1);
    m_previewNav = new QWidget;
    auto *nav = new QHBoxLayout(m_previewNav);
    nav->setContentsMargins(0, 0, 0, 0);
    m_previewIndex = new QSpinBox;
    m_previewIndex->setRange(1, 1);
    m_previewIndex->setEnabled(false);
    connect(m_previewIndex, &QSpinBox::valueChanged, this, &MainWindow::refresh);
    nav->addWidget(new QLabel(tr("Preview label")));
    nav->addWidget(m_previewIndex);
    m_previewNav->setVisible(false);
    previewBar->addWidget(m_previewNav);
    right->addLayout(previewBar);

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
    m_table->setMinimumHeight(120);
    m_table->setMaximumHeight(230);
    m_table->setToolTip(tr("Ticked rows are printed. Click a row to see its label, "
                           "double-click a cell to change it."));
    connect(m_table, &QTableWidget::itemChanged, this, &MainWindow::rowEdited);
    connect(m_table, &QTableWidget::currentCellChanged, this,
            [this](int row, int, int before, int) { if (row != before) showRow(row); });
    rows->addWidget(m_table);
    m_rowsPanel->setVisible(false);
    right->addWidget(m_rowsPanel);

    m_warning = new QLabel;
    m_warning->setWordWrap(true);
    setTone(m_warning, Tone::Bad);
    right->addWidget(m_warning);

    m_progress = new QProgressBar;
    m_progress->setRange(0, 0);            // indeterminate
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    m_progress->hide();
    right->addWidget(m_progress);

    auto *buttons = new QHBoxLayout;
    m_pdfButton = new QPushButton(tr("Save as PDF …"));
    m_printButton = new QPushButton(tr("Print"));
    m_printButton->setDefault(true);
    // The one button that spends tape: bigger than its neighbour, and with the
    // desktop's own printer icon where the theme has one.
    m_printButton->setIcon(QIcon::fromTheme(QStringLiteral("document-print")));
    m_pdfButton->setIcon(QIcon::fromTheme(QStringLiteral("document-save-as")));
    m_printButton->setMinimumHeight(m_printButton->sizeHint().height() + 8);
    m_printButton->setMinimumWidth(150);
    m_printButton->setToolTip(tr("Print (Ctrl+P or Ctrl+Return)"));
    connect(m_pdfButton, &QPushButton::clicked, this, &MainWindow::savePdf);
    connect(m_printButton, &QPushButton::clicked, this, &MainWindow::doPrint);
    buttons->addStretch(1);
    m_cancelButton = new QPushButton(tr("Cancel job"));
    m_cancelButton->setToolTip(tr("Takes the job out of the queue — possible until its "
                                  "data has gone to the printer."));
    m_cancelButton->hide();
    connect(m_cancelButton, &QPushButton::clicked, this, [this] { m_job->cancel(); });
    buttons->addWidget(m_cancelButton);
    buttons->addWidget(m_pdfButton);
    buttons->addWidget(m_printButton);
    right->addLayout(buttons);

    m_splitter = new QSplitter(Qt::Horizontal);
    m_splitter->addWidget(controls);
    m_splitter->addWidget(rightPane);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setCollapsible(0, false);
    m_splitter->setCollapsible(1, false);
    m_splitter->setSizes({controls->minimumWidth() + 20, 1040 - controls->minimumWidth() - 20});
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

    QTimer::singleShot(0, this, [this] {
        const SetupState state = checkSetup();
        if (!state.ready()) {
            statusBar()->showMessage(tr("Setup incomplete — see Printer → Setup"),
                                     12000);
            QTimer::singleShot(400, this, &MainWindow::openSetup);
        } else {
            detectTape(false);
        }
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

QGroupBox *MainWindow::buildTapeGroup()
{
    auto *tapeGroup = new QGroupBox(tr("Tape"));
    auto *tapeForm = new QFormLayout(tapeGroup);
    m_tape = new QComboBox;
    for (const Tape &t : tapes())
        m_tape->addItem((t.tube ? tr("%1 mm heat-shrink tube") : tr("%1 mm"))
                            .arg(t.widthMm, 0, 'g', 3), t.widthMm);
    m_tape->setCurrentIndex(3);            // 12 mm
    connect(m_tape, &QComboBox::currentIndexChanged, this, &MainWindow::tapeChanged);
    tapeForm->addRow(tr("Tape"), m_tape);

    m_tapeStatus = new QLabel(tr("Looking for the printer …"));
    m_tapeStatus->setWordWrap(true);
    tapeForm->addRow(m_tapeStatus);

    // The picture's colours. The printer says what the cassette holds - but a
    // tube is "white" to it whatever its colour, and it says nothing while it
    // is off; so both can be picked by hand.
    auto *colours = new QHBoxLayout;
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
        {tr("Black text"), 0x08}, {tr("White text"), 0x01}, {tr("Red text"), 0x04},
        {tr("Blue text"), 0x05}, {tr("Gold text"), 0x0a}};
    for (const auto &c : inkChoices)
        m_inkColour->addItem(c.first, c.second);
    m_tapeColour->setToolTip(tr("Colour of the tape in the preview. It changes nothing "
                                "about the print."));
    m_inkColour->setToolTip(tr("Colour of the text in the preview. It changes nothing "
                               "about the print."));
    for (QComboBox *c : {m_tapeColour, m_inkColour}) {
        connect(c, &QComboBox::currentIndexChanged, this, [this] {
            updatePreviewColours();
            if (!m_building)
                storeSettings();
        });
        colours->addWidget(c, 1);
    }
    tapeForm->addRow(tr("Colours"), colours);

    m_adopt = new QPushButton;
    m_adopt->hide();
    connect(m_adopt, &QPushButton::clicked, this, &MainWindow::adoptDetectedTape);
    tapeForm->addRow(m_adopt);
    return tapeGroup;
}

QGroupBox *MainWindow::buildTextGroup()
{
    auto *textGroup = new QGroupBox(tr("Text"));
    auto *textLayout = new QVBoxLayout(textGroup);
    m_text = new QPlainTextEdit(tr("Example"));
    m_text->setPlaceholderText(tr("Each line becomes a line on the label"));
    m_text->setFixedHeight(88);
    connect(m_text, &QPlainTextEdit::textChanged, this, &MainWindow::refresh);
    textLayout->addWidget(m_text);

    auto *insertRow = new QHBoxLayout;
    m_symbolButton = new QPushButton(tr("Insert symbol …"));
    connect(m_symbolButton, &QPushButton::clicked, this, &MainWindow::insertSymbol);
    m_fieldButton = new QPushButton(tr("Insert field …"));
    m_fieldButton->setToolTip(tr("A field is filled in per label of a run: a counter, "
                                 "the date, or a column of the loaded data."));
    connect(m_fieldButton, &QPushButton::clicked, this, &MainWindow::insertField);
    insertRow->addWidget(m_symbolButton);
    insertRow->addWidget(m_fieldButton);
    textLayout->addLayout(insertRow);

    auto *form = new QFormLayout;
    m_font = new QFontComboBox;
    connect(m_font, &QFontComboBox::currentFontChanged, this, &MainWindow::refresh);
    form->addRow(tr("Font"), m_font);

    auto *style = new QHBoxLayout;
    m_bold = new QCheckBox(tr("Bold"));
    m_bold->setChecked(true);
    m_italic = new QCheckBox(tr("Italic"));
    for (QCheckBox *c : {m_bold, m_italic}) {
        connect(c, &QCheckBox::toggled, this, &MainWindow::refresh);
        style->addWidget(c);
    }
    style->addStretch(1);
    form->addRow(tr("Style"), style);

    auto *sizeRow = new QHBoxLayout;
    m_autoSize = new QCheckBox(tr("Automatic"));
    m_autoSize->setChecked(true);
    m_size = new QDoubleSpinBox;
    m_size->setRange(4, 200);
    m_size->setValue(20);
    m_size->setSuffix(tr(" pt"));
    connect(m_autoSize, &QCheckBox::toggled, this, &MainWindow::refresh);
    connect(m_size, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    sizeRow->addWidget(m_autoSize);
    sizeRow->addWidget(m_size);
    form->addRow(tr("Size"), sizeRow);

    m_align = new QComboBox;
    m_align->addItem(tr("Left"), int(Align::Left));
    m_align->addItem(tr("Centre"), int(Align::Center));
    m_align->addItem(tr("Right"), int(Align::Right));
    m_align->setCurrentIndex(1);
    connect(m_align, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    form->addRow(tr("Alignment"), m_align);

    m_direction = new QComboBox;
    m_direction->addItem(tr("Along the tape"), int(Direction::Along));
    m_direction->addItem(tr("Across the tape"), int(Direction::Across));
    m_direction->addItem(tr("Stacked letters"), int(Direction::Stacked));
    m_direction->setToolTip(tr("Across: the text turned a quarter turn and sized to span the "
                               "tape — a word makes a short label, for spines, cable ends and "
                               "wide tape. Stacked: the letters upright, one below the other "
                               "along the tape."));
    connect(m_direction, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    form->addRow(tr("Direction"), m_direction);

    m_lineSpacing = new QDoubleSpinBox;
    m_lineSpacing->setRange(0.6, 3.0);
    m_lineSpacing->setSingleStep(0.05);
    m_lineSpacing->setValue(1.1);
    connect(m_lineSpacing, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    form->addRow(tr("Line spacing"), m_lineSpacing);
    textLayout->addLayout(form);
    return textGroup;
}

QGroupBox *MainWindow::buildArtworkGroup()
{
    auto *artGroup = new QGroupBox(tr("Add QR, barcode or picture"));
    auto *artForm = new QFormLayout(artGroup);

    m_artworkKind = new QComboBox;
    m_artworkKind->addItem(tr("None"), int(CodeType::None));
    m_artworkKind->addItem(tr("Picture …"), -1);          // -1 marks the file case
    m_artworkKind->addItem(tr("QR code"), int(CodeType::Qr));
    m_artworkKind->addItem(tr("Barcode (Code 128)"), int(CodeType::Code128));
    if (!qrAvailable())
        m_artworkKind->removeItem(2);   // built without libqrencode
    connect(m_artworkKind, &QComboBox::currentIndexChanged,
            this, &MainWindow::artworkKindChanged);
    artForm->addRow(tr("Kind"), m_artworkKind);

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
    artForm->addRow(m_artworkRowLabel, m_artworkRow);

    m_artworkSide = new QComboBox;
    m_artworkSide->addItem(tr("Left"), int(Spec::Side::Left));
    m_artworkSide->addItem(tr("Right"), int(Spec::Side::Right));
    connect(m_artworkSide, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    m_artworkSideLabel = new QLabel(tr("Side"));
    artForm->addRow(m_artworkSideLabel, m_artworkSide);
    return artGroup;
}

QGroupBox *MainWindow::buildLabelGroup()
{
    auto *labelGroup = new QGroupBox(tr("Label"));
    auto *labelForm = new QFormLayout(labelGroup);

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
    labelForm->addRow(tr("Length"), lengthRow);

    m_margin = new QDoubleSpinBox;
    m_margin->setRange(0, 40);
    m_margin->setValue(3);
    m_margin->setSuffix(tr(" mm"));
    connect(m_margin, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    labelForm->addRow(tr("Blank at each end"), m_margin);

    // Labels for cables take their length from the cable.
    auto *shapeRow = new QHBoxLayout;
    m_form = new QComboBox;
    m_form->addItem(tr("Plain"), int(Form::Plain));
    m_form->addItem(tr("Cable wrap"), int(Form::CableWrap));
    m_form->addItem(tr("Cable flag"), int(Form::Flag));
    m_form->setToolTip(tr("Cable wrap: winds around the cable — as long as the cable is "
                          "round, the text along the cable and repeated. Cable flag: folds "
                          "around the cable and sticks to itself — the text at both ends, "
                          "blank where it goes around."));
    m_cable = new QDoubleSpinBox;
    m_cable->setRange(0.5, 100);
    m_cable->setDecimals(1);
    m_cable->setValue(6.0);
    m_cable->setPrefix(tr("Ø "));
    m_cable->setSuffix(tr(" mm"));
    m_cable->setToolTip(tr("Diameter of the cable"));
    connect(m_form, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    connect(m_cable, &QDoubleSpinBox::valueChanged, this, &MainWindow::refresh);
    shapeRow->addWidget(m_form, 1);
    shapeRow->addWidget(m_cable);
    labelForm->addRow(tr("Shape"), shapeRow);

    m_frame = new QCheckBox(tr("Frame"));
    m_mirror = new QCheckBox(tr("Mirror (tape read from behind)"));
    m_cut = new QCheckBox(tr("Cut automatically"));
    m_cut->setChecked(true);
    for (QCheckBox *c : {m_frame, m_mirror, m_cut}) {
        connect(c, &QCheckBox::toggled, this, &MainWindow::refresh);
        labelForm->addRow(c);
    }

    m_copies = new QSpinBox;
    m_copies->setRange(1, 99);
    connect(m_copies, &QSpinBox::valueChanged, this, &MainWindow::refresh);
    labelForm->addRow(tr("Copies"), m_copies);
    return labelGroup;
}

QGroupBox *MainWindow::buildRunGroup()
{
    // A run: several labels from one text, its fields filled per label.
    auto *runGroup = new QGroupBox(tr("Run of labels"));
    auto *runForm = new QFormLayout(runGroup);
    runGroup->setToolTip(tr("Fields in the text are filled per label: {n} counts, "
                            "{date} and {time} come from the clock, {column} from "
                            "imported data."));

    auto *countRow = new QHBoxLayout;
    m_runCount = new QSpinBox;
    m_runCount->setRange(1, 999);
    m_runStart = new QSpinBox;
    m_runStart->setRange(-999999, 99999999);
    m_runStart->setValue(1);
    m_runStep = new QSpinBox;
    m_runStep->setRange(-9999, 9999);
    m_runStep->setValue(1);
    countRow->addWidget(m_runCount);
    countRow->addWidget(new QLabel(tr("{n} from")));
    countRow->addWidget(m_runStart, 1);
    countRow->addWidget(new QLabel(tr("step")));
    countRow->addWidget(m_runStep);
    for (QSpinBox *b : {m_runCount, m_runStart, m_runStep})
        connect(b, &QSpinBox::valueChanged, this, &MainWindow::refresh);
    runForm->addRow(tr("Labels"), countRow);

    auto *dataRow = new QHBoxLayout;
    auto *dataImport = new QPushButton(tr("Open CSV/JSON …"));
    m_dataInfo = new QLabel(tr("None"));
    m_dataInfo->setWordWrap(true);
    m_dataClear = new QPushButton(tr("Remove"));
    m_dataClear->setVisible(false);
    auto *dataList = new QPushButton(tr("Type a list …"));
    dataList->setToolTip(tr("Type or paste the labels, one per line."));
    dataImport->setToolTip(tr("A CSV or JSON table; its columns become fields."));
    auto *dataPaste = new QPushButton(tr("Paste from spreadsheet"));
    dataPaste->setToolTip(tr("Cells copied from a spreadsheet, first row naming the "
                             "columns — or plain lines, taken as a list."));
    connect(dataImport, &QPushButton::clicked, this, &MainWindow::importData);
    connect(dataList, &QPushButton::clicked, this, &MainWindow::editList);
    connect(dataPaste, &QPushButton::clicked, this, &MainWindow::pasteData);
    connect(m_dataClear, &QPushButton::clicked, this, &MainWindow::clearData);
    // Said in full the three no longer fit one row of the column.
    dataRow->addWidget(dataList, 1);
    dataRow->addWidget(dataImport, 1);
    auto *dataRow2 = new QHBoxLayout;
    dataRow2->addWidget(dataPaste, 1);
    dataRow2->addWidget(m_dataClear);
    auto *dataRows = new QVBoxLayout;
    dataRows->addLayout(dataRow);
    dataRows->addLayout(dataRow2);
    runForm->addRow(tr("Data"), dataRows);
    runForm->addRow(m_dataInfo);

    m_cutEvery = new QComboBox;
    m_cutEvery->addItem(tr("Once, at the end"), 0);
    m_cutEvery->addItem(tr("After every label"), 1);
    m_cutEvery->setToolTip(tr("One strip cut once at its end wastes the least tape: every "
                              "cut costs the stretch between print head and cutter."));
    connect(m_cutEvery, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    runForm->addRow(tr("Cut"), m_cutEvery);
    return runGroup;
}

QGroupBox *MainWindow::buildPrinterGroup()
{
    // What only some printers can do. The queue says which; the group stays
    // hidden when it offers nothing of the kind.
    m_printerGroup = new QGroupBox(tr("Printer"));
    auto *printerForm = new QFormLayout(m_printerGroup);
    m_halfCut = new QCheckBox(tr("Half cut"));
    m_halfCut->setChecked(true);
    m_halfCut->setToolTip(tr("Scores the tape, not its backing, after the blank leader and "
                             "between the labels of a strip, so each peels off (\"crack and "
                             "peel\"). Without it a strip comes out with no marks at all."));
    m_chain = new QCheckBox(tr("Chain printing"));
    m_chain->setToolTip(tr("Experimental. No feed and cut when the job ends: the last label "
                           "stays in the printer until the next job, or the feed button, "
                           "pushes it out. On a PT-P950NW that next job lost its print."));
    m_resolution = new QComboBox;
    m_resolution->setToolTip(tr("Finer along the tape helps small text and codes; "
                                "draft prints faster."));
    m_resolutionLabel = new QLabel(tr("Resolution"));
    connect(m_halfCut, &QCheckBox::toggled, this, &MainWindow::refresh);
    connect(m_chain, &QCheckBox::toggled, this, &MainWindow::refresh);
    connect(m_resolution, &QComboBox::currentIndexChanged, this, &MainWindow::refresh);
    printerForm->addRow(m_halfCut);
    printerForm->addRow(m_chain);
    printerForm->addRow(m_resolutionLabel, m_resolution);
    m_printerGroup->setVisible(false);
    return m_printerGroup;
}

QWidget *MainWindow::buildControls()
{
    auto *box = new QWidget;
    box->setMinimumWidth(350);
    auto *v = new QVBoxLayout(box);

    v->addWidget(buildTapeGroup());
    v->addWidget(buildTextGroup());
    v->addWidget(buildArtworkGroup());
    v->addWidget(buildLabelGroup());
    v->addWidget(buildRunGroup());
    v->addWidget(buildPrinterGroup());

    v->addStretch(1);

    // The column is taller than a small screen; let it scroll rather than force
    // the window to that height.
    auto *scroll = new QScrollArea;
    scroll->setWidget(box);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // No fixed width: the divider beside it decides, down to what the rows need.
    scroll->setMinimumWidth(box->minimumWidth() + scroll->verticalScrollBar()->sizeHint().width());
    return scroll;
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

void MainWindow::setTone(QLabel *label, Tone tone)
{
    if (!label)
        return;
    label->setProperty("tone", int(tone));
    const bool dark = palette().color(QPalette::Window).lightness() < 128;
    QColor colour = palette().color(QPalette::WindowText);
    switch (tone) {
    case Tone::Good:    colour = dark ? QColor(0x6f, 0xd9, 0x8f) : QColor(0x1a, 0x73, 0x3e); break;
    case Tone::Caution: colour = dark ? QColor(0xf2, 0xb8, 0x5c) : QColor(0x8f, 0x5a, 0x06); break;
    case Tone::Bad:     colour = dark ? QColor(0xf2, 0x8b, 0x82) : QColor(0xb3, 0x26, 0x1e); break;
    case Tone::Plain:   break;
    }
    QPalette p = palette();
    p.setColor(QPalette::WindowText, colour);
    label->setPalette(p);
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
    m_halfCut->setVisible(halfCut);
    m_chain->setVisible(chain);
    m_resolution->setVisible(resolutions);
    m_resolutionLabel->setVisible(resolutions);
    m_printerGroup->setVisible(halfCut || chain || resolutions);

    m_building = wasBuilding;
    refresh();
}

void MainWindow::useData(const DataSet &data, const QString &source)
{
    m_data = data;
    m_dataSource = source;
    m_rowOn = QList<bool>(m_data.rows.size(), true);
    fillTable();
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

    m_adopt->setVisible(mismatch && tapeIndex(m_detected) >= 0);
    m_preview->setLoadedWidth(mismatch ? m_detected : 0);
    updatePreviewColours();
    if (mismatch) {
        m_adopt->setText(tapeIndex(m_detected) >= 0
                             ? tr("Use loaded tape (%1)").arg(m_tape->itemText(tapeIndex(m_detected)))
                             : QString());
        m_tapeStatus->setText(tr("⚠ Loaded: %1 mm — selected: %2 mm")
                                  .arg(m_detected, 0, 'g', 3).arg(selected, 0, 'g', 3));
        setTone(m_tapeStatus, Tone::Caution);
    } else if (m_detected > 0) {
        m_tapeStatus->setText(tr("✓ %1 mm, %2, ready")
                                  .arg(m_detected, 0, 'g', 3).arg(m_status.mediaType));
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
    }
}

void MainWindow::setBusy(bool busy, const QString &message)
{
    m_printButton->setEnabled(!busy);
    m_pdfButton->setEnabled(!busy);
    m_progress->setVisible(busy);
    m_cancelButton->setVisible(busy);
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
    const int labels = m_batch.size();
    if (labels > 1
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
        for (QLabel *label : {m_tapeStatus, m_warning})
            if (label)
                setTone(label, Tone(label->property("tone").toInt()));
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
    m_tapeColour->setCurrentIndex(
        std::max(0, m_tapeColour->findData(s.value(QStringLiteral("previewTapeColour"), 0).toInt())));
    m_inkColour->setCurrentIndex(
        std::max(0, m_inkColour->findData(s.value(QStringLiteral("previewInkColour"), 0).toInt())));
}

} // namespace ptouch
