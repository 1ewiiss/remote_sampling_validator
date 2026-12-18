#include "src/ui/ui_theme.h"

#include <QtCore/QString>
#include <QtCore/QVariant>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QPalette>
#include <QtWidgets/QApplication>
#include <QtWidgets/QStyle>
#include <QtWidgets/QWidget>

namespace {

	constexpr char kWindow[] = "#F4F7FA";
	constexpr char kSurface[] = "#FFFFFF";
	constexpr char kSurfaceAlternate[] = "#EEF3F7";
	constexpr char kBorder[] = "#D7E0E8";
	constexpr char kTextPrimary[] = "#17202A";
	constexpr char kTextSecondary[] = "#5E6C79";

	constexpr char kPrimary[] = "#1F5F8B";
	constexpr char kPrimaryHover[] = "#174B70";
	constexpr char kPrimaryPressed[] = "#123B59";
	constexpr char kFocus[] = "#2F80ED";
	constexpr char kSelection[] = "#DCECF7";

	constexpr char kSuccess[] = "#237A49";
	constexpr char kWarning[] = "#8A4F08";
	constexpr char kError[] = "#B42318";

	constexpr char kDisabledBackground[] = "#E6EBF0";
	constexpr char kDisabledText[] = "#596773";

	constexpr char kControlHover[] = "#E7EEF4";
	constexpr char kControlPressed[] = "#DCE5EC";
	constexpr char kSuccessBackground[] = "#E8F4EC";
	constexpr char kWarningBackground[] = "#FFF3DF";
	constexpr char kErrorBackground[] = "#FCEBE9";
	constexpr char kMapBackground[] = "#E9EEF2";

	constexpr char kMapStudyAreaOutline[] = "#A64B0A";
	constexpr char kMapSampleAcceptedFill[] = "#3F9B64";
	constexpr char kMapSampleRejectedFill[] = "#D4554C";
	constexpr char kMapSampleUncertainFill[] = "#D99B2B";

	QColor ThemeColor(const char* value) {
		return QColor(QLatin1String(value));
	}

	struct ThemeToken {
		const char* placeholder;
		const char* value;
	};

