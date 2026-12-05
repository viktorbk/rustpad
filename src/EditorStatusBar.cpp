#include "EditorStatusBar.h"

#include <QLabel>
#include <QLayout>
#include <QPainter>

#include <array>
#include <functional>

namespace {

// Geometry and colours measured from Notepad++ on Windows at 100 % scaling.
// Panel widths are logical pixels, in the order size, position, line endings,
// encoding, typing mode; the document type panel takes what is left.
constexpr std::array<quint32, 5> kPreferredWidths = {220, 260, 110, 120, 45};
constexpr quint32 kTailWidth = 20; // empty strip right of the last panel

constexpr int kPanelHeight = 22;
constexpr int kTopLineHeight = 1;
constexpr int kFirstPanelTextPadding = 1;
constexpr int kTextPadding = 6;
constexpr qreal kFontPointSize = 9.0;

const QColor kBackground(0xF0, 0xF0, 0xF0);
const QColor kLine(0xD7, 0xD7, 0xD7);

// One panel of the bar. Panels after the first draw a separator line on their
// left edge.
class Panel : public QLabel
{
public:
    Panel(bool separator, QWidget *parent)
        : QLabel(parent)
        , m_separator(separator)
    {
        // The bottom margin lifts the text one pixel, to where Notepad++ draws it.
        setContentsMargins(separator ? kTextPadding : kFirstPanelTextPadding, 0, 0, 2);
    }

    // Width at which the whole text shows, with the same padding on both sides.
    int neededWidth() const
    {
        if (text().isEmpty())
            return 0;
        return contentsMargins().left() + fontMetrics().horizontalAdvance(text()) + kTextPadding;
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QLabel::paintEvent(event);
        // No line where the panel starts at the window edge, which happens
        // when the panels before it have shrunk away.
        if (!m_separator || x() == 0)
            return;
        QPainter painter(this);
        painter.setPen(kLine);
        painter.drawLine(0, 1, 0, height() - 1);
    }

private:
    bool m_separator;
};

// Holds the panels. It places them itself (see EditorStatusBar::layoutPanels)
// and asks for no width, so the bar never forces the window wider than the
// browser.
class PanelRow : public QWidget
{
public:
    PanelRow(std::function<void()> onResize, QWidget *parent)
        : QWidget(parent)
        , m_onResize(std::move(onResize))
    {
    }

    QSize sizeHint() const override { return QSize(0, kTopLineHeight + kPanelHeight); }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void resizeEvent(QResizeEvent *) override { m_onResize(); }

private:
    std::function<void()> m_onResize;
};

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

int neededWidth(const QLabel *panel)
{
    return static_cast<const Panel *>(panel)->neededWidth();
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

    // QStatusBar spaces its items itself, so the panels sit in one item that
    // puts them edge to edge at exact widths.
    m_row = new PanelRow([this] { layoutPanels(); }, this);
    m_documentType = new Panel(false, m_row);
    m_documentSize = new Panel(true, m_row);
    m_position = new Panel(true, m_row);
    m_eolFormat = new Panel(true, m_row);
    m_encoding = new Panel(true, m_row);
    m_typingMode = new Panel(true, m_row);
    m_tail = new Panel(true, m_row);

    addWidget(m_row, 1);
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
    layoutPanels();
}

QStringList EditorStatusBar::texts() const
{
    QStringList result;
    for (const PanelInfo &panel : panels())
        result.append(panel.text);
    return result;
}

QList<EditorStatusBar::PanelInfo> EditorStatusBar::panels() const
{
    QList<PanelInfo> result;
    for (const QLabel *panel : {m_documentType, m_documentSize, m_position, m_eolFormat, m_encoding, m_typingMode})
        result.append({panel->text(), panel->width(), neededWidth(panel)});
    return result;
}

// The Rust core decides the widths: Notepad++'s where there is room, and in a
// narrow window whatever keeps the texts readable longest.
void EditorStatusBar::layoutPanels()
{
    const std::array<QLabel *, 5> sized = {m_documentSize, m_position, m_eolFormat, m_encoding, m_typingMode};
    std::array<quint32, 5> needed{};
    for (std::size_t index = 0; index < sized.size(); ++index)
        needed[index] = static_cast<quint32>(neededWidth(sized[index]));

    // This runs on every caret move; mostly nothing that decides the widths
    // has changed, and the panels can stay where they are.
    const quint32 available = static_cast<quint32>(qMax(m_row->width(), 0));
    if (m_laidOut && available == m_laidOutWidth && needed == m_laidOutNeeded)
        return;
    m_laidOut = true;
    m_laidOutWidth = available;
    m_laidOutNeeded = needed;

    const rust::Vec<quint32> widths = editor_core::status_bar_panel_widths(
            available,
            rust::Slice<const quint32>(kPreferredWidths.data(), kPreferredWidths.size()),
            rust::Slice<const quint32>(needed.data(), needed.size()), kTailWidth);

    const std::array<QLabel *, 7> ordered = {m_documentType, m_documentSize, m_position, m_eolFormat,
                                             m_encoding, m_typingMode, m_tail};
    int left = 0;
    for (std::size_t index = 0; index < ordered.size() && index < widths.size(); ++index) {
        const int width = static_cast<int>(widths[index]);
        ordered[index]->setGeometry(left, kTopLineHeight, width, kPanelHeight);
        left += width;
    }
}

void EditorStatusBar::paintEvent(QPaintEvent *event)
{
    QStatusBar::paintEvent(event);

    // A line along the top edge sets the bar apart from the editor.
    QPainter painter(this);
    painter.setPen(kLine);
    painter.drawLine(0, 0, width() - 1, 0);
}
