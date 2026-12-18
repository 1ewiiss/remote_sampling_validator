#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/ui_theme.h"
#include "src/core/sampling_factory.h"
#include "src/core/vector_reader.h"
#include "src/core/raster_reader.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <functional>
#include <QtCore/QThread>
#include <utility>

#include <QtCore/QRect>
#include <QtCore/QSize>
#include <QtGui/QPalette>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFileInfo>
#include <QtCore/QMargins>
#include <QtCore/QMetaObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStyleOption>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>
#include <QtGui/QFontMetrics>

namespace {

// Workers own their readers and snapshots. Only deliver the result after
// those resources have been released, and only to a live window.
template<typename Work>
void RunSamplingJob(QObject* window, Work work) {
	auto apply = std::make_shared<std::function<void()>>();
	auto* thread = QThread::create([work, apply] {
		*apply = work();
	});
	QObject::connect(thread, &QThread::finished, window,
		[apply] { (*apply)(); }, Qt::QueuedConnection);
	QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
	thread->start();
}


	constexpr int kSamplingParameterMinimumHeight = 300;
	constexpr int kSamplingPreviewMinimumHeight = 220;
	constexpr int kSamplingSummaryPathMaximumWidth = 220;

	class ElidedPathLineEdit final : public QLineEdit {
	public:
		explicit ElidedPathLineEdit(
			QWidget* parent = nullptr)
			: QLineEdit(parent) {
			setReadOnly(true);

			connect(
				this,
				&QLineEdit::textChanged,
				this,
				[this](const QString& path) {
					setToolTip(
						QDir::toNativeSeparators(path));
				});
		}

		QSize minimumSizeHint() const override {
			QSize hint = QLineEdit::minimumSizeHint();
			hint.setWidth(0);
			return hint;
		}

	protected:
		void paintEvent(QPaintEvent* event) override {
			// 获得键盘焦点时使用 QLineEdit 原生绘制，
			// 保留光标、选择和复制能力。
			if (hasFocus() || text().isEmpty()) {
				QLineEdit::paintEvent(event);
				return;
			}

			Q_UNUSED(event);

			QStyleOptionFrame option;
			initStyleOption(&option);

			QPainter painter(this);

			style()->drawPrimitive(
				QStyle::PE_PanelLineEdit,
				&option,
				&painter,
				this);

			QRect text_rect =
				style()->subElementRect(
					QStyle::SE_LineEditContents,
					&option,
					this);

			const QMargins margins = textMargins();

			text_rect.adjust(
				margins.left(),
				margins.top(),
				-margins.right(),
				-margins.bottom());

			const QString display_text =
				fontMetrics().elidedText(
					QDir::toNativeSeparators(text()),
					Qt::ElideMiddle,
					qMax(0, text_rect.width()));

			const QPalette::ColorGroup color_group =
				!isEnabled()
				? QPalette::Disabled
				: isActiveWindow()
				? QPalette::Active
				: QPalette::Inactive;

			painter.setPen(
				palette().color(
					color_group,
					QPalette::Text));

			painter.drawText(
				text_rect,
				Qt::AlignLeft | Qt::AlignVCenter,
				display_text);
		}
	};

	void ConfigureSamplingFormLayout(
		QFormLayout* layout) {
		if (layout == nullptr) {
			return;
		}

		layout->setContentsMargins(0, 0, 0, 0);
		layout->setHorizontalSpacing(16);
		layout->setVerticalSpacing(10);

		layout->setFieldGrowthPolicy(
			QFormLayout::AllNonFixedFieldsGrow);

		layout->setRowWrapPolicy(
			QFormLayout::WrapLongRows);

		layout->setLabelAlignment(
			Qt::AlignLeft | Qt::AlignVCenter);
	}

	QWidget* CreateSamplingField(
		QWidget* parent,
		QWidget* editor,
		const QString& unit,
		QLabel** error_label) {
		auto* container = new QWidget(parent);

		auto* container_layout =
			new QVBoxLayout(container);

		container_layout->setContentsMargins(
			0, 0, 0, 0);

		container_layout->setSpacing(4);

		auto* editor_row = new QWidget(container);

		auto* editor_layout =
			new QHBoxLayout(editor_row);

		editor_layout->setContentsMargins(
			0, 0, 0, 0);

		editor_layout->setSpacing(8);
		editor_layout->addWidget(editor, 1);

		if (!unit.isEmpty()) {
			auto* unit_label =
				new QLabel(unit, editor_row);

			UiTheme::SetTextRole(
				unit_label,
				UiTheme::TextRole::kSecondary);

			editor_layout->addWidget(unit_label);
		}

		auto* feedback_label =
			new QLabel(container);

		feedback_label->setWordWrap(true);
		feedback_label->setVisible(false);

		UiTheme::SetTextRole(
			feedback_label,
			UiTheme::TextRole::kCaption);

		container_layout->addWidget(editor_row);
		container_layout->addWidget(feedback_label);

		if (error_label != nullptr) {
			*error_label = feedback_label;
		}

		return container;
	}

	void AddSamplingFormRow(
		QFormLayout* layout,
		const QString& label_text,
		QWidget* buddy,
		QWidget* field_widget) {
		auto* label = new QLabel(label_text);

		if (buddy != nullptr) {
			label->setBuddy(buddy);
		}

		layout->addRow(label, field_widget);
	}

	QWidget* CreateSamplingPreviewMessagePage(
		QStackedWidget* parent,
		const QString& message) {
		auto* page = new QWidget(parent);

		auto* layout = new QVBoxLayout(page);
		layout->setContentsMargins(0, 0, 0, 0);

		auto* label = new QLabel(message, page);
		label->setWordWrap(true);

		UiTheme::SetTextRole(
			label,
			UiTheme::TextRole::kSecondary);

		layout->addWidget(label);
		layout->addStretch(1);

		return page;
	}

}  // namespace

using remote_sampling_validator_internal::ValidateGeneratedSamples;

