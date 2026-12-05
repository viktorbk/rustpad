#pragma once

#include <QIcon>
#include <QTabBar>

// Tab bar painted like Notepad++'s: grey inactive tabs, a light active tab
// with an orange bar on top, a saved/unsaved icon and a close button on the
// active tab.
class DocumentTabBar : public QTabBar
{
    Q_OBJECT

public:
    explicit DocumentTabBar(QWidget *parent = nullptr);

    // Appends a tab and returns its index.
    int addDocumentTab(const QString &title);
    void setTabModified(int index, bool modified);

    // The close button of the tab, in this widget's coordinates.
    QRect closeButtonRect(int index) const;

signals:
    void closeRequested(int index);
    // Double-click on the empty part of the bar.
    void newTabRequested();

protected:
    QSize tabSizeHint(int index) const override;
    QSize minimumTabSizeHint(int index) const override;
    void paintEvent(QPaintEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void tabRemoved(int index) override;
    void tabLayoutChange() override;

private:
    void updateCloseButtons();
    void positionCloseButtons();
    QRect contentRect(int index, bool active) const;
    void paintTab(QPainter &painter, int index, bool active) const;

    QIcon m_savedIcon;
    QIcon m_unsavedIcon;
    QIcon m_closeIcon;
};