	QString BuildStyleSheet() {
		QString style_sheet = QStringLiteral(R"QSS(
QMainWindow {
	background-color: {{window}};
	color: {{textPrimary}};
}

QMainWindow::separator {
	background-color: {{border}};
	width: 1px;
	height: 1px;
}

QSplitter::handle {
	background-color: {{window}};
}

QSplitter::handle:horizontal {
	width: 6px;
	border-left: 1px solid {{border}};
	border-right: 1px solid {{border}};
}

QSplitter::handle:hover {
	background-color: {{controlHover}};
}

QSplitter::handle:pressed {
	background-color: {{selection}};
}

QWidget {
	color: {{textPrimary}};
}

QLabel {
	background-color: transparent;
	color: {{textPrimary}};
}

QLabel[textRole="pageTitle"] {
	font-size: 21px;
	font-weight: 600;
}

QLabel[textRole="sectionTitle"] {
	font-size: 16px;
	font-weight: 600;
}

QLabel[textRole="secondary"] {
	color: {{textSecondary}};
}

QLabel[textRole="caption"] {
	color: {{textSecondary}};
	font-size: 12px;
}

QWidget[surfaceRole="alternate"] {
	background-color: {{surfaceAlternate}};
	border: 1px solid {{border}};
	border-radius: 4px;
	padding: 12px;
}

QLabel[feedbackState="success"] {
	color: {{success}};
	background-color: {{successBackground}};
	border: 1px solid {{success}};
	border-left-width: 3px;
	border-radius: 4px;
	padding: 8px;
}

QLabel[feedbackState="warning"] {
	color: {{warning}};
	background-color: {{warningBackground}};
	border: 1px solid {{warning}};
	border-left-width: 3px;
	border-radius: 4px;
	padding: 8px;
}

QLabel[feedbackState="error"] {
	color: {{error}};
	background-color: {{errorBackground}};
	border: 1px solid {{error}};
	border-left-width: 3px;
	border-radius: 4px;
	padding: 8px;
}

QLabel[textRole="caption"][feedbackState="error"] {
	color: {{error}};
	background-color: transparent;
	border: none;
	padding: 0;
	font-weight: 600;
}

QLabel[feedbackState="stale"] {
	color: {{warning}};
	background-color: {{warningBackground}};
	border: 1px solid {{warning}};
	border-left-width: 3px;
	border-radius: 4px;
	padding: 8px;
	font-weight: 600;
}

QPushButton,
QToolButton {
	min-height: 30px;
	padding: 0 12px;
	color: {{textPrimary}};
	background-color: {{surface}};
	border: 1px solid {{border}};
	border-radius: 4px;
	font-size: 13px;
	font-weight: 600;
}

QPushButton:hover,
QToolButton:hover {
	background-color: {{controlHover}};
	border-color: {{primary}};
}

QPushButton:pressed,
QToolButton:pressed {
	background-color: {{controlPressed}};
	border-color: {{primaryPressed}};
}

QPushButton:checked,
QToolButton:checked {
	color: {{primary}};
	background-color: {{selection}};
	border-color: {{primary}};
}

QPushButton[uiRole="primary"],
QToolButton[uiRole="primary"] {
	min-height: 32px;
	color: {{surface}};
	background-color: {{primary}};
	border-color: {{primary}};
}

QPushButton[uiRole="primary"]:hover,
QToolButton[uiRole="primary"]:hover {
	background-color: {{primaryHover}};
	border-color: {{primaryHover}};
}

QPushButton[uiRole="primary"]:pressed,
QToolButton[uiRole="primary"]:pressed {
	background-color: {{primaryPressed}};
	border-color: {{primaryPressed}};
}

QPushButton[uiRole="danger"],
QToolButton[uiRole="danger"] {
	color: {{error}};
	background-color: {{surface}};
	border-color: {{error}};
}

QPushButton[uiRole="danger"]:hover,
QToolButton[uiRole="danger"]:hover {
	background-color: {{errorBackground}};
}

QPushButton[uiRole="danger"]:pressed,
QToolButton[uiRole="danger"]:pressed {
	color: {{surface}};
	background-color: {{error}};
}

QPushButton[uiRole="text"],
QToolButton[uiRole="text"] {
	color: {{primary}};
	background-color: transparent;
	border-color: transparent;
}

QPushButton[uiRole="text"]:hover,
QToolButton[uiRole="text"]:hover {
	background-color: {{controlHover}};
	border-color: transparent;
}

QPushButton[uiRole="text"]:checked,
QToolButton[uiRole="text"]:checked {
	color: {{primary}};
	background-color: {{selection}};
	border-color: {{primary}};
}

QPushButton[uiRole="text"]:pressed,
QToolButton[uiRole="text"]:pressed {
	color: {{primaryPressed}};
	background-color: {{controlPressed}};
	border-color: transparent;
}

QPushButton:disabled,
QToolButton:disabled,
QPushButton[uiRole="primary"]:disabled,
QToolButton[uiRole="primary"]:disabled,
QPushButton[uiRole="danger"]:disabled,
QToolButton[uiRole="danger"]:disabled {
	color: {{disabledText}};
	background-color: {{disabledBackground}};
	border-color: {{border}};
}

QPushButton:focus:enabled,
QToolButton:focus:enabled {
	border: 2px solid {{focus}};
	padding-left: 11px;
	padding-right: 11px;
}

QLineEdit,
QComboBox,
QPlainTextEdit {
	color: {{textPrimary}};
	background-color: {{surface}};
	border: 1px solid {{border}};
	border-radius: 4px;
	selection-color: {{textPrimary}};
	selection-background-color: {{selection}};
}

QLineEdit,
QComboBox {
	min-height: 30px;
}

QLineEdit {
	padding: 0 8px;
}

QComboBox {
	padding: 0 24px 0 8px;
}

QPlainTextEdit {
	padding: 8px;
}

QLineEdit:hover,
QComboBox:hover,
QPlainTextEdit:hover {
	border-color: {{primary}};
}

QLineEdit:focus,
QComboBox:focus,
QPlainTextEdit:focus {
	border: 2px solid {{focus}};
}

QLineEdit[readOnly="true"],
QPlainTextEdit[readOnly="true"] {
	color: {{textPrimary}};
	background-color: {{surfaceAlternate}};
	border-color: {{border}};
}

QLineEdit[readOnly="true"]:hover,
QPlainTextEdit[readOnly="true"]:hover {
	border-color: {{border}};
}

QLineEdit:disabled,
QComboBox:disabled,
QPlainTextEdit:disabled {
	color: {{disabledText}};
	background-color: {{disabledBackground}};
	border-color: {{border}};
}

QLineEdit[feedbackState="error"],
QComboBox[feedbackState="error"],
QPlainTextEdit[feedbackState="error"] {
	border: 2px solid {{error}};
	background-color: {{errorBackground}};
}

QLineEdit[feedbackState="error"]:focus,
QComboBox[feedbackState="error"]:focus,
QPlainTextEdit[feedbackState="error"]:focus {
	border: 2px solid {{focus}};
	background-color: {{errorBackground}};
}

QComboBox QAbstractItemView {
	color: {{textPrimary}};
	background-color: {{surface}};
	border: 1px solid {{border}};
	selection-color: {{textPrimary}};
	selection-background-color: {{selection}};
	outline: 0;
}

QCheckBox {
	spacing: 8px;
	padding: 2px;
	border: 1px solid transparent;
	border-radius: 3px;
}

QCheckBox::indicator {
	width: 16px;
	height: 16px;
}

QCheckBox:hover {
	color: {{primary}};
}

QCheckBox:focus {
	border-color: {{focus}};
}

QCheckBox:disabled {
	color: {{disabledText}};
}

QGroupBox {
	margin-top: 16px;
	padding-top: 12px;
	background-color: transparent;
	border: none;
	border-top: 1px solid {{border}};
	font-size: 13px;
	font-weight: 600;
}

QGroupBox::title {
	subcontrol-origin: margin;
	subcontrol-position: top left;
	left: 0;
	padding: 0 8px 0 0;
	color: {{textPrimary}};
	background-color: {{surface}};
}

QTabWidget::pane {
	background-color: {{surface}};
	border: 1px solid {{border}};
	border-top: none;
}

QTabBar QToolButton {
	padding: 0;
}

QTabBar::tab {
	min-height: 32px;
	padding: 0 8px;
	color: {{textSecondary}};
	background-color: {{surfaceAlternate}};
	border: none;
	border-bottom: 3px solid transparent;
	font-weight: 400;
}

QTabBar::tab:hover {
	color: {{primary}};
	background-color: {{controlHover}};
}

QTabBar::tab:selected {
	color: {{primary}};
	background-color: {{surface}};
	border-bottom-color: {{primary}};
	font-weight: 600;
}

QTabBar::tab:disabled {
	color: {{disabledText}};
	background-color: {{disabledBackground}};
}

QTabBar:focus {
	border: 1px solid {{focus}};
}

QTableWidget,
QTreeWidget {
	color: {{textPrimary}};
	background-color: {{surface}};
	alternate-background-color: {{surfaceAlternate}};
	border: 1px solid {{border}};
	gridline-color: {{border}};
	selection-color: {{textPrimary}};
	selection-background-color: {{selection}};
	outline: 0;
}

QTableWidget:focus,
QTreeWidget:focus {
	border: 2px solid {{focus}};
}

QTableWidget::item,
QTreeWidget::item {
	min-height: 28px;
	padding: 4px 8px;
}

QTableWidget::item:hover,
QTreeWidget::item:hover {
	background-color: {{controlHover}};
}

QTableWidget::item:selected,
QTreeWidget::item:selected {
	color: {{textPrimary}};
	background-color: {{selection}};
}

QHeaderView::section {
	min-height: 30px;
	padding: 0 8px;
	color: {{textPrimary}};
	background-color: {{surfaceAlternate}};
	border: none;
	border-right: 1px solid {{border}};
	border-bottom: 1px solid {{border}};
	font-size: 12px;
	font-weight: 600;
}

QScrollBar:vertical {
	width: 12px;
	margin: 0;
	background-color: {{surfaceAlternate}};
	border: none;
}

QScrollBar:horizontal {
	height: 12px;
	margin: 0;
	background-color: {{surfaceAlternate}};
	border: none;
}

QScrollBar::handle:vertical,
QScrollBar::handle:horizontal {
	min-width: 28px;
	min-height: 28px;
	margin: 2px;
	background-color: {{disabledText}};
	border: none;
	border-radius: 4px;
}

QScrollBar::handle:vertical:hover,
QScrollBar::handle:horizontal:hover {
	background-color: {{primary}};
}

QProgressBar {
	min-height: 20px;
	color: {{textPrimary}};
	background-color: {{surfaceAlternate}};
	border: 1px solid {{border}};
	border-radius: 4px;
	text-align: center;
}

QProgressBar::chunk {
	background-color: {{primary}};
	border-radius: 3px;
}

QMenuBar {
	color: {{textPrimary}};
	background-color: {{surface}};
	border-bottom: 1px solid {{border}};
}

QMenuBar::item {
	padding: 6px 10px;
	background-color: transparent;
}

QMenuBar::item:selected,
QMenuBar::item:pressed {
	color: {{primary}};
	background-color: {{controlHover}};
}

QMenu {
	color: {{textPrimary}};
	background-color: {{surface}};
	border: 1px solid {{border}};
	padding: 4px;
}

QMenu::item {
	min-height: 28px;
	padding: 4px 28px 4px 10px;
}

QMenu::item:selected {
	color: {{textPrimary}};
	background-color: {{selection}};
}

QMenu::item:disabled {
	color: {{disabledText}};
	background-color: transparent;
}

QMenu::separator {
	height: 1px;
	margin: 4px 8px;
	background-color: {{border}};
}

QToolBar {
	min-height: 36px;
	padding: 3px 6px;
	spacing: 4px;
	background-color: {{surface}};
	border: none;
	border-bottom: 1px solid {{border}};
}

QToolBar::separator {
	width: 1px;
	margin: 6px 4px;
	background-color: {{border}};
}

QToolBar QToolButton {
	min-height: 28px;
	padding: 0 8px;
	background-color: transparent;
	border-color: transparent;
	border-radius: 3px;
	font-weight: 500;
}

QToolBar QToolButton:hover {
	background-color: {{controlHover}};
	border-color: {{border}};
}

QToolBar QToolButton:pressed,
QToolBar QToolButton:checked {
	color: {{primary}};
	background-color: {{selection}};
	border-color: {{primary}};
}

QStatusBar {
	color: {{textSecondary}};
	background-color: {{surface}};
	border-top: 1px solid {{border}};
	font-size: 12px;
	min-height: 24px;
}

QStatusBar::item {
	border: none;
}

QDockWidget {
	color: {{textPrimary}};
	background-color: {{surface}};
}

QDockWidget::title {
	min-height: 30px;
	padding-left: 8px;
	color: {{textPrimary}};
	background-color: {{surfaceAlternate}};
	border-bottom: 1px solid {{border}};
	font-weight: 600;
}

QGraphicsView#map_canvas {
	background-color: {{mapBackground}};
	border: 1px solid {{border}};
}

QMessageBox {
	color: {{textPrimary}};
	background-color: {{surface}};
}

QMessageBox QLabel {
	color: {{textPrimary}};
	background-color: transparent;
}

QToolTip {
	color: {{textPrimary}};
	background-color: {{surface}};
	border: 1px solid {{border}};
	padding: 4px 6px;
}
)QSS");

