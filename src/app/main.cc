#include <QtWidgets/QApplication>

#include "src/ui/remote_sampling_validator.h"
#include "src/ui/ui_theme.h"

int main(int argc, char* argv[]) {
	QApplication app(argc, argv);

	UiTheme::Apply(&app);

	RemoteSamplingValidator window;
	window.show();
	return app.exec();
}
