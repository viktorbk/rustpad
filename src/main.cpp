#include "MainWindow.h"

#ifdef Q_OS_WASM
#include "WasmBrowser.h"
#endif

#include <QApplication>
#include <QStyleHints>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

#ifdef Q_OS_WASM
    wasm_browser::trackKeyEvents();
#endif

    // The editor is styled light for now, so Qt's own controls (scroll bars,
    // status bar) are kept light too instead of following a dark browser.
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);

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