		const ThemeToken tokens[] = {
			{"{{window}}", kWindow},
			{"{{surface}}", kSurface},
			{"{{surfaceAlternate}}", kSurfaceAlternate},
			{"{{border}}", kBorder},
			{"{{textPrimary}}", kTextPrimary},
			{"{{textSecondary}}", kTextSecondary},
			{"{{primary}}", kPrimary},
			{"{{primaryHover}}", kPrimaryHover},
			{"{{primaryPressed}}", kPrimaryPressed},
			{"{{focus}}", kFocus},
			{"{{selection}}", kSelection},
			{"{{success}}", kSuccess},
			{"{{warning}}", kWarning},
			{"{{error}}", kError},
			{"{{disabledBackground}}", kDisabledBackground},
			{"{{disabledText}}", kDisabledText},
			{"{{controlHover}}", kControlHover},
			{"{{controlPressed}}", kControlPressed},
			{"{{successBackground}}", kSuccessBackground},
			{"{{warningBackground}}", kWarningBackground},
			{"{{errorBackground}}", kErrorBackground},
			{"{{mapBackground}}", kMapBackground},
		};

		for (const ThemeToken& token : tokens) {
			style_sheet.replace(
				QLatin1String(token.placeholder),
				QLatin1String(token.value));
		}

