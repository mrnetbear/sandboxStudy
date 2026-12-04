#include "mainwindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    QCoreApplication::setApplicationName("sandboxStudy"); // общая папка конфигов с rootVis
    MainWindow w;
    w.show();
    return a.exec();
}
