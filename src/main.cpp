#include "MainWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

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
