#include "EditorStatusBar.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>

namespace {

// Geometry and colours measured from Notepad++ on Windows at 100 % scaling.
// Panel widths are logical pixels; the document type panel takes what is left.
constexpr int kDocumentSizeWidth = 220;
constexpr int kPositionWidth = 260;
constexpr int kEolFormatWidth = 110;
constexpr int kEncodingWidth = 120;
constexpr int kTypingModeWidth = 45;
constexpr int kTailWidth = 20; // empty strip right of the last panel

constexpr int kPanelHeight = 22;
constexpr int kTopLineHeight = 1;
constexpr int kFirstPanelTextPadding = 1;
constexpr int kTextPadding = 6;
constexpr qreal kFontPointSize = 9.0;

const QColor kBackground(0xF0, 0xF0, 0xF0);
const QColor kLine(0xD7, 0xD7, 0xD7);

// A label that asks for a fixed width but gives it up when the window is too
// narrow, so the status bar never forces the window wider than the browser.
// Panels after the first draw a separator line on their left edge.
class Panel : public QLabel
{
public:
    Panel(int preferredWidth, bool separator, QWidget *parent)
        : QLabel(parent)
        , m_preferredWidth(preferredWidth)
        , m_separator(separator)
    {
        setMinimumWidth(1);
        setFixedHeight(kPanelHeight);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        // The bottom margin lifts the text one pixel, to where Notepad++ draws it.
        setContentsMargins(separator ? kTextPadding : kFirstPanelTextPadding, 0, 0, 2);
    }

    QSize sizeHint() const override
    {
        return QSize(m_preferredWidth, kPanelHeight);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QLabel::paintEvent(event);
        if (!m_separator)
            return;
        QPainter painter(this);
        painter.setPen(kLine);
        painter.drawLine(0, 1, 0, height() - 1);
    }

private:
    int m_preferredWidth;
    bool m_separator;
};

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace

EditorStatusBar::EditorStatusBar(QWidget *parent)
    : QStatusBar(parent)
{
    // The app fills the browser tab, so there is no window edge to drag.
    setSizeGripEnabled(false);

    QPalette barPalette = palette();
    barPalette.setColor(QPalette::Window, kBackground);
    setPalette(barPalette);
    setAutoFillBackground(true);

    QFont barFont = font();
    barFont.setPointSizeF(kFontPointSize);
    setFont(barFont);

    // QStatusBar spaces its items itself, so the panels sit in one container
    // item whose layout puts them edge to edge at exact widths.
    auto *row = new QWidget(this);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, kTopLineHeight, 0, 0);
    rowLayout->setSpacing(0);

    m_documentType = new Panel(0, false, row);
    m_documentSize = new Panel(kDocumentSizeWidth, true, row);
    m_position = new Panel(kPositionWidth, true, row);
    m_eolFormat = new Panel(kEolFormatWidth, true, row);
    m_encoding = new Panel(kEncodingWidth, true, row);
    m_typingMode = new Panel(kTypingModeWidth, true, row);
    QLabel *tail = new Panel(kTailWidth, true, row);

    rowLayout->addWidget(m_documentType, 1);
    for (QLabel *panel : {m_documentSize, m_position, m_eolFormat, m_encoding, m_typingMode, tail})
        rowLayout->addWidget(panel);

    addWidget(row, 1);
    setContentsMargins(0, 0, 0, 0);
    if (QLayout *barLayout = layout()) {
        barLayout->setContentsMargins(0, 0, 0, 0);
        barLayout->setSpacing(0);
    }
    // QStatusBar would otherwise add a few pixels of its own above the panels.
    setFixedHeight(kTopLineHeight + kPanelHeight);
}

void EditorStatusBar::showTexts(const editor_core::StatusBarTexts &texts)
{
    m_documentType->setText(toQString(texts.document_type));
    m_documentSize->setText(toQString(texts.document_size));
    m_position->setText(toQString(texts.position));
    m_eolFormat->setText(toQString(texts.eol_format));
    m_encoding->setText(toQString(texts.encoding));
    m_typingMode->setText(toQString(texts.typing_mode));
}

QStringList EditorStatusBar::texts() const
{
    return {m_documentType->text(), m_documentSize->text(), m_position->text(),
            m_eolFormat->text(), m_encoding->text(), m_typingMode->text()};
}

void EditorStatusBar::paintEvent(QPaintEvent *event)
{
    QStatusBar::paintEvent(event);

    // A line along the top edge sets the bar apart from the editor.
    QPainter painter(this);
    painter.setPen(kLine);
    painter.drawLine(0, 0, width() - 1, 0);
}