		return style_sheet;
	}

	const char* ControlRoleName(
		UiTheme::ControlRole role) {
		switch (role) {
		case UiTheme::ControlRole::kSecondary:
			return "secondary";
		case UiTheme::ControlRole::kPrimary:
			return "primary";
		case UiTheme::ControlRole::kDanger:
			return "danger";
		case UiTheme::ControlRole::kText:
			return "text";
		}

		return "secondary";
	}

	const char* TextRoleName(UiTheme::TextRole role) {
		switch (role) {
		case UiTheme::TextRole::kBody:
			return nullptr;
		case UiTheme::TextRole::kPageTitle:
			return "pageTitle";
		case UiTheme::TextRole::kSectionTitle:
			return "sectionTitle";
		case UiTheme::TextRole::kSecondary:
			return "secondary";
		case UiTheme::TextRole::kCaption:
			return "caption";
		}

		return nullptr;
	}

	const char* FeedbackStateName(
		UiTheme::FeedbackState state) {
		switch (state) {
		case UiTheme::FeedbackState::kNone:
			return nullptr;
		case UiTheme::FeedbackState::kSuccess:
			return "success";
		case UiTheme::FeedbackState::kWarning:
			return "warning";
		case UiTheme::FeedbackState::kError:
			return "error";
		case UiTheme::FeedbackState::kStale:
			return "stale";
		}

		return nullptr;
	}

	const char* SurfaceRoleName(
		UiTheme::SurfaceRole role) {
		switch (role) {
		case UiTheme::SurfaceRole::kDefault:
			return nullptr;
		case UiTheme::SurfaceRole::kAlternate:
			return "alternate";
		}

		return nullptr;
	}

}  // namespace

