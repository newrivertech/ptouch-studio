// The job as it will lie on the bench: leader, labels, cuts, to scale.
#pragma once

#include <QColor>
#include <QHash>
#include <QImage>
#include <QWidget>

#include "Batch.h"
#include "Engine.h"

class QScrollArea;

namespace ptouch {

// The cassette's colours as the printer reports them (Status::tapeColour,
// Status::textColour; Brother's Raster Command Reference, tables 8 and 9).
// An invalid colour for a code that says nothing usable.
QColor tapeColourFor(int code);
QColor inkColourFor(int code);

class PreviewWidget : public QWidget {
    Q_OBJECT
public:
    explicit PreviewWidget(QWidget *parent = nullptr);

    // Every label of the job and which of them is the one being worked on.
    void setJob(const Batch &batch, int current);
    // Invalid colours mean the usual black on white.
    void setColours(const QColor &tape, const QColor &ink);
    // The width the printer holds, where it differs from the label's: drawn
    // over the tape as an outline. 0 for none.
    void setLoadedWidth(double mm);

    enum class Zoom { Fit, Actual, Custom };
    Zoom zoom() const { return m_zoom; }
    double pixelsPerMm() const;          // the scale in use
    const Strip &strip() const { return m_strip; }
    QColor tapeColour() const { return m_tape; }
    QColor inkColour() const { return m_ink; }

    // In the coordinates of the drawing (see canvas()): where label `index`
    // lies, and which label is under a point (-1 for none).
    QRectF labelRect(int part) const;
    int labelAt(const QPointF &pos) const;
    QWidget *canvas() const { return m_canvas; }

public slots:
    void zoomFit();
    void zoomActual();
    void zoomIn();
    void zoomOut();

signals:
    void labelClicked(int index);        // index into the batch

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void relayout();                     // canvas size from scale and strip
    void paintCanvas(QPainter &p, const QRect &clip);
    const QImage &labelImage(int index, double pxPerMm);
    double fitScale() const;
    QSizeF viewport() const;
    double originX() const;              // where the strip starts
    double tapeTop() const;

    Batch m_batch;
    Strip m_strip;
    int m_current = 0;
    QColor m_tape;
    QColor m_ink;
    double m_loadedMm = 0;
    Zoom m_zoom = Zoom::Fit;
    double m_custom = 4.0;               // px per mm in Zoom::Custom
    QScrollArea *m_scroll = nullptr;
    QWidget *m_canvas = nullptr;
    QHash<int, QImage> m_images;         // per label, at m_imageScale
    double m_imageScale = 0;
};

} // namespace ptouch
