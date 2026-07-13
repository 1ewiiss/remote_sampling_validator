#include "stdafx.h"

#include <QtWidgets/QApplication>

#include "src/ui/remote_sampling_validator.h"

int main(int argc, char* argv[]) {
	QApplication app(argc, argv);
	RemoteSamplingValidator window;
	window.show();
	return app.exec();
}