void UiTheme::Apply(QApplication* application) {
	if (application == nullptr) {
		return;
	}

	QFont application_font(
		QStringLiteral("Microsoft YaHei UI"));
	application_font.setPixelSize(13);
	application_font.setWeight(QFont::Normal);
	application->setFont(application_font);

	QPalette palette = application->palette();

	palette.setColor(
		QPalette::Window,
		ThemeColor(kWindow));
	palette.setColor(
		QPalette::WindowText,
		ThemeColor(kTextPrimary));
	palette.setColor(
		QPalette::Base,
		ThemeColor(kSurface));
	palette.setColor(
		QPalette::AlternateBase,
		ThemeColor(kSurfaceAlternate));
	palette.setColor(
		QPalette::Text,
		ThemeColor(kTextPrimary));
	palette.setColor(
		QPalette::Button,
		ThemeColor(kSurface));
	palette.setColor(
		QPalette::ButtonText,
		ThemeColor(kTextPrimary));
	palette.setColor(
		QPalette::Highlight,
		ThemeColor(kSelection));
	palette.setColor(
		QPalette::HighlightedText,
		ThemeColor(kTextPrimary));
	palette.setColor(
		QPalette::Link,
		ThemeColor(kPrimary));
	palette.setColor(
		QPalette::BrightText,
		ThemeColor(kError));

	palette.setColor(
		QPalette::Disabled,
		QPalette::WindowText,
		ThemeColor(kDisabledText));
	palette.setColor(
		QPalette::Disabled,
		QPalette::Text,
		ThemeColor(kDisabledText));
	palette.setColor(
		QPalette::Disabled,
		QPalette::ButtonText,
		ThemeColor(kDisabledText));
	palette.setColor(
		QPalette::Disabled,
		QPalette::Base,
		ThemeColor(kDisabledBackground));
	palette.setColor(
		QPalette::Disabled,
		QPalette::Button,
		ThemeColor(kDisabledBackground));

	application->setPalette(palette);
	application->setStyleSheet(BuildStyleSheet());
}

