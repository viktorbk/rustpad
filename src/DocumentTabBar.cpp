#include "DocumentTabBar.h"

#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>

namespace {

// Geometry and colours measured from Notepad++ on Windows at 100 % scaling.
constexpr int kBarHeight = 24;
constexpr int kInactiveTopInset = 2;  // inactive tabs sit two pixels lower
constexpr int kTabGap = 4;            // space to the right of each tab
constexpr int kLeftPadding = 6;
constexpr int kIconSize = 16;
constexpr int kIconTextSpacing = 4;
constexpr int kTextButtonSpacing = 6;
constexpr int kCloseButtonSize = 14;
constexpr int kRightPadding = 5;
constexpr int kActiveBarTop = 2;
constexpr int kActiveBarHeight = 4;

const QColor kBarBackground(0xF0, 0xF0, 0xF0);
const QColor kInactiveTab(0xC0, 0xC0, 0xC0);
const QColor kInactiveText(0x80, 0x80, 0x80);
const QColor kActiveTab(0xF0, 0xF0, 0xF0);
const QColor kActiveText(0x00, 0x00, 0x00);
const QColor kActiveBar(0xFA, 0xAA, 0x3C);
const QColor kTopHighlight(0xFF, 0xFF, 0xFF);
const QColor kTopShade(0xE3, 0xE3, 0xE3);

} // namespace

DocumentTabBar::DocumentTabBar(QWidget *parent)
    : QTabBar(parent)
    , m_savedIcon(QStringLiteral(":/icons/tabbar/saved.ico"))
    , m_unsavedIcon(QStringLiteral(":/icons/tabbar/unsaved.ico"))
    , m_closeIcon(QStringLiteral(":/icons/tabbar/closeTabButton.ico"))
{
    setDrawBase(false);
    setExpanding(false);
    setUsesScrollButtons(true);
    setElideMode(Qt::ElideNone);
    setFixedHeight(kBarHeight);
    // Clicking a tab must leave the keyboard focus in the editor.
    setFocusPolicy(Qt::NoFocus);

    connect(this, &QTabBar::currentChanged, this, [this] { updateCloseButtons(); });
}

int DocumentTabBar::addDocumentTab(const QString &title)
{
    const int index = addTab(m_savedIcon, title);

    auto *closeButton = new QToolButton(this);
    closeButton->setAutoRaise(true);
    closeButton->setFocusPolicy(Qt::NoFocus);
    closeButton->setFixedSize(kCloseButtonSize, kCloseButtonSize);
    closeButton->setIconSize(QSize(11, 11));
    closeButton->setStyleSheet(QStringLiteral("QToolButton { border: none; padding: 0; }"));
    connect(closeButton, &QToolButton::clicked, this, [this, closeButton] {
        for (int tab = 0; tab < count(); ++tab) {
            if (tabButton(tab, QTabBar::RightSide) == closeButton) {
                emit closeRequested(tab);
                return;
            }
        }
    });
    setTabButton(index, QTabBar::RightSide, closeButton);
    updateCloseButtons();
    return index;
}

void DocumentTabBar::setTabModified(int index, bool modified)
{
    setTabIcon(index, modified ? m_unsavedIcon : m_savedIcon);
}

QRect DocumentTabBar::closeButtonRect(int index) const
{
    const QWidget *button = tabButton(index, QTabBar::RightSide);
    return button ? button->geometry() : QRect();
}

// Only the active tab shows its close button, as in Notepad++; the others keep
// the space so tabs do not change width when they are selected.
void DocumentTabBar::updateCloseButtons()
{
    for (int tab = 0; tab < count(); ++tab) {
        if (auto *button = qobject_cast<QToolButton *>(tabButton(tab, QTabBar::RightSide))) {
            const bool active = tab == currentIndex();
            button->setIcon(active ? m_closeIcon : QIcon());
            button->setEnabled(active);
        }
    }
    positionCloseButtons();
}

