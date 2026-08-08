#include <QtCore/QCoreApplication>
#include <QtCore/QtGlobal>
#include <QtGui/QGuiApplication>
#include <QtWidgets/QApplication>

#include "src/ui/remote_sampling_validator.h"
#include "src/ui/ui_theme.h"

int main(int argc, char* argv[]) {
	QCoreApplication::setAttribute(
		Qt::AA_EnableHighDpiScaling);
	QCoreApplication::setAttribute(
		Qt::AA_UseHighDpiPixmaps);

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
	QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
		Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
#endif

	QApplication app(argc, argv);

	UiTheme::Apply(&app);

	RemoteSamplingValidator window;
	window.show();

	return app.exec();
}