void RemoteSamplingValidator::
CreateSamplingDesignPage() {
	sampling_field_error_labels_.clear();
	auto* page = new QWidget(task_tab_widget_);
	page->setObjectName("sampling_design_page");

	auto* outer_layout = new QVBoxLayout(page);
	outer_layout->setContentsMargins(0, 0, 0, 0);
	outer_layout->setSpacing(0);

	auto* scroll_area = new QScrollArea(page);
	scroll_area->setWidgetResizable(true);
	scroll_area->setHorizontalScrollBarPolicy(
		Qt::ScrollBarAlwaysOff);
	scroll_area->setVerticalScrollBarPolicy(
		Qt::ScrollBarAsNeeded);

	auto* content_widget =
		new QWidget(scroll_area);

	auto* page_layout =
		new QVBoxLayout(content_widget);

	page_layout->setContentsMargins(16, 16, 16, 16);
	page_layout->setSpacing(12);

	scroll_area->setWidget(content_widget);
	outer_layout->addWidget(scroll_area, 1);

	auto* method_group_box =
		new QGroupBox(tr("抽样方法"), content_widget);

	auto* method_layout =
		new QFormLayout(method_group_box);
	ConfigureSamplingFormLayout(method_layout);
	sampling_method_combo_box_ =
		new QComboBox(method_group_box);

	sampling_method_combo_box_->setObjectName(
		"sampling_method_combo_box");

	sampling_method_combo_box_->addItem(
		tr("简单随机抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kSimpleRandom));

	sampling_method_combo_box_->addItem(
		tr("系统抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kSystematic));

	sampling_method_combo_box_->addItem(
		tr("分层随机抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kStratified));

	sampling_method_combo_box_->addItem(
		tr("整群抽样"),
		static_cast<int>(
			sampling::SamplingMethod::kCluster));

	AddSamplingFormRow(
		method_layout,
		tr("抽样方法："),
		sampling_method_combo_box_,
		sampling_method_combo_box_);

	auto* parameters_group_box =
		new QGroupBox(tr("方法参数"), content_widget);

	auto* parameters_layout =
		new QVBoxLayout(parameters_group_box);

	sampling_parameter_stack_ =
		new QStackedWidget(parameters_group_box);

	sampling_parameter_stack_->setObjectName(
		"sampling_parameter_stack");

	sampling_parameter_stack_->setMinimumHeight(
		kSamplingParameterMinimumHeight);

	sampling_parameter_stack_->setSizePolicy(
		QSizePolicy::Preferred,
		QSizePolicy::Minimum);

	auto* simple_random_page =
		new QWidget(sampling_parameter_stack_);

	auto* simple_random_layout =
		new QFormLayout(simple_random_page);

	ConfigureSamplingFormLayout(
		simple_random_layout);

	sample_count_line_edit_ =
		new QLineEdit(simple_random_page);

	sample_count_line_edit_->setObjectName(
		"sample_count_line_edit");

	sample_count_line_edit_->setText(
		QStringLiteral("100"));

	sample_count_line_edit_->setPlaceholderText(
		tr("例如：100"));

	sample_count_line_edit_->setToolTip(
		tr("必须是 1～2147483647 之间的整数。"));

	simple_random_seed_line_edit_ =
		new QLineEdit(simple_random_page);

	simple_random_seed_line_edit_->setObjectName(
		"simple_random_seed_line_edit");

	simple_random_seed_line_edit_->setText(
		QStringLiteral("1"));

	simple_random_seed_line_edit_->setPlaceholderText(
		tr("例如：1"));

	simple_random_seed_line_edit_->setToolTip(
		tr("允许范围：0～4294967295。"
			"相同数据和相同种子应得到相同结果。"));

	QLabel* sample_count_error_label = nullptr;

	QWidget* const sample_count_field =
		CreateSamplingField(
			simple_random_page,
			sample_count_line_edit_,
			tr("个"),
			&sample_count_error_label);

	sampling_field_error_labels_.insert(
		sample_count_line_edit_,
		sample_count_error_label);

	AddSamplingFormRow(
		simple_random_layout,
		tr("样本数量："),
		sample_count_line_edit_,
		sample_count_field);

	QLabel* simple_seed_error_label = nullptr;

	QWidget* const simple_seed_field =
		CreateSamplingField(
			simple_random_page,
			simple_random_seed_line_edit_,
			QString(),
			&simple_seed_error_label);

	sampling_field_error_labels_.insert(
		simple_random_seed_line_edit_,
		simple_seed_error_label);

	AddSamplingFormRow(
		simple_random_layout,
		tr("随机种子："),
		simple_random_seed_line_edit_,
		simple_seed_field);

	sampling_parameter_stack_->addWidget(
		simple_random_page);

	auto* systematic_page =
		new QWidget(sampling_parameter_stack_);

	auto* systematic_layout =
		new QFormLayout(systematic_page);

	ConfigureSamplingFormLayout(
		systematic_layout);

	x_spacing_line_edit_ =
		new QLineEdit(systematic_page);

	x_spacing_line_edit_->setObjectName(
		"x_spacing_line_edit");

	x_spacing_line_edit_->setText(
		QStringLiteral("1000"));

	x_spacing_line_edit_->setPlaceholderText(
		tr("例如：1000"));

	x_spacing_line_edit_->setToolTip(
		tr("必须大于 0，单位与分类图坐标系一致。"));

	y_spacing_line_edit_ =
		new QLineEdit(systematic_page);

	y_spacing_line_edit_->setObjectName(
		"y_spacing_line_edit");

	y_spacing_line_edit_->setText(
		QStringLiteral("1000"));

	y_spacing_line_edit_->setPlaceholderText(
		tr("例如：1000"));

	y_spacing_line_edit_->setToolTip(
		tr("必须大于 0，单位与分类图坐标系一致。"));

	random_start_offset_check_box_ =
		new QCheckBox(
			tr("使用随机起点偏移"),
			systematic_page);

	random_start_offset_check_box_->setObjectName(
		"random_start_offset_check_box");

	random_start_offset_check_box_->setChecked(true);

	random_start_offset_check_box_->setToolTip(
		tr("选中后，系统根据随机种子分别生成 X/Y 起点偏移。"));

	systematic_seed_line_edit_ =
		new QLineEdit(systematic_page);

	systematic_seed_line_edit_->setObjectName(
		"systematic_seed_line_edit");

	systematic_seed_line_edit_->setText(
		QStringLiteral("1"));

	systematic_seed_line_edit_->setPlaceholderText(
		tr("例如：1"));

	systematic_seed_line_edit_->setToolTip(
		tr("允许范围：0～4294967295。"));

	QLabel* x_spacing_error_label = nullptr;

	QWidget* const x_spacing_field =
		CreateSamplingField(
			systematic_page,
			x_spacing_line_edit_,
			tr("坐标单位"),
			&x_spacing_error_label);

	sampling_field_error_labels_.insert(
		x_spacing_line_edit_,
		x_spacing_error_label);

	AddSamplingFormRow(
		systematic_layout,
		tr("X 间距："),
		x_spacing_line_edit_,
		x_spacing_field);

	QLabel* y_spacing_error_label = nullptr;

	QWidget* const y_spacing_field =
		CreateSamplingField(
			systematic_page,
			y_spacing_line_edit_,
			tr("坐标单位"),
			&y_spacing_error_label);

	sampling_field_error_labels_.insert(
		y_spacing_line_edit_,
		y_spacing_error_label);

	AddSamplingFormRow(
		systematic_layout,
		tr("Y 间距："),
		y_spacing_line_edit_,
		y_spacing_field);

	AddSamplingFormRow(
		systematic_layout,
		tr("起点偏移："),
		random_start_offset_check_box_,
		random_start_offset_check_box_);

	QLabel* systematic_seed_error_label = nullptr;

	QWidget* const systematic_seed_field =
		CreateSamplingField(
			systematic_page,
			systematic_seed_line_edit_,
			QString(),
			&systematic_seed_error_label);

	sampling_field_error_labels_.insert(
		systematic_seed_line_edit_,
		systematic_seed_error_label);

	AddSamplingFormRow(
		systematic_layout,
		tr("随机种子："),
		systematic_seed_line_edit_,
		systematic_seed_field);

	sampling_parameter_stack_->addWidget(
		systematic_page);

	sampling_parameter_stack_->addWidget(
		CreateStratifiedSamplingPage());

	sampling_parameter_stack_->addWidget(
		CreateClusterSamplingPage());

	parameters_layout->addWidget(
		sampling_parameter_stack_);

	auto* preview_group_box =
		new QGroupBox(
			tr("预览 / 计划"),
			content_widget);

	auto* preview_layout =
		new QVBoxLayout(preview_group_box);

	sampling_preview_stack_ =
		new QStackedWidget(preview_group_box);

	sampling_preview_stack_->setObjectName(
		"sampling_preview_stack");

	sampling_preview_stack_->setMinimumHeight(
		kSamplingPreviewMinimumHeight);

	sampling_preview_stack_->setSizePolicy(
		QSizePolicy::Preferred,
		QSizePolicy::Minimum);

	sampling_preview_stack_->addWidget(
		CreateSamplingPreviewMessagePage(
			sampling_preview_stack_,
			tr("简单随机抽样无需预读取计划。"
				"参数有效后可直接生成样本。")));

	sampling_preview_stack_->addWidget(
		CreateSamplingPreviewMessagePage(
			sampling_preview_stack_,
			tr("系统抽样无需预读取计划。"
				"参数有效后可直接生成样本。")));

	sampling_preview_stack_->addWidget(
		CreateStratifiedSamplingPreviewPage());

	sampling_preview_stack_->addWidget(
		CreateClusterSamplingPreviewPage());

	preview_layout->addWidget(
		sampling_preview_stack_);

	auto* summary_group_box =
		new QGroupBox(tr("参数摘要"), content_widget);

	auto* summary_layout =
		new QVBoxLayout(summary_group_box);

	sampling_summary_label_ =
		new QLabel(summary_group_box);

	sampling_summary_label_->setObjectName(
		"sampling_summary_label");

	sampling_summary_label_->setWordWrap(true);
	sampling_summary_label_->setTextInteractionFlags(
		Qt::TextSelectableByMouse);

	sampling_error_label_ =
		new QLabel(summary_group_box);

	sampling_error_label_->setObjectName(
		"sampling_error_label");

	sampling_error_label_->setWordWrap(true);

	summary_layout->addWidget(
		sampling_summary_label_);

	summary_layout->addWidget(
		sampling_error_label_);

	sampling_progress_bar_ =
		new QProgressBar(page);

	sampling_progress_bar_->setObjectName(
		"sampling_progress_bar");

	sampling_progress_bar_->setRange(0, 0);
	sampling_progress_bar_->setTextVisible(false);
	sampling_progress_bar_->setAccessibleName(
		tr("抽样任务进度"));
	sampling_progress_bar_->setFormat(
		tr("正在等待抽样接口返回……"));
	sampling_progress_bar_->setVisible(false);

	generate_samples_button_ =
		new QPushButton(tr("生成样本"), page);

	generate_samples_button_->setObjectName(
		"generate_samples_button");

	UiTheme::SetControlRole(
		generate_samples_button_,
		UiTheme::ControlRole::kPrimary);

	page_layout->addWidget(method_group_box);
	page_layout->addWidget(parameters_group_box);
	page_layout->addWidget(preview_group_box);
	page_layout->addWidget(summary_group_box);
	page_layout->addStretch(1);

	auto* action_widget = new QWidget(page);
	action_widget->setObjectName(
		"sampling_action_widget");

	auto* action_layout =
		new QVBoxLayout(action_widget);

	action_layout->setContentsMargins(
		16, 8, 16, 16);
	action_layout->setSpacing(8);

	action_layout->addWidget(
		sampling_progress_bar_);

	action_layout->addWidget(
		generate_samples_button_,
		0,
		Qt::AlignRight);

	outer_layout->addWidget(action_widget);

	sampling_design_page_index_ =
		task_tab_widget_->addTab(
			page,
			tr("抽样设计"));

	connect(
		sampling_method_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int index) {
			sampling_parameter_stack_->setCurrentIndex(
				index);

			sampling_preview_stack_->setCurrentIndex(
				index);

			HandleSamplingControlsChanged();
		});

	const auto connect_line_edit =
		[this](QLineEdit* line_edit) {
		connect(
			line_edit,
			&QLineEdit::textChanged,
			this,
			[this](const QString&) {
				HandleSamplingControlsChanged();
			});
		};

	connect_line_edit(sample_count_line_edit_);
	connect_line_edit(simple_random_seed_line_edit_);
	connect_line_edit(x_spacing_line_edit_);
	connect_line_edit(y_spacing_line_edit_);
	connect_line_edit(systematic_seed_line_edit_);

	connect(
		random_start_offset_check_box_,
		&QCheckBox::toggled,
		this,
		[this](bool) {
			HandleSamplingControlsChanged();
		});

	connect(
		generate_samples_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleGenerateSamples);

	QWidget::setTabOrder(
		sampling_method_combo_box_,
		sample_count_line_edit_);

	QWidget::setTabOrder(
		sample_count_line_edit_,
		simple_random_seed_line_edit_);

	QWidget::setTabOrder(
		simple_random_seed_line_edit_,
		x_spacing_line_edit_);

	QWidget::setTabOrder(
		x_spacing_line_edit_,
		y_spacing_line_edit_);

	QWidget::setTabOrder(
		y_spacing_line_edit_,
		random_start_offset_check_box_);

	QWidget::setTabOrder(
		random_start_offset_check_box_,
		systematic_seed_line_edit_);

	QWidget::setTabOrder(
		systematic_seed_line_edit_,
		stratification_source_combo_box_);

	QWidget::setTabOrder(
		stratification_source_combo_box_,
		stratified_sample_count_line_edit_);

	QWidget::setTabOrder(
		stratified_sample_count_line_edit_,
		allocation_method_combo_box_);

	QWidget::setTabOrder(
		allocation_method_combo_box_,
		stratification_layer_path_line_edit_);

	QWidget::setTabOrder(
		stratification_layer_path_line_edit_,
		browse_stratification_layer_button_);

	QWidget::setTabOrder(
		browse_stratification_layer_button_,
		stratification_field_combo_box_);

	QWidget::setTabOrder(
		stratification_field_combo_box_,
		refresh_stratum_plan_button_);

	QWidget::setTabOrder(
		refresh_stratum_plan_button_,
		stratum_plan_table_widget_);

	QWidget::setTabOrder(
		stratum_plan_table_widget_,
		cluster_layer_path_line_edit_);

	QWidget::setTabOrder(
		cluster_layer_path_line_edit_,
		browse_cluster_layer_button_);

	QWidget::setTabOrder(
		browse_cluster_layer_button_,
		cluster_id_field_combo_box_);

	QWidget::setTabOrder(
		cluster_id_field_combo_box_,
		cluster_count_line_edit_);

	QWidget::setTabOrder(
		cluster_count_line_edit_,
		samples_per_cluster_line_edit_);

	QWidget::setTabOrder(
		samples_per_cluster_line_edit_,
		refresh_cluster_info_button_);

	QWidget::setTabOrder(
		refresh_cluster_info_button_,
		generate_samples_button_);

	RestoreSamplingDesignControls(
		task_state_.sampling_design);
}

QWidget* RemoteSamplingValidator::
CreateStratifiedSamplingPage() {
	auto* page =
		new QWidget(sampling_parameter_stack_);

	page->setObjectName(
		"stratified_sampling_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(0, 0, 0, 0);
	page_layout->setSpacing(12);

	auto* basic_group_box =
		new QGroupBox(
			tr("基础参数"),
			page);

	auto* basic_layout =
		new QFormLayout(basic_group_box);

	ConfigureSamplingFormLayout(
		basic_layout);

	stratification_source_combo_box_ =
		new QComboBox(basic_group_box);

	stratification_source_combo_box_->setObjectName(
		"stratification_source_combo_box");

	stratification_source_combo_box_->addItem(
		tr("按分类图类别分层"),
		static_cast<int>(
			sampling::StratificationSource::
			kClassificationMap));

	stratification_source_combo_box_->addItem(
		tr("按外部分层图层"),
		static_cast<int>(
			sampling::StratificationSource::
			kExternalLayer));

	stratified_sample_count_line_edit_ =
		new QLineEdit(basic_group_box);

	stratified_sample_count_line_edit_->
		setObjectName(
			"stratified_sample_count_line_edit");

	stratified_sample_count_line_edit_->setText(
		QStringLiteral("100"));

	stratified_sample_count_line_edit_->
		setPlaceholderText(
			tr("例如：100"));

	allocation_method_combo_box_ =
		new QComboBox(basic_group_box);

	allocation_method_combo_box_->setObjectName(
		"allocation_method_combo_box");

	allocation_method_combo_box_->addItem(
		tr("等比例分配"),
		static_cast<int>(
			sampling::AllocationMethod::
			kProportional));

	allocation_method_combo_box_->addItem(
		tr("等额分配"),
		static_cast<int>(
			sampling::AllocationMethod::kEqual));

	AddSamplingFormRow(
		basic_layout,
		tr("分层来源："),
		stratification_source_combo_box_,
		stratification_source_combo_box_);

	QLabel* sample_count_error_label = nullptr;

	QWidget* const sample_count_field =
		CreateSamplingField(
			basic_group_box,
			stratified_sample_count_line_edit_,
			tr("个"),
			&sample_count_error_label);

	sampling_field_error_labels_.insert(
		stratified_sample_count_line_edit_,
		sample_count_error_label);

	AddSamplingFormRow(
		basic_layout,
		tr("总样本数量："),
		stratified_sample_count_line_edit_,
		sample_count_field);

	AddSamplingFormRow(
		basic_layout,
		tr("分配方式："),
		allocation_method_combo_box_,
		allocation_method_combo_box_);

	auto* external_group_box =
		new QGroupBox(
			tr("外部分层图层"),
			page);

	external_stratification_widget_ =
		external_group_box;

	auto* external_layout =
		new QFormLayout(external_group_box);

	ConfigureSamplingFormLayout(
		external_layout);

	auto* path_widget =
		new QWidget(external_group_box);

	auto* path_layout =
		new QHBoxLayout(path_widget);

	path_layout->setContentsMargins(0, 0, 0, 0);
	path_layout->setSpacing(8);

	stratification_layer_path_line_edit_ =
		new ElidedPathLineEdit(path_widget);

	stratification_layer_path_line_edit_->
		setObjectName(
			"stratification_layer_path_line_edit");

	stratification_layer_path_line_edit_->
		setPlaceholderText(
			tr("请选择外部分层矢量图层"));

	stratification_layer_path_line_edit_->
		setAccessibleName(
			tr("外部分层图层路径"));

	browse_stratification_layer_button_ =
		new QPushButton(
			tr("浏览……"),
			path_widget);

	browse_stratification_layer_button_->
		setObjectName(
			"browse_stratification_layer_button");

	UiTheme::SetControlRole(
		browse_stratification_layer_button_,
		UiTheme::ControlRole::kSecondary);

	path_layout->addWidget(
		stratification_layer_path_line_edit_,
		1);

	path_layout->addWidget(
		browse_stratification_layer_button_);

	QLabel* path_error_label = nullptr;

	QWidget* const path_field =
		CreateSamplingField(
			external_group_box,
			path_widget,
			QString(),
			&path_error_label);

	sampling_field_error_labels_.insert(
		stratification_layer_path_line_edit_,
		path_error_label);

	stratification_field_combo_box_ =
		new QComboBox(external_group_box);

	stratification_field_combo_box_->setObjectName(
		"stratification_field_combo_box");

	stratification_field_combo_box_->setToolTip(
		tr("字段列表从所选矢量图层的元数据中读取。"));

	QLabel* field_error_label = nullptr;

	QWidget* const field_widget =
		CreateSamplingField(
			external_group_box,
			stratification_field_combo_box_,
			QString(),
			&field_error_label);

	sampling_field_error_labels_.insert(
		stratification_field_combo_box_,
		field_error_label);

	AddSamplingFormRow(
		external_layout,
		tr("图层路径："),
		stratification_layer_path_line_edit_,
		path_field);

	AddSamplingFormRow(
		external_layout,
		tr("分层字段："),
		stratification_field_combo_box_,
		field_widget);

	page_layout->addWidget(basic_group_box);
	page_layout->addWidget(external_group_box);
	page_layout->addStretch(1);

	external_stratification_widget_->setVisible(
		false);

	connect(
		stratification_source_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			const auto source =
				static_cast<
				sampling::StratificationSource>(
					stratification_source_combo_box_->
					currentData().toInt());

			external_stratification_widget_->
				setVisible(
					source ==
					sampling::StratificationSource::
					kExternalLayer);

			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	connect(
		browse_stratification_layer_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleBrowseStratificationLayer);

	connect(
		stratification_field_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	connect(
		allocation_method_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	connect(
		stratified_sample_count_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			InvalidateStratumPlan();
			HandleSamplingControlsChanged();
		});

	return page;
}

QWidget* RemoteSamplingValidator::
CreateClusterSamplingPage() {
	auto* page =
		new QWidget(sampling_parameter_stack_);

	page->setObjectName(
		"cluster_sampling_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(0, 0, 0, 0);
	page_layout->setSpacing(12);

	auto* definition_group_box =
		new QGroupBox(
			tr("群定义"),
			page);

	auto* definition_layout =
		new QFormLayout(
			definition_group_box);

	ConfigureSamplingFormLayout(
		definition_layout);

	auto* path_widget =
		new QWidget(definition_group_box);

	auto* path_layout =
		new QHBoxLayout(path_widget);

	path_layout->setContentsMargins(0, 0, 0, 0);
	path_layout->setSpacing(8);

	cluster_layer_path_line_edit_ =
		new ElidedPathLineEdit(path_widget);

	cluster_layer_path_line_edit_->setObjectName(
		"cluster_layer_path_line_edit");

	cluster_layer_path_line_edit_->
		setPlaceholderText(
			tr("请选择群单元矢量图层"));

	cluster_layer_path_line_edit_->
		setAccessibleName(
			tr("群单元图层路径"));

	browse_cluster_layer_button_ =
		new QPushButton(
			tr("浏览……"),
			path_widget);

	browse_cluster_layer_button_->setObjectName(
		"browse_cluster_layer_button");

	UiTheme::SetControlRole(
		browse_cluster_layer_button_,
		UiTheme::ControlRole::kSecondary);

	path_layout->addWidget(
		cluster_layer_path_line_edit_,
		1);

	path_layout->addWidget(
		browse_cluster_layer_button_);

	QLabel* path_error_label = nullptr;

	QWidget* const path_field =
		CreateSamplingField(
			definition_group_box,
			path_widget,
			QString(),
			&path_error_label);

	sampling_field_error_labels_.insert(
		cluster_layer_path_line_edit_,
		path_error_label);

	cluster_id_field_combo_box_ =
		new QComboBox(definition_group_box);

	cluster_id_field_combo_box_->setObjectName(
		"cluster_id_field_combo_box");

	QLabel* id_field_error_label = nullptr;

	QWidget* const id_field =
		CreateSamplingField(
			definition_group_box,
			cluster_id_field_combo_box_,
			QString(),
			&id_field_error_label);

	sampling_field_error_labels_.insert(
		cluster_id_field_combo_box_,
		id_field_error_label);

	AddSamplingFormRow(
		definition_layout,
		tr("群单元图层："),
		cluster_layer_path_line_edit_,
		path_field);

	AddSamplingFormRow(
		definition_layout,
		tr("群编号字段："),
		cluster_id_field_combo_box_,
		id_field);

	auto* scale_group_box =
		new QGroupBox(
			tr("抽样规模"),
			page);

	auto* scale_layout =
		new QFormLayout(scale_group_box);

	ConfigureSamplingFormLayout(
		scale_layout);

	cluster_count_line_edit_ =
		new QLineEdit(scale_group_box);

	cluster_count_line_edit_->setObjectName(
		"cluster_count_line_edit");

	cluster_count_line_edit_->setText(
		QStringLiteral("1"));

	cluster_count_line_edit_->setPlaceholderText(
		tr("例如：5"));

	QLabel* cluster_count_error_label = nullptr;

	QWidget* const cluster_count_field =
		CreateSamplingField(
			scale_group_box,
			cluster_count_line_edit_,
			tr("群"),
			&cluster_count_error_label);

	sampling_field_error_labels_.insert(
		cluster_count_line_edit_,
		cluster_count_error_label);

	samples_per_cluster_line_edit_ =
		new QLineEdit(scale_group_box);

	samples_per_cluster_line_edit_->setObjectName(
		"samples_per_cluster_line_edit");

	samples_per_cluster_line_edit_->setText(
		QStringLiteral("10"));

	samples_per_cluster_line_edit_->
		setPlaceholderText(
			tr("例如：10"));

	QLabel* samples_per_cluster_error_label =
		nullptr;

	QWidget* const samples_per_cluster_field =
		CreateSamplingField(
			scale_group_box,
			samples_per_cluster_line_edit_,
			tr("个/群"),
			&samples_per_cluster_error_label);

	sampling_field_error_labels_.insert(
		samples_per_cluster_line_edit_,
		samples_per_cluster_error_label);

	AddSamplingFormRow(
		scale_layout,
		tr("抽取群数量："),
		cluster_count_line_edit_,
		cluster_count_field);

	AddSamplingFormRow(
		scale_layout,
		tr("每群样本数："),
		samples_per_cluster_line_edit_,
		samples_per_cluster_field);

	page_layout->addWidget(definition_group_box);
	page_layout->addWidget(scale_group_box);
	page_layout->addStretch(1);

	connect(
		browse_cluster_layer_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleBrowseClusterLayer);

	connect(
		cluster_id_field_combo_box_,
		QOverload<int>::of(
			&QComboBox::currentIndexChanged),
		this,
		[this](int) {
			InvalidateClusterInfo();
			HandleSamplingControlsChanged();
		});

	connect(
		cluster_count_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			HandleSamplingControlsChanged();
		});

	connect(
		samples_per_cluster_line_edit_,
		&QLineEdit::textChanged,
		this,
		[this](const QString&) {
			HandleSamplingControlsChanged();
		});

	return page;
}

QWidget* RemoteSamplingValidator::
CreateStratifiedSamplingPreviewPage() {
	auto* page =
		new QWidget(sampling_preview_stack_);

	page->setObjectName(
		"stratified_sampling_preview_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(0, 0, 0, 0);
	page_layout->setSpacing(8);

	auto* status_layout =
		new QHBoxLayout();

	stratum_plan_status_label_ =
		new QLabel(
			tr("[需刷新] 尚未读取分层计划。"),
			page);

	stratum_plan_status_label_->setObjectName(
		"stratum_plan_status_label");

	stratum_plan_status_label_->setWordWrap(true);

	refresh_stratum_plan_button_ =
		new QPushButton(
			tr("刷新分层计划"),
			page);

	refresh_stratum_plan_button_->setObjectName(
		"refresh_stratum_plan_button");

	UiTheme::SetControlRole(
		refresh_stratum_plan_button_,
		UiTheme::ControlRole::kSecondary);

	auto* refresh_error_label =
		new QLabel(page);

	refresh_error_label->setWordWrap(true);
	refresh_error_label->setVisible(false);

	UiTheme::SetTextRole(
		refresh_error_label,
		UiTheme::TextRole::kCaption);

	sampling_field_error_labels_.insert(
		refresh_stratum_plan_button_,
		refresh_error_label);

	status_layout->addWidget(
		stratum_plan_status_label_,
		1);

	status_layout->addWidget(
		refresh_stratum_plan_button_);

	stratum_plan_table_widget_ =
		new QTableWidget(page);

	stratum_plan_table_widget_->setObjectName(
		"stratum_plan_table_widget");

	stratum_plan_table_widget_->setColumnCount(3);

	stratum_plan_table_widget_->
		setHorizontalHeaderLabels(
			QStringList()
			<< tr("分层编号")
			<< tr("统计量")
			<< tr("计划样本数"));

	stratum_plan_table_widget_->setEditTriggers(
		QAbstractItemView::NoEditTriggers);

	stratum_plan_table_widget_->
		setSelectionBehavior(
			QAbstractItemView::SelectRows);

	stratum_plan_table_widget_->
		setSelectionMode(
			QAbstractItemView::SingleSelection);
	stratum_plan_table_widget_->
		setTabKeyNavigation(false);

	stratum_plan_table_widget_->
		setFocusPolicy(Qt::StrongFocus);
	stratum_plan_table_widget_->
		setAlternatingRowColors(true);

	stratum_plan_table_widget_->
		verticalHeader()->setVisible(false);

	stratum_plan_table_widget_->
		horizontalHeader()->
		setSectionResizeMode(
			QHeaderView::Stretch);

	stratum_plan_table_widget_->
		horizontalHeaderItem(1)->
		setTextAlignment(
			Qt::AlignRight |
			Qt::AlignVCenter);

	stratum_plan_table_widget_->
		horizontalHeaderItem(2)->
		setTextAlignment(
			Qt::AlignRight |
			Qt::AlignVCenter);

	stratum_plan_table_widget_->setMinimumHeight(
		160);

	page_layout->addLayout(status_layout);

	page_layout->addWidget(
		refresh_error_label);

	page_layout->addWidget(
		stratum_plan_table_widget_,
		1);

	UiTheme::SetFeedbackState(
		stratum_plan_status_label_,
		UiTheme::FeedbackState::kStale);

	connect(
		refresh_stratum_plan_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRefreshStratumPlan);

	return page;
}

QWidget* RemoteSamplingValidator::
CreateClusterSamplingPreviewPage() {
	auto* page =
		new QWidget(sampling_preview_stack_);

	page->setObjectName(
		"cluster_sampling_preview_page");

	auto* page_layout =
		new QVBoxLayout(page);

	page_layout->setContentsMargins(0, 0, 0, 0);
	page_layout->setSpacing(8);

	auto* status_layout =
		new QHBoxLayout();

	available_cluster_count_label_ =
		new QLabel(
			tr("[需刷新] 可用群数量尚未读取。"),
			page);

	available_cluster_count_label_->setObjectName(
		"available_cluster_count_label");

	available_cluster_count_label_->setWordWrap(
		true);

	refresh_cluster_info_button_ =
		new QPushButton(
			tr("刷新聚类信息"),
			page);

	refresh_cluster_info_button_->setObjectName(
		"refresh_cluster_info_button");

	UiTheme::SetControlRole(
		refresh_cluster_info_button_,
		UiTheme::ControlRole::kSecondary);

	auto* refresh_error_label =
		new QLabel(page);

	refresh_error_label->setWordWrap(true);
	refresh_error_label->setVisible(false);

	UiTheme::SetTextRole(
		refresh_error_label,
		UiTheme::TextRole::kCaption);

	sampling_field_error_labels_.insert(
		refresh_cluster_info_button_,
		refresh_error_label);

	status_layout->addWidget(
		available_cluster_count_label_,
		1);

	status_layout->addWidget(
		refresh_cluster_info_button_);

	page_layout->addLayout(status_layout);

	page_layout->addWidget(
		refresh_error_label);

	page_layout->addStretch(1);

	UiTheme::SetFeedbackState(
		available_cluster_count_label_,
		UiTheme::FeedbackState::kStale);

	connect(
		refresh_cluster_info_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRefreshClusterInfo);

	return page;
}

void RemoteSamplingValidator::
HandleSamplingControlsChanged() {
	if (is_restoring_sampling_controls_) {
		return;
	}

	CaptureSamplingDesignState();
	MarkDirty();
	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
CaptureSamplingDesignState() {
	if (sampling_method_combo_box_ == nullptr) {
		return;
	}

	SamplingDesignState& state =
		task_state_.sampling_design;

	state.method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	state.simple_random_sample_count =
		sample_count_line_edit_->text();

	state.simple_random_seed =
		simple_random_seed_line_edit_->text();

	state.systematic_x_spacing =
		x_spacing_line_edit_->text();

	state.systematic_y_spacing =
		y_spacing_line_edit_->text();

	state.systematic_random_start =
		random_start_offset_check_box_->isChecked();

	state.systematic_seed =
		systematic_seed_line_edit_->text();

	state.stratification_source =
		static_cast<
		sampling::StratificationSource>(
			stratification_source_combo_box_->
			currentData().toInt());

	state.stratification_layer_path =
		stratification_layer_path_line_edit_->text();

	state.stratification_field =
		stratification_field_combo_box_->
		currentText().trimmed();

	state.allocation_method =
		static_cast<sampling::AllocationMethod>(
			allocation_method_combo_box_->
			currentData().toInt());

	state.stratified_sample_count =
		stratified_sample_count_line_edit_->text();

	state.cluster_layer_path =
		cluster_layer_path_line_edit_->text();

	state.cluster_id_field =
		cluster_id_field_combo_box_->
		currentText().trimmed();

	state.cluster_count =
		cluster_count_line_edit_->text();

	state.samples_per_cluster =
		samples_per_cluster_line_edit_->text();
}

void RemoteSamplingValidator::
RestoreSamplingDesignControls(
	const SamplingDesignState& state) {
	if (sampling_method_combo_box_ == nullptr) {
		return;
	}

	is_restoring_sampling_controls_ = true;

	const int method_index =
		sampling_method_combo_box_->findData(
			static_cast<int>(state.method));

	sampling_method_combo_box_->setCurrentIndex(
		method_index >= 0 ? method_index : 0);

	sample_count_line_edit_->setText(
		state.simple_random_sample_count);

	simple_random_seed_line_edit_->setText(
		state.simple_random_seed);

	x_spacing_line_edit_->setText(
		state.systematic_x_spacing);

	y_spacing_line_edit_->setText(
		state.systematic_y_spacing);

	random_start_offset_check_box_->setChecked(
		state.systematic_random_start);

	systematic_seed_line_edit_->setText(
		state.systematic_seed);

	const int source_index =
		stratification_source_combo_box_->findData(
			static_cast<int>(
				state.stratification_source));

	stratification_source_combo_box_->
		setCurrentIndex(
			source_index >= 0 ? source_index : 0);

	stratification_layer_path_line_edit_->setText(
		state.stratification_layer_path);

	PopulateFieldComboBox(
		stratification_field_combo_box_,
		QStringList(),
		state.stratification_field);

	const int allocation_index =
		allocation_method_combo_box_->findData(
			static_cast<int>(
				state.allocation_method));

	allocation_method_combo_box_->setCurrentIndex(
		allocation_index >= 0
		? allocation_index
		: 0);

	stratified_sample_count_line_edit_->setText(
		state.stratified_sample_count);

	cluster_layer_path_line_edit_->setText(
		state.cluster_layer_path);

	PopulateFieldComboBox(
		cluster_id_field_combo_box_,
		QStringList(),
		state.cluster_id_field);

	cluster_count_line_edit_->setText(
		state.cluster_count);

	samples_per_cluster_line_edit_->setText(
		state.samples_per_cluster);

	sampling_parameter_stack_->setCurrentIndex(
		sampling_method_combo_box_->
		currentIndex());

	sampling_preview_stack_->setCurrentIndex(
		sampling_method_combo_box_->
		currentIndex());

	external_stratification_widget_->setVisible(
		state.stratification_source ==
		sampling::StratificationSource::
		kExternalLayer);

	is_restoring_sampling_controls_ = false;

	InvalidateStratumPlan();
	InvalidateClusterInfo();
	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
PopulateFieldComboBox(
	QComboBox* combo_box,
	const QStringList& fields,
	const QString& preferred_field) {
	if (combo_box == nullptr) {
		return;
	}

	QSignalBlocker blocker(combo_box);

	combo_box->clear();
	combo_box->addItems(fields);

	const QString saved_field =
		preferred_field.trimmed();

	if (!saved_field.isEmpty() &&
		combo_box->findText(saved_field) < 0) {
		combo_box->addItem(saved_field);
	}

	const int preferred_index =
		combo_box->findText(saved_field);

	if (preferred_index >= 0) {
		combo_box->setCurrentIndex(
			preferred_index);
	}
	else {
		combo_box->setCurrentIndex(-1);
	}
}

void RemoteSamplingValidator::
InvalidateStratumPlan() {
	stratum_plan_valid_ = false;
	stratum_plan_.clear();

	if (stratum_plan_table_widget_ != nullptr) {
		stratum_plan_table_widget_->clearContents();
		stratum_plan_table_widget_->setRowCount(0);
	}

	if (stratum_plan_status_label_ != nullptr) {
		stratum_plan_status_label_->setText(
			tr("[需刷新] 参数已变化，"
				"请重新刷新分层计划。"));

		UiTheme::SetFeedbackState(
			stratum_plan_status_label_,
			UiTheme::FeedbackState::kStale);
	}
}

void RemoteSamplingValidator::
InvalidateClusterInfo() {
	cluster_info_valid_ = false;
	available_cluster_count_ = -1;

	if (available_cluster_count_label_ != nullptr) {
		available_cluster_count_label_->setText(
			tr("[需刷新] 参数已变化，"
				"请重新刷新聚类信息。"));

		UiTheme::SetFeedbackState(
			available_cluster_count_label_,
			UiTheme::FeedbackState::kStale);
	}
}

void RemoteSamplingValidator::
HandleBrowseStratificationLayer() {
	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择外部分层图层"),
			QString(),
			tr("矢量文件 "
				"(*.shp *.geojson *.json *.gpkg);;"
				"所有文件 (*.*)"));

	if (file_path.isEmpty()) {
		return;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	stratification_layer_path_line_edit_->
		setText(absolute_path);

	InvalidateStratumPlan();

	QStringList fields;

	const sampling::OperationResult result =
		RequestVectorFieldsFromStudentB(
			absolute_path,
			&fields);

	if (!result.ok) {
		PopulateFieldComboBox(
			stratification_field_combo_box_,
			QStringList(),
			QString());

		AppendLog(
			tr("[分层统计][错误] 读取字段失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		HandleSamplingControlsChanged();

		QLabel* const path_error_label =
			sampling_field_error_labels_.value(
				stratification_layer_path_line_edit_);

		if (path_error_label != nullptr) {
			path_error_label->setText(
				tr("[读取失败] %1 "
					"请确认图层文件可读取且包含属性字段，"
					"然后重新选择。")
				.arg(result.message));

			path_error_label->setVisible(true);

			UiTheme::SetFeedbackState(
				path_error_label,
				UiTheme::FeedbackState::kError);

			UiTheme::SetFeedbackState(
				stratification_layer_path_line_edit_,
				UiTheme::FeedbackState::kError);
		}

		browse_stratification_layer_button_->
			setFocus(Qt::OtherFocusReason);

		statusBar()->showMessage(
			tr("分层图层字段读取失败"),
			5000);

		return;
	}

	const QString preferred_field =
		task_state_.sampling_design
		.stratification_field;

	PopulateFieldComboBox(
		stratification_field_combo_box_,
		fields,
		fields.contains(preferred_field)
		? preferred_field
		: QString());

	HandleSamplingControlsChanged();
}

void RemoteSamplingValidator::
HandleBrowseClusterLayer() {
	const QString file_path =
		QFileDialog::getOpenFileName(
			this,
			tr("选择群单元图层"),
			QString(),
			tr("矢量文件 "
				"(*.shp *.geojson *.json *.gpkg);;"
				"所有文件 (*.*)"));

	if (file_path.isEmpty()) {
		return;
	}

	const QString absolute_path =
		QFileInfo(file_path)
		.absoluteFilePath();

	cluster_layer_path_line_edit_->
		setText(absolute_path);

	InvalidateClusterInfo();

	QStringList fields;

	const sampling::OperationResult result =
		RequestVectorFieldsFromStudentB(
			absolute_path,
			&fields);

	if (!result.ok) {
		PopulateFieldComboBox(
			cluster_id_field_combo_box_,
			QStringList(),
			QString());

		AppendLog(
			tr("[整群统计][错误] 读取字段失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		HandleSamplingControlsChanged();

		QLabel* const path_error_label =
			sampling_field_error_labels_.value(
				cluster_layer_path_line_edit_);

		if (path_error_label != nullptr) {
			path_error_label->setText(
				tr("[读取失败] %1 "
					"请确认群单元图层可读取且包含群编号字段，"
					"然后重新选择。")
				.arg(result.message));

			path_error_label->setVisible(true);

			UiTheme::SetFeedbackState(
				path_error_label,
				UiTheme::FeedbackState::kError);

			UiTheme::SetFeedbackState(
				cluster_layer_path_line_edit_,
				UiTheme::FeedbackState::kError);
		}

		browse_cluster_layer_button_->
			setFocus(Qt::OtherFocusReason);

		statusBar()->showMessage(
			tr("群编号字段读取失败"),
			5000);

		return;
	}

	const QString preferred_field =
		task_state_.sampling_design
		.cluster_id_field;

	PopulateFieldComboBox(
		cluster_id_field_combo_box_,
		fields,
		fields.contains(preferred_field)
		? preferred_field
		: QString());

	HandleSamplingControlsChanged();
}
void RemoteSamplingValidator::
HandleRefreshStratumPlan() {
	if (is_sampling_busy_ || is_batch_running_) return;
	sampling::SamplingParameters parameters;
	QStringList errors;
	QHash<QWidget*, QStringList> field_errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false,
		true,
		&field_errors)) {
		ApplySamplingFieldErrors(field_errors);

		sampling_error_label_->setText(
			tr("[参数无效] 请修正：\n• %1")
			.arg(errors.join(
				QStringLiteral("\n• "))));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kError);

		FocusFirstInvalidSamplingField(
			field_errors);

		AppendLog(
			tr("[分层统计][参数错误] %1")
			.arg(errors.join(
				QStringLiteral("；"))));

		statusBar()->showMessage(
			tr("无法读取分层统计，请修正参数"),
			5000);

		return;
	}

	// 新一次读取开始前，旧计划立即失效。
	// 如果后台读取失败，不能继续使用旧计划生成。
	InvalidateStratumPlan();
	RefreshSamplingDesign();

	const QString raster_file_path =
		raster_reader_->info().file_path;
	const QString roi_file_path =
		vector_reader_->info().file_path;
	const QString target_projection_wkt =
		raster_reader_->info().projection_wkt;
	const sampling::SamplingParameters snapshot =
		parameters;

	const quint64 generation = ++sampling_generation_;

	stratum_plan_status_label_->setText(
		tr("[刷新中] 正在后台读取分层统计和计划……"));

	UiTheme::SetFeedbackState(
		stratum_plan_status_label_,
		UiTheme::FeedbackState::kWarning);

	SetSamplingBusy(
		true,
		tr("正在刷新分层计划……"));

	RunSamplingJob(this,
		[this, generation, raster_file_path,
			roi_file_path, target_projection_wkt,
			snapshot]() {
			sampling::RasterReader raster_reader;
			sampling::VectorReader roi_reader;

			bool ok = false;
			QString message;
			QVector<sampling::StratumPlanRow> plan;

			sampling::OperationResult result =
				raster_reader.Open(raster_file_path);
			if (result.ok) {
				result = roi_reader.OpenRoi(
					roi_file_path,
					target_projection_wkt);
			}
			if (result.ok) {
				result = sampling::SamplingFactory::BuildStratumPlan(
					&raster_reader,
					&roi_reader,
					snapshot,
					&plan);
			}

			ok = result.ok;
			message = result.message;

			return [this, generation, ok, message, plan]() {
				ApplyStratumPlanRefreshResult(
					generation,
					ok,
					message,
					plan);
			};
		});
}

void RemoteSamplingValidator::
ApplyStratumPlanRefreshResult(
	quint64 generation,
	bool ok,
	const QString& message,
	const QVector<sampling::StratumPlanRow>& plan) {
	if (!is_sampling_busy_ || generation != sampling_generation_) {
		return;
	}

	SetSamplingBusy(false);
	if (!raster_reader_ || !raster_reader_->IsOpen() ||
		!vector_reader_ || !vector_reader_->IsOpen()) {
		return;
	}

	if (!ok) {
		stratum_plan_status_label_->setText(
			tr("[刷新失败] %1 "
				"请检查分层来源、分层字段和样本数量后重试。")
			.arg(message));

		UiTheme::SetFeedbackState(
			stratum_plan_status_label_,
			UiTheme::FeedbackState::kError);

		AppendLog(
			tr("[分层统计][错误] %1")
			.arg(message));

		statusBar()->showMessage(
			tr("分层计划刷新失败"),
			5000);

		return;
	}

	stratum_plan_ = plan;
	stratum_plan_valid_ = true;

	stratum_plan_table_widget_->clearContents();
	stratum_plan_table_widget_->setRowCount(
		stratum_plan_.size());

	for (int row = 0;
		row < stratum_plan_.size();
		++row) {
		const sampling::StratumPlanRow&
			plan_row = stratum_plan_.at(row);

		stratum_plan_table_widget_->setItem(
			row,
			0,
			new QTableWidgetItem(
				plan_row.stratum_id));

		auto* statistic_item =
			new QTableWidgetItem(
				plan_row.statistic);

		statistic_item->setTextAlignment(
			Qt::AlignRight |
			Qt::AlignVCenter);

		stratum_plan_table_widget_->setItem(
			row,
			1,
			statistic_item);

		auto* sample_count_item =
			new QTableWidgetItem(
				QString::number(
					plan_row.planned_sample_count));

		sample_count_item->setTextAlignment(
			Qt::AlignRight |
			Qt::AlignVCenter);

		stratum_plan_table_widget_->setItem(
			row,
			2,
			sample_count_item);
	}

	stratum_plan_status_label_->setText(
		tr("[已就绪] 已读取 %1 个分层；"
			"计划数据来自当前图层与参数。")
		.arg(stratum_plan_.size()));

	UiTheme::SetFeedbackState(
		stratum_plan_status_label_,
		UiTheme::FeedbackState::kSuccess);

	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
HandleRefreshClusterInfo() {
	if (is_sampling_busy_ || is_batch_running_) return;
	sampling::SamplingParameters parameters;
	QStringList errors;
	QHash<QWidget*, QStringList> field_errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false,
		true,
		&field_errors)) {
		ApplySamplingFieldErrors(field_errors);

		sampling_error_label_->setText(
			tr("[参数无效] 请修正：\n• %1")
			.arg(errors.join(
				QStringLiteral("\n• "))));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kError);

		FocusFirstInvalidSamplingField(
			field_errors);

		AppendLog(
			tr("[整群统计][参数错误] %1")
			.arg(errors.join(
				QStringLiteral("；"))));

		statusBar()->showMessage(
			tr("无法读取可用群数量，请修正参数"),
			5000);

		return;
	}

	// 新一次读取开始前，旧群数量立即失效。
	InvalidateClusterInfo();

	const QString cluster_file_path =
		parameters.cluster_layer_path;
	const QString cluster_id_field =
		parameters.cluster_id_field;
	const QString target_projection_wkt =
		raster_reader_->info().projection_wkt;
	const QString roi_file_path =
		vector_reader_->info().file_path;

	const quint64 generation = ++sampling_generation_;

	available_cluster_count_label_->setText(
		tr("[刷新中] 正在后台读取可用群数量……"));

	UiTheme::SetFeedbackState(
		available_cluster_count_label_,
		UiTheme::FeedbackState::kWarning);

	SetSamplingBusy(
		true,
		tr("正在刷新聚类信息……"));

	RunSamplingJob(this,
		[this, generation, cluster_file_path,
			cluster_id_field, target_projection_wkt,
			roi_file_path]() {
			sampling::VectorReader roi_reader;

			bool ok = false;
			QString message;
			int available_count = -1;

			sampling::OperationResult result =
				roi_reader.OpenRoi(
					roi_file_path,
					target_projection_wkt);
			if (result.ok) {
				result = sampling::SamplingFactory::CountAvailableClusters(
					cluster_file_path,
					cluster_id_field,
					target_projection_wkt,
					&roi_reader,
					&available_count);
			}

			ok = result.ok;
			message = result.message;

			return [this, generation, ok, message,
				available_count]() {
				ApplyClusterInfoRefreshResult(
					generation,
					ok,
					message,
					available_count);
			};
		});
}

void RemoteSamplingValidator::
ApplyClusterInfoRefreshResult(
	quint64 generation,
	bool ok,
	const QString& message,
	int available_count) {
	if (!is_sampling_busy_ || generation != sampling_generation_) {
		return;
	}

	SetSamplingBusy(false);
	if (!raster_reader_ || !raster_reader_->IsOpen() ||
		!vector_reader_ || !vector_reader_->IsOpen()) {
		return;
	}

	if (!ok) {
		available_cluster_count_label_->setText(
			tr("[刷新失败] %1 "
				"请检查群单元图层和群编号字段后重试。")
			.arg(message));

		UiTheme::SetFeedbackState(
			available_cluster_count_label_,
			UiTheme::FeedbackState::kError);

		AppendLog(
			tr("[整群统计][错误] %1")
			.arg(message));

		statusBar()->showMessage(
			tr("可用群数量读取失败"),
			5000);

		return;
	}

	if (available_count < 0) {
		const QString invalid_count_message =
			tr("聚类信息接口返回了无效的可用群数量（负数）。");

		available_cluster_count_label_->setText(
			tr("[刷新失败] %1")
			.arg(invalid_count_message));

		UiTheme::SetFeedbackState(
			available_cluster_count_label_,
			UiTheme::FeedbackState::kError);

		QMessageBox::critical(
			this,
			tr("读取可用群数量失败"),
			invalid_count_message);

		return;
	}

	available_cluster_count_ =
		available_count;

	cluster_info_valid_ = true;

	available_cluster_count_label_->setText(
		tr("[已就绪] 可用群数量：%1")
		.arg(available_cluster_count_));

	UiTheme::SetFeedbackState(
		available_cluster_count_label_,
		UiTheme::FeedbackState::kSuccess);

	RefreshSamplingDesign();
}

bool RemoteSamplingValidator::
ValidateSamplingParameters(
	sampling::SamplingParameters* parameters,
	QStringList* errors,
	bool require_preview,
	bool require_current_study_area,
	QHash<QWidget*, QStringList>* field_errors) const {
	if (parameters == nullptr ||
		errors == nullptr) {
		return false;
	}

	*parameters = sampling::SamplingParameters();
	errors->clear();

	if (field_errors != nullptr) {
		field_errors->clear();
	}

	const auto append_error =
		[errors, field_errors](
			QWidget* field,
			const QString& message) {
				errors->append(message);

				if (field_errors != nullptr &&
					field != nullptr) {
					(*field_errors)[field].append(
						message);
				}
		};

	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		errors->append(
			tr("尚未加载有效分类图。"));
	}

	if (require_current_study_area &&
		(vector_reader_ == nullptr ||
			!vector_reader_->IsOpen())) {
		errors->append(
			tr("尚未加载有效研究区。"));
	}

	if (sampling_method_combo_box_ == nullptr) {
		errors->append(
			tr("抽样方法控件尚未初始化。"));
		return false;
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	static const QRegularExpression
		kSignedIntegerExpression(
			QRegularExpression::anchoredPattern(
				QStringLiteral("[+-]?\\d+")));

	static const QRegularExpression
		kUnsignedIntegerExpression(
			QRegularExpression::anchoredPattern(
				QStringLiteral("\\d+")));

	static const QRegularExpression
		kRealNumberExpression(
			QRegularExpression::anchoredPattern(
				QStringLiteral(
					"[+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+)"
					"(?:[eE][+-]?\\d+)?")));

	const auto parse_positive_integer =
		[this, &append_error](
			QWidget* field,
			const QString& label,
			const QString& input,
			int* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					append_error(
						field,
						tr("%1不能为空。").arg(label));
					return;
				}

				bool ok = false;

				const qlonglong value =
					text.toLongLong(&ok, 10);

				if (!ok) {
					append_error(
						field,
						kSignedIntegerExpression
						.match(text).hasMatch()
						? tr("%1发生整数溢出。")
						.arg(label)
						: tr("%1必须是整数，"
							"不能包含字母或小数。")
						.arg(label));
					return;
				}

				if (value <= 0) {
					append_error(
						field,
						tr("%1必须大于 0。")
						.arg(label));
					return;
				}

				if (value >
					std::numeric_limits<int>::max()) {
					append_error(
						field,
						tr("%1发生整数溢出，"
							"最大值为 2147483647。")
						.arg(label));
					return;
				}

				*output = static_cast<int>(value);
		};

	const auto parse_seed =
		[this, &append_error](
			QWidget* field,
			const QString& label,
			const QString& input,
			quint32* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					append_error(
						field,
						tr("%1不能为空。").arg(label));
					return;
				}

				if (!kUnsignedIntegerExpression
					.match(text).hasMatch()) {
					append_error(
						field,
						tr("%1必须是 0～4294967295 "
							"之间的整数。")
						.arg(label));
					return;
				}

				bool ok = false;

				const qulonglong value =
					text.toULongLong(&ok, 10);

				if (!ok ||
					value >
					static_cast<qulonglong>(
						std::numeric_limits<
						quint32>::max())) {
					append_error(
						field,
						tr("%1发生无符号整数溢出，"
							"最大值为 4294967295。")
						.arg(label));
					return;
				}

				*output = static_cast<quint32>(value);
		};

	const auto parse_spacing =
		[this, &append_error](
			QWidget* field,
			const QString& label,
			const QString& input,
			double* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					append_error(
						field,
						tr("%1不能为空。").arg(label));
					return;
				}

				if (!kRealNumberExpression
					.match(text).hasMatch()) {
					append_error(
						field,
						tr("%1必须是数字。")
						.arg(label));
					return;
				}

				bool ok = false;

				const double value =
					text.toDouble(&ok);

				if (!ok || !std::isfinite(value)) {
					append_error(
						field,
						tr("%1发生数值溢出。")
						.arg(label));
					return;
				}

				if (value <= 0.0) {
					append_error(
						field,
						tr("%1必须大于 0。")
						.arg(label));
					return;
				}

				*output = value;
		};

	if (method ==
		sampling::SamplingMethod::kSimpleRandom) {
		parse_positive_integer(
			sample_count_line_edit_,
			tr("样本数量"),
			sample_count_line_edit_->text(),
			&parameters->sample_count);

		parse_seed(
			simple_random_seed_line_edit_,
			tr("简单随机抽样的随机种子"),
			simple_random_seed_line_edit_->text(),
			&parameters->random_seed);

	}
	else if (
		method ==
		sampling::SamplingMethod::kSystematic) {
		parse_spacing(
			x_spacing_line_edit_,
			tr("X 间距"),
			x_spacing_line_edit_->text(),
			&parameters->x_spacing);

		parse_spacing(
			y_spacing_line_edit_,
			tr("Y 间距"),
			y_spacing_line_edit_->text(),
			&parameters->y_spacing);

		parameters->use_random_start_offset =
			random_start_offset_check_box_->
			isChecked();

		parse_seed(
			systematic_seed_line_edit_,
			tr("系统抽样的随机种子"),
			systematic_seed_line_edit_->text(),
			&parameters->random_seed);
	}
	else if (
		method ==
		sampling::SamplingMethod::kStratified) {
		parameters->stratification_source =
			static_cast<
			sampling::StratificationSource>(
				stratification_source_combo_box_->
				currentData().toInt());

		parameters->allocation_method =
			static_cast<sampling::AllocationMethod>(
				allocation_method_combo_box_->
				currentData().toInt());

		parameters->stratification_layer_path =
			stratification_layer_path_line_edit_->
			text().trimmed();

		parameters->stratification_field =
			stratification_field_combo_box_->
			currentText().trimmed();

		parse_positive_integer(
			stratified_sample_count_line_edit_,
			tr("分层抽样总样本数量"),
			stratified_sample_count_line_edit_->text(),
			&parameters->sample_count);

		if (parameters->stratification_source ==
			sampling::StratificationSource::
			kExternalLayer) {
			if (parameters->
				stratification_layer_path
				.isEmpty()) {
				append_error(
					stratification_layer_path_line_edit_,
					tr("尚未选择外部分层图层。"));
			}

			if (parameters->
				stratification_field
				.isEmpty()) {
				if (!parameters->
					stratification_layer_path
					.isEmpty()) {
					append_error(
						stratification_layer_path_line_edit_,
						tr("当前外部分层图层没有可用的"
							"分层字段，请重新选择或检查图层。"));
				}

				append_error(
					stratification_field_combo_box_,
					tr("尚未选择分层字段。"));
			}
		}

		if (require_preview &&
			!stratum_plan_valid_) {
			append_error(
				refresh_stratum_plan_button_,
				tr("尚未读取当前参数对应的"
					"分层统计和计划。"));
		}
	}
	else if (
		method ==
		sampling::SamplingMethod::kCluster) {
		parameters->cluster_layer_path =
			cluster_layer_path_line_edit_->
			text().trimmed();

		parameters->cluster_id_field =
			cluster_id_field_combo_box_->
			currentText().trimmed();

		parse_positive_integer(
			cluster_count_line_edit_,
			tr("抽取群数量"),
			cluster_count_line_edit_->text(),
			&parameters->cluster_count);

		parse_positive_integer(
			samples_per_cluster_line_edit_,
			tr("每群样本数"),
			samples_per_cluster_line_edit_->text(),
			&parameters->samples_per_cluster);

		if (parameters->
			cluster_layer_path
			.isEmpty()) {
			append_error(
				cluster_layer_path_line_edit_,
				tr("尚未选择群单元图层。"));
		}

		if (parameters->
			cluster_id_field
			.isEmpty()) {
			if (!parameters->
				cluster_layer_path
				.isEmpty()) {
				append_error(
					cluster_layer_path_line_edit_,
					tr("当前群单元图层没有可用的"
						"群编号字段，请重新选择或检查图层。"));
			}

			append_error(
				cluster_id_field_combo_box_,
				tr("尚未选择群编号字段，"
					"或所选字段不存在。"));
		}

		if (require_preview &&
			!cluster_info_valid_) {
			append_error(
				refresh_cluster_info_button_,
				tr("尚未读取当前群字段的"
					"可用群数量。"));
		}

		if (cluster_info_valid_ &&
			parameters->cluster_count >
			available_cluster_count_) {
			append_error(
				cluster_count_line_edit_,
				tr("抽取群数量 %1 超过可用群数量 %2。")
				.arg(parameters->cluster_count)
				.arg(available_cluster_count_));
		}
	}
	else {
		errors->append(
			tr("所选抽样方法无效。"));
	}

	return errors->isEmpty();
}

void RemoteSamplingValidator::
ApplySamplingFieldErrors(
	const QHash<QWidget*, QStringList>&
	field_errors) {
	for (auto it =
		sampling_field_error_labels_.cbegin();
		it !=
		sampling_field_error_labels_.cend();
		++it) {
		QWidget* const field = it.key();
		QLabel* const error_label = it.value();

		if (field == nullptr ||
			error_label == nullptr) {
			continue;
		}

		const QStringList messages =
			field_errors.value(field);

		const bool has_error =
			!messages.isEmpty();

		error_label->setText(
			has_error
			? tr("[错误] %1").arg(
				messages.join(
					QStringLiteral(" ")))
			: QString());

		error_label->setVisible(has_error);

		UiTheme::SetFeedbackState(
			error_label,
			has_error
			? UiTheme::FeedbackState::kError
			: UiTheme::FeedbackState::kNone);

		UiTheme::SetFeedbackState(
			field,
			has_error
			? UiTheme::FeedbackState::kError
			: UiTheme::FeedbackState::kNone);
	}
}

void RemoteSamplingValidator::
FocusFirstInvalidSamplingField(
	const QHash<QWidget*, QStringList>&
	field_errors) {
	QWidget* const ordered_fields[] = {
		sample_count_line_edit_,
		simple_random_seed_line_edit_,
		x_spacing_line_edit_,
		y_spacing_line_edit_,
		systematic_seed_line_edit_,
		stratification_source_combo_box_,
		stratified_sample_count_line_edit_,
		allocation_method_combo_box_,
		stratification_layer_path_line_edit_,
		stratification_field_combo_box_,
		refresh_stratum_plan_button_,
		cluster_layer_path_line_edit_,
		cluster_id_field_combo_box_,
		cluster_count_line_edit_,
		samples_per_cluster_line_edit_,
		refresh_cluster_info_button_,
	};

	for (QWidget* field : ordered_fields) {
		if (field == nullptr ||
			!field->isVisible() ||
			field_errors.value(field).isEmpty()) {
			continue;
		}

		QWidget* focus_target = field;

		if (field ==
			stratification_layer_path_line_edit_ &&
			browse_stratification_layer_button_ !=
			nullptr) {
			focus_target =
				browse_stratification_layer_button_;
		}
		else if (
			field == cluster_layer_path_line_edit_ &&
			browse_cluster_layer_button_ != nullptr) {
			focus_target =
				browse_cluster_layer_button_;
		}

		if (!focus_target->isVisible() ||
			!focus_target->isEnabled()) {
			continue;
		}

		focus_target->setFocus(
			Qt::OtherFocusReason);
		return;
	}
}

void RemoteSamplingValidator::
RefreshSamplingDesign() {
	if (sampling_method_combo_box_ == nullptr ||
		sampling_parameter_stack_ == nullptr ||
		sampling_preview_stack_ == nullptr ||
		sampling_summary_label_ == nullptr ||
		sampling_error_label_ == nullptr ||
		generate_samples_button_ == nullptr) {
		return;
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	sampling_parameter_stack_->setCurrentIndex(
		sampling_method_combo_box_->
		currentIndex());

	sampling_preview_stack_->setCurrentIndex(
		sampling_method_combo_box_->
		currentIndex());

	sampling::SamplingParameters parameters;
	QStringList errors;
	QHash<QWidget*, QStringList> field_errors;

	// 刷新预览期间，计划暂时无效是正常中间状态。
	// 这里只控制界面反馈；生成和刷新入口仍执行各自的完整验证。
	const bool require_preview =
		!is_sampling_busy_;

	const bool is_valid =
		ValidateSamplingParameters(
			&parameters,
			&errors,
			require_preview,
			true,
			&field_errors);

	ApplySamplingFieldErrors(field_errors);

	QString summary;

	QString summary_tool_tip;

	const auto elide_summary_path =
		[this](const QString& path) {
		const QString native_path =
			QDir::toNativeSeparators(
				path.trimmed());

		if (native_path.isEmpty()) {
			return tr("未选择");
		}

		return sampling_summary_label_->
			fontMetrics().elidedText(
				native_path,
				Qt::ElideMiddle,
				kSamplingSummaryPathMaximumWidth);
		};

	if (method ==
		sampling::SamplingMethod::kSimpleRandom) {
		summary =
			tr("方法：简单随机抽样\n"
				"样本数量：%1 个\n"
				"随机种子：%2")
			.arg(sample_count_line_edit_->text())
			.arg(simple_random_seed_line_edit_->
				text());
	}
	else if (
		method ==
		sampling::SamplingMethod::kSystematic) {
		summary =
			tr("方法：系统抽样\n"
				"X 间距：%1（分类图坐标单位）\n"
				"Y 间距：%2（分类图坐标单位）\n"
				"随机起点偏移：%3\n"
				"随机种子：%4")
			.arg(x_spacing_line_edit_->text())
			.arg(y_spacing_line_edit_->text())
			.arg(random_start_offset_check_box_->
				isChecked()
				? tr("是")
				: tr("否"))
			.arg(systematic_seed_line_edit_->
				text());
	}
	else if (
		method ==
		sampling::SamplingMethod::kStratified) {
		const auto source =
			static_cast<
			sampling::StratificationSource>(
				stratification_source_combo_box_->
				currentData().toInt());

		summary =
			tr("方法：分层随机抽样\n"
				"分层来源：%1\n"
				"外部分层图层：%2\n"
				"分层字段：%3\n"
				"总样本数：%4\n"
				"分配方式：%5\n"
				"分层计划状态：%6")
			.arg(
				source ==
				sampling::StratificationSource::
				kClassificationMap
				? tr("分类图类别")
				: tr("外部分层图层"))
			.arg(
				source ==
				sampling::StratificationSource::
				kClassificationMap
				? tr("不适用")
				: elide_summary_path(
					stratification_layer_path_line_edit_->
					text()))
			.arg(
				source ==
				sampling::StratificationSource::
				kClassificationMap
				? tr("分类值")
				: stratification_field_combo_box_->
				currentText())
			.arg(
				stratified_sample_count_line_edit_->
				text())
			.arg(
				allocation_method_combo_box_->
				currentData().toInt() ==
				static_cast<int>(
					sampling::AllocationMethod::
					kProportional)
				? tr("等比例")
				: tr("等额"))
			.arg(
				stratum_plan_valid_
				? tr("已读取，共 %1 层")
				.arg(stratum_plan_.size())
				: tr("未读取或已失效"));
		if (source ==
			sampling::StratificationSource::
			kExternalLayer) {
			summary_tool_tip =
				QDir::toNativeSeparators(
					stratification_layer_path_line_edit_->
					text());
		}
	}
	else {
		summary =
			tr("方法：整群抽样\n"
				"群单元图层：%1\n"
				"群编号字段：%2\n"
				"抽取群数量：%3\n"
				"每群样本数：%4\n"
				"可用群数量：%5")
			.arg(elide_summary_path(
				cluster_layer_path_line_edit_->text()))
			.arg(cluster_id_field_combo_box_->
				currentText())
			.arg(cluster_count_line_edit_->text())
			.arg(samples_per_cluster_line_edit_->
				text())
			.arg(
				cluster_info_valid_
				? QString::number(
					available_cluster_count_)
				: tr("尚未读取"));
		summary_tool_tip =
			QDir::toNativeSeparators(
				cluster_layer_path_line_edit_->
				text());
	}

	sampling_summary_label_->setText(summary);
	sampling_summary_label_->setToolTip(
		summary_tool_tip);

	if (is_sampling_busy_) {
		sampling_error_label_->setText(
			tr("[处理中] %1")
			.arg(sampling_progress_bar_->format()));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kWarning);
	}
	else if (is_valid) {
		sampling_error_label_->setText(
			tr("[参数有效] 可以生成样本。"));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kSuccess);
	}
	else {
		sampling_error_label_->setText(
			tr("[参数无效] 请修正：\n• %1")
			.arg(errors.join(
				QStringLiteral("\n• "))));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kError);
	}

	const bool controls_enabled =
		!is_sampling_busy_ && !is_batch_running_;

	sampling_method_combo_box_->setEnabled(
		controls_enabled);

	sampling_parameter_stack_->setEnabled(
		controls_enabled);

	sampling_preview_stack_->setEnabled(
		controls_enabled);

	generate_samples_button_->setEnabled(
		is_valid &&
		!is_sampling_busy_ &&
		!is_batch_running_);
}

void RemoteSamplingValidator::
SetSamplingBusy(
	bool busy,
	const QString& progress_text) {
	if (is_sampling_busy_ == busy) {
		return;
	}

	is_sampling_busy_ = busy;
	UpdateBatchButtons();
	sample_review_editor_widget_->setEnabled(!busy);

	if (busy && !progress_text.isEmpty()) {
		sampling_progress_bar_->setFormat(
			progress_text);
	}

	sampling_progress_bar_->setVisible(busy);

	if (busy) {
		QApplication::setOverrideCursor(
			Qt::WaitCursor);
	}
	else if (
		QApplication::overrideCursor() != nullptr) {
		QApplication::restoreOverrideCursor();
	}

	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
HandleGenerateSamples() {
	if (is_batch_running_) {
		QMessageBox::information(
			this,
			tr("批处理正在运行"),
			tr("批处理期间不能执行单次样本生成，"
				"请等待批处理队列结束。"));

		return;
	}

	if (is_sampling_busy_) {
		return;
	}

	sampling::SamplingParameters parameters;
	QStringList errors;
	QHash<QWidget*, QStringList> field_errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		true,
		true,
		&field_errors)) {
		RefreshSamplingDesign();

		FocusFirstInvalidSamplingField(
			field_errors);

		AppendLog(
			tr("[抽样参数][错误] %1")
			.arg(errors.join(
				QStringLiteral("；"))));

		statusBar()->showMessage(
			tr("抽样参数无效，请修正标记字段"),
			5000);

		return;
	}

	if (!MaybeResolveUnsavedReview()) {
		return;
	}

	if (!task_state_.samples.isEmpty() ||
		!task_state_.review_records.isEmpty()) {
		const QMessageBox::StandardButton answer =
			QMessageBox::question(
				this,
				tr("替换已有样本"),
				tr("当前工程已有 %1 个样本和 %2 条确认记录。\n\n"
					"仅在新样本成功生成后，旧样本和确认记录才会被清除；"
					"取消或生成失败不会改变现有结果。"
					"\n\n是否继续？")
				.arg(task_state_.samples.size())
				.arg(task_state_.review_records.size()),
				QMessageBox::Yes |
				QMessageBox::No,
				QMessageBox::No);

		if (answer != QMessageBox::Yes) {
			return;
		}
	}

	const auto method =
		static_cast<sampling::SamplingMethod>(
			sampling_method_combo_box_->
			currentData().toInt());

	const QString raster_file_path =
		raster_reader_->info().file_path;
	const QString roi_file_path =
		vector_reader_->info().file_path;
	const QString target_projection_wkt =
		raster_reader_->info().projection_wkt;
	const sampling::SamplingParameters snapshot =
		parameters;
	QVector<sampling::StratumPlanRow> expected_plan =
		method == sampling::SamplingMethod::kStratified
		? stratum_plan_
		: QVector<sampling::StratumPlanRow>();

	const quint64 generation = ++sampling_generation_;

	SetSamplingBusy(
		true,
		tr("正在生成样本……"));

	statusBar()->showMessage(
		tr("正在生成样本……"));

	RunSamplingJob(this,
		[this, generation, method, raster_file_path,
			roi_file_path, target_projection_wkt,
			snapshot, expected_plan]() {
			sampling::RasterReader raster_reader;
			sampling::VectorReader roi_reader;

			bool ok = false;
			QString message;
			QVector<sampling::Sample> next_samples;

			sampling::OperationResult result =
				raster_reader.Open(raster_file_path);
			if (result.ok) {
				result = roi_reader.OpenRoi(
					roi_file_path,
					target_projection_wkt);
			}
			if (result.ok) {
				const QVector<sampling::StratumPlanRow>*
					plan_pointer =
						method == sampling::SamplingMethod::kStratified
						? &expected_plan
						: nullptr;
				result = sampling::SamplingFactory::Generate(
					method,
					&raster_reader,
					&roi_reader,
					snapshot,
					&next_samples,
					plan_pointer);
			}

			ok = result.ok;
			message = result.message;

			return [this, generation, method, ok, message,
				next_samples]() {
				ApplySampleGenerationResult(
					generation,
					method,
					ok,
					message,
					next_samples);
			};
		});
}

void RemoteSamplingValidator::
ApplySampleGenerationResult(
	quint64 generation,
	sampling::SamplingMethod method,
	bool ok,
	const QString& message,
	const QVector<sampling::Sample>& samples) {
	if (!is_sampling_busy_ || generation != sampling_generation_) {
		return;
	}

	SetSamplingBusy(false);
	if (!raster_reader_ || !raster_reader_->IsOpen() ||
		!vector_reader_ || !vector_reader_->IsOpen()) {
		return;
	}

	if (!ok) {
		sampling_error_label_->setText(
			tr("[生成失败] %1 "
				"当前样本没有被替换；"
				"请检查分类图、研究区和抽样参数后重试。")
			.arg(message));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kError);

		AppendLog(
			tr("[抽样][错误] %1")
			.arg(message));

		statusBar()->showMessage(
			tr("样本生成失败，原有样本保持不变"),
			5000);

		return;
	}

	QString sample_validation_error;

	if (!ValidateGeneratedSamples(
		method,
		samples,
		&sample_validation_error)) {
		const QString invalid_message =
			tr("抽样接口返回的样本数据无效：\n%1")
			.arg(sample_validation_error);

		QMessageBox::critical(
			this,
			tr("样本数据无效"),
			invalid_message);
		sampling_error_label_->setText(
			tr("[生成失败] %1")
			.arg(sample_validation_error));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kError);
		AppendLog(
			tr("[抽样][接口校验失败] %1")
			.arg(sample_validation_error));

		statusBar()->showMessage(
			tr("样本生成失败：返回数据无效"),
			5000);

		return;
	}

	task_state_.sampling_design.method =
		method;

	task_state_.sample_path.clear();

	const QString classification_crs_wkt =
		raster_reader_->info()
		.crs_info.normalized_wkt;

	task_state_.sample_source_crs_wkt =
		classification_crs_wkt;
	task_state_.sample_coordinate_crs_wkt =
		classification_crs_wkt;

	task_state_.samples = samples;

	task_state_.review_records.clear();

	ClearAccuracyReport(
		tr("样本已重新生成，"
			"请完成确认后重新生成精度报告。"));

	selected_sample_index_ = 0;
	review_form_dirty_ = false;

	RefreshSampleViews();
	sampling_error_label_->setText(
		tr("[生成成功] 已生成 %1 个样本。")
		.arg(task_state_.samples.size()));

	UiTheme::SetFeedbackState(
		sampling_error_label_,
		UiTheme::FeedbackState::kSuccess);
	if (sample_points_layer_item_ != nullptr) {
		layer_tree_widget_->setCurrentItem(
			sample_points_layer_item_);
	}

	MarkDirty();

	AppendLog(
		tr("[抽样] 生成成功；方法=%1；样本总数=%2")
		.arg(
			sampling::SamplingMethodToString(
				method))
		.arg(task_state_.samples.size()));

	statusBar()->showMessage(
		tr("样本生成成功，共 %1 个")
		.arg(task_state_.samples.size()),
		5000);

	if (sample_confirmation_page_index_ >= 0) {
		task_tab_widget_->setCurrentIndex(
			sample_confirmation_page_index_);
	}
}

sampling::OperationResult RemoteSamplingValidator::
RequestVectorFieldsFromStudentB(
	const QString& file_path,
	QStringList* fields) const {
	return sampling::VectorReader::ReadFieldNames(
		file_path,
		fields);
}

sampling::OperationResult RemoteSamplingValidator::
RequestStratumPlanFromStudentB(
	const sampling::SamplingParameters& parameters,
	QVector<sampling::StratumPlanRow>* plan) const {
	return sampling::SamplingFactory::BuildStratumPlan(
		raster_reader_.get(),
		vector_reader_.get(),
		parameters,
		plan);
}

sampling::OperationResult RemoteSamplingValidator::
RequestAvailableClusterCountFromStudentB(
	const QString& file_path,
	const QString& field_name,
	int* available_cluster_count) const {
	if (raster_reader_ == nullptr ||
		!raster_reader_->IsOpen()) {
		return sampling::OperationResult::Fail(
			tr("请先成功加载分类图。"));
	}

	return sampling::SamplingFactory::
		CountAvailableClusters(
			file_path,
			field_name,
			raster_reader_->info().projection_wkt,
			vector_reader_.get(),
			available_cluster_count);
}

sampling::OperationResult RemoteSamplingValidator::
RequestSamplesFromStudentB(
	sampling::SamplingMethod method,
	const sampling::SamplingParameters& parameters,
	QVector<sampling::Sample>* samples) const {
	return sampling::SamplingFactory::Generate(
		method,
		raster_reader_.get(),
		vector_reader_.get(),
		parameters,
		samples,
		method == sampling::SamplingMethod::kStratified
		? &stratum_plan_
		: nullptr);
}