// The part of a tab that holds icon, title and close button: the body is
// narrower than the tab's cell by the gap, and the content starts below the
// top edge (and below the orange bar on the active tab).
QRect DocumentTabBar::contentRect(int index, bool active) const
{
    const QRect body = tabRect(index).adjusted(0, active ? 0 : kInactiveTopInset, active ? -2 : -kTabGap, 0);
    const int top = body.top() + (active ? kActiveBarTop + kActiveBarHeight : 2);
    return QRect(body.left(), top, body.width(), body.bottom() - top + 1);
}

// QTabBar centres a tab's button in the whole tab; the title sits lower, in
// the content part, and the button has to line up with it.
void DocumentTabBar::positionCloseButtons()
{
    for (int tab = 0; tab < count(); ++tab) {
        if (QWidget *button = tabButton(tab, QTabBar::RightSide)) {
            const QRect content = contentRect(tab, tab == currentIndex());
            button->move(button->x(), content.top() + (content.height() - button->height()) / 2);
        }
    }
}

void DocumentTabBar::tabLayoutChange()
{
    QTabBar::tabLayoutChange();
    positionCloseButtons();
}

QSize DocumentTabBar::tabSizeHint(int index) const
{
    const int textWidth = fontMetrics().horizontalAdvance(tabText(index));
    const int width = kLeftPadding + kIconSize + kIconTextSpacing + textWidth + kTextButtonSpacing
            + kCloseButtonSize + kRightPadding + kTabGap;
    return QSize(width, kBarHeight);
}

QSize DocumentTabBar::minimumTabSizeHint(int index) const
{
    return tabSizeHint(index);
}

void DocumentTabBar::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), kBarBackground);
    for (int tab = 0; tab < count(); ++tab) {
        if (tab != currentIndex())
            paintTab(painter, tab, false);
    }
    if (currentIndex() >= 0)
        paintTab(painter, currentIndex(), true);
}

void DocumentTabBar::paintTab(QPainter &painter, int index, bool active) const
{
    // The gap belongs to the tab's cell; the active tab also covers part of it.
    QRect body = tabRect(index).adjusted(0, active ? 0 : kInactiveTopInset, active ? -2 : -kTabGap, 0);
    painter.fillRect(body, active ? kActiveTab : kInactiveTab);
    painter.setPen(kTopHighlight);
    painter.drawLine(body.topLeft(), body.topRight());
    painter.setPen(kTopShade);
    painter.drawLine(body.left(), body.top() + 1, body.right(), body.top() + 1);
    if (active)
        painter.fillRect(body.left(), body.top() + kActiveBarTop, body.width(), kActiveBarHeight, kActiveBar);

    // Content is centred in the part below the top edge (and the orange bar).
    const QRect content = contentRect(index, active).adjusted(kLeftPadding, 0, 0, 0);

    const QRect iconRect(content.left(), content.top() + (content.height() - kIconSize) / 2, kIconSize, kIconSize);
    tabIcon(index).paint(&painter, iconRect);

    const int textLeft = iconRect.right() + 1 + kIconTextSpacing;
    const int textRight = body.right() - kRightPadding - kCloseButtonSize - kTextButtonSpacing;
    painter.setPen(active ? kActiveText : kInactiveText);
    painter.drawText(QRect(textLeft, content.top(), textRight - textLeft + 1, content.height()),
                     Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, tabText(index));
}

void DocumentTabBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && tabAt(event->position().toPoint()) < 0) {
        emit newTabRequested();
        return;
    }
    QTabBar::mouseDoubleClickEvent(event);
}

void DocumentTabBar::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MiddleButton) {
        const int tab = tabAt(event->position().toPoint());
        if (tab >= 0) {
            emit closeRequested(tab);
            return;
        }
    }
    QTabBar::mouseReleaseEvent(event);
}

void DocumentTabBar::tabRemoved(int index)
{
    QTabBar::tabRemoved(index);
    updateCloseButtons();
}
