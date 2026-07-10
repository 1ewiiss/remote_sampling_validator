#include "stdafx.h"
#include "remote_sampling_validator.h"
#include <QtWidgets/QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    RemoteSamplingValidator window;
    window.show();
    return app.exec();
}