void UiTheme::SetControlRole(
	QWidget* widget,
	ControlRole role) {
	SetSemanticProperty(
		widget,
		"uiRole",
		ControlRoleName(role));
}

void UiTheme::SetTextRole(
	QWidget* widget,
	TextRole role) {
	SetSemanticProperty(
		widget,
		"textRole",
		TextRoleName(role));
}

void UiTheme::SetFeedbackState(
	QWidget* widget,
	FeedbackState state) {
	SetSemanticProperty(
		widget,
		"feedbackState",
		FeedbackStateName(state));
}

void UiTheme::SetSurfaceRole(
	QWidget* widget,
	SurfaceRole role) {
	SetSemanticProperty(
		widget,
		"surfaceRole",
		SurfaceRoleName(role));
}

void UiTheme::SetSemanticProperty(
	QWidget* widget,
	const char* property_name,
	const char* property_value) {
	if (widget == nullptr ||
		property_name == nullptr) {
		return;
	}

	const QVariant value =
		property_value == nullptr
		? QVariant()
		: QVariant(
			QString::fromLatin1(property_value));

	widget->setProperty(property_name, value);

	QStyle* const widget_style = widget->style();
	if (widget_style != nullptr) {
		widget_style->unpolish(widget);
		widget_style->polish(widget);
	}

	widget->update();
}

QColor UiTheme::Color(ColorRole role) {
	switch (role) {
	case ColorRole::kMapBackground:
		return ThemeColor(kMapBackground);
	case ColorRole::kMapStudyAreaOutline:
		return ThemeColor(kMapStudyAreaOutline);
	case ColorRole::kMapStudyAreaFill:
		return QColor(218, 112, 28, 55);
	case ColorRole::kMapSamplePendingOutline:
		return ThemeColor(kDisabledText);
	case ColorRole::kMapSampleAcceptedOutline:
		return ThemeColor(kSuccess);
	case ColorRole::kMapSampleAcceptedFill:
		return ThemeColor(kMapSampleAcceptedFill);
	case ColorRole::kMapSampleRejectedOutline:
		return ThemeColor(kError);
	case ColorRole::kMapSampleRejectedFill:
		return ThemeColor(kMapSampleRejectedFill);
	case ColorRole::kMapSampleUncertainOutline:
		return ThemeColor(kWarning);
	case ColorRole::kMapSampleUncertainFill:
		return ThemeColor(kMapSampleUncertainFill);
	case ColorRole::kMapSelection:
		return ThemeColor(kFocus);
	}

	return QColor();
}