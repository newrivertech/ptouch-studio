#pragma once

#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>
#include <QVariant>

#include <functional>

#include "Batch.h"
#include "Config.h"
#include "Engine.h"
#include "Printer.h"
#include "Status.h"

class QAction;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QGroupBox;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QLineEdit;
class QSpinBox;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QFrame;
class QTableWidget;
class QTableWidgetItem;
class QTimer;

namespace ptouch {

class PreviewWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
    friend struct MainWindowTest;   // tests/GuiTests.cpp drives the window from inside
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Fills the fields with presentable values for screenshots.
    void demoContent();

protected:
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private slots:
    void refresh();
    void chooseArtwork();
    void artworkKindChanged();
    void saveTemplate();
    void loadTemplate();
    void manageTemplates();
    void tapeChanged();
    void adoptDetectedTape();
    void detectTape(bool quiet = true);
    void statusArrived(const ptouch::Status &status);
    void doPrint();
    void savePdf();
    void openSetup();
    void insertSymbol();
    void insertField();
    void saveDiagnostics();
    void importData();
    void editList();
    void pasteData();
    void clearData();
    void rowEdited(QTableWidgetItem *item);
    void showRow(int row);
    void tickAllRows(bool on);

private:
    void useData(const DataSet &data, const QString &source);
    void applyQueueOptions(const QueueOptions &queue);
    QStringList fieldChoices() const;
    void useList(const QString &text);
    void useTable(const DataSet &data, const QString &source);
    void leaveList();
    void fillTable();
    // The window, top to bottom.
    void buildToolBar();
    QWidget *buildPreviewArea();
    QWidget *buildEditor();
    QWidget *buildLabelTab();
    QWidget *buildCableTab();
    QWidget *buildRunTab();
    QWidget *buildPrinterTab();
    // "Comes out as": one choice standing for cut, cut between and half cut.
    enum ComesOut { ComesStrip, ComesScored, ComesPieces, ComesUncut };
    void rebuildComesOut();
    void syncComesOut();
    void comesOutChosen(int index);
    // Where the labels of a run come from, as the Run tab's radio buttons say.
    enum RunMode { RunSingle, RunCounter, RunList, RunTable };
    void runModeChosen(int mode);
    void syncRunMode();
    // One entry per option of a label; see buildOptions().
    struct Option {
        const char *setting;    // name at the top level of the settings, or none
        const char *templ;      // name inside a template, or none
        std::function<QVariant()> read;                      // from its widget
        std::function<void(const QVariant &)> write;         // to its widget
        std::function<QVariant(const Spec &)> get;           // from a label
        std::function<void(Spec &, const QVariant &)> set;   // into a label
    };
    QList<Option> m_options;
    void buildOptions();
    Spec collectSpec() const;
    void updateStatusLabel();
    // Colours that say something, picked to stay readable on a light and on a
    // dark desktop; set through the palette and renewed when the theme changes.
    enum class Tone { Plain, Good, Caution, Bad };
    void setTone(QWidget *labelOrBar, Tone tone);
    void updatePreviewColours();    // the cassette's, or the ones picked by hand
    void updateCaption();           // the line under the preview: size and tape use
    QString printButtonText() const;
    void confirmAndPrint();
    void setBusy(bool busy, const QString &message = QString());
    void restoreSettings();
    void storeSettings() const;
    // 0 switches the background tape check off; see PollChoices.
    void setPollInterval(int seconds);
    // Templates keep everything except the text, which is what usually changes.
    void applySpec(const Spec &spec);
    QMenu *m_templateMenu = nullptr;

    Config m_config;
    Spec m_spec;        // the label on show: one of the run, fields filled in
    Layout m_layout;
    Batch m_batch;      // every label Print will send
    DataSet m_data;     // imported table or typed list, empty when there is none
    QList<bool> m_rowOn;        // per row of m_data: ticked, i.e. part of the run
    QString m_dataSource;       // file name or "List", for the summary line
    QString m_listText;         // the list as typed, kept for editing it again
    QString m_textBeforeList;   // label text the list's "{label}" replaced

    PreviewWidget *m_preview = nullptr;
    QSplitter *m_splitter = nullptr;
    QLabel *m_caption = nullptr;      // under the preview: label size, tape use
    QWidget *m_previewNav = nullptr;  // which label of a run is on show
    QComboBox *m_comesOut = nullptr;  // how the job is cut; see ComesOut
    QFrame *m_tapeBar = nullptr;      // another tape in the printer, with the fix
    QLabel *m_mismatch = nullptr;
    QFrame *m_warnBar = nullptr;      // what is wrong with the label
    QTabWidget *m_tabs = nullptr;
    QWidget *m_tabLabel = nullptr;
    QWidget *m_tabCable = nullptr;
    QWidget *m_tabRun = nullptr;
    QWidget *m_tabPrinter = nullptr;
    QButtonGroup *m_runMode = nullptr;
    QStackedWidget *m_runStack = nullptr;
    QCheckBox *m_tubeTail = nullptr;  // tube: blank after the label, text mid-piece
    QAction *m_cancelAction = nullptr;
    QLabel *m_cutEveryLabel = nullptr;
    QPlainTextEdit *m_text = nullptr;
    QPushButton *m_symbolButton = nullptr;
    QPushButton *m_fieldButton = nullptr;
    QComboBox *m_tape = nullptr;
    QLabel *m_tapeStatus = nullptr;
    QComboBox *m_tapeColour = nullptr;   // for the preview: as reported, or picked
    QComboBox *m_inkColour = nullptr;
    QPushButton *m_adopt = nullptr;
    QFontComboBox *m_font = nullptr;
    QCheckBox *m_bold = nullptr;
    QCheckBox *m_italic = nullptr;
    QCheckBox *m_autoSize = nullptr;
    QDoubleSpinBox *m_size = nullptr;
    QComboBox *m_align = nullptr;
    QComboBox *m_direction = nullptr;
    QComboBox *m_form = nullptr;
    QDoubleSpinBox *m_cable = nullptr;
    QDoubleSpinBox *m_lineSpacing = nullptr;
    QCheckBox *m_autoLength = nullptr;
    QDoubleSpinBox *m_length = nullptr;
    QDoubleSpinBox *m_margin = nullptr;
    QCheckBox *m_frame = nullptr;
    QCheckBox *m_mirror = nullptr;
    QCheckBox *m_cut = nullptr;
    QSpinBox *m_copies = nullptr;
    QSpinBox *m_runCount = nullptr;
    QSpinBox *m_runStart = nullptr;
    QSpinBox *m_runStep = nullptr;
    QComboBox *m_cutEvery = nullptr;      // cuts within a run
    QGroupBox *m_printerGroup = nullptr;  // what only some printers can do
    QCheckBox *m_halfCut = nullptr;
    QCheckBox *m_chain = nullptr;
    QComboBox *m_resolution = nullptr;
    QLabel *m_resolutionLabel = nullptr;
    QueueOptions m_queue;                 // what the print queue offers
    QLabel *m_dataInfo = nullptr;
    QWidget *m_rowsPanel = nullptr;   // the table below the preview, shown with data
    QTableWidget *m_table = nullptr;
    QLabel *m_rowsInfo = nullptr;
    QPushButton *m_dataClear = nullptr;
    QSpinBox *m_previewIndex = nullptr;
    QComboBox *m_artworkKind = nullptr;
    QLineEdit *m_artworkData = nullptr;
    QPushButton *m_artworkBrowse = nullptr;
    QComboBox *m_artworkSide = nullptr;
    QWidget *m_artworkRow = nullptr;      // content field and its button
    QLabel *m_artworkRowLabel = nullptr;
    QLabel *m_artworkSideLabel = nullptr;
    QLabel *m_warning = nullptr;
    QPushButton *m_printButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_pdfButton = nullptr;
    QProgressBar *m_progress = nullptr;

    PrintJob *m_job = nullptr;
    // QPointer, because the worker deletes itself once it is done —
    // a raw pointer would dangle and the destructor could not check it.
    QPointer<StatusWorker> m_worker;
    QTimer *m_poll = nullptr;
    int m_pollSeconds = 20;         // background tape check, 0 = off

    Status m_status;
    double m_detected = 0;          // tape width most recently reported
    QElapsedTimer m_detectedAt;
    bool m_manualTape = false;      // user picked a width themselves
    bool m_settingTape = false;     // suppresses m_manualTape while following along
    bool m_printPending = false;    // check running, print afterwards
    bool m_building = true;
    bool m_demoMode = false;   // screenshots: no printer traffic
};

} // namespace ptouch
