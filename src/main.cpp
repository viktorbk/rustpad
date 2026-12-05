#include "MainWindow.h"

#ifdef Q_OS_WASM
#include "WasmBrowser.h"
#endif

#include <QApplication>
#include <QFontDatabase>
#include <QProxyStyle>
#include <QStyleHints>

namespace {

constexpr qreal kUiFontPointSize = 9.0; // the size Windows and Notepad++ use for menus and tabs

// Qt's default style underlines the access key in every menu title all the
// time. Windows only does so while Alt is held, so plain titles are closer.
class AppStyle : public QProxyStyle
{
public:
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *returnData) const override
    {
        if (hint == SH_UnderlineShortcut)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }
};

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

#ifdef Q_OS_WASM
    wasm_browser::trackKeyEvents();
    wasm_browser::keepMenuShortcutsFromBrowser(&app);
#endif

    // The editor is styled light for now, so Qt's own controls (scroll bars,
    // status bar) are kept light too instead of following a dark browser.
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);

    app.setStyle(new AppStyle);

    // The bold face of the editor's font; see resources/README.md.
    if (QFontDatabase::addApplicationFont(QStringLiteral(":/editor-fonts/DejaVuSansMono-Bold.ttf")) < 0)
        qWarning("The bold editor font could not be loaded.");

    QFont uiFont = app.font();
    uiFont.setPointSizeF(kUiFontPointSize);
    app.setFont(uiFont);

    MainWindow window;
#ifdef Q_OS_WASM
    // Fill the browser tab instead of floating as a framed window inside it.
    window.setWindowFlag(Qt::FramelessWindowHint);
    window.showMaximized();
#else
    window.resize(1000, 700);
    window.show();
#endif

    return app.exec();
}
