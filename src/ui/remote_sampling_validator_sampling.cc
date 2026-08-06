#include "src/ui/remote_sampling_validator.h"
#include "src/ui/remote_sampling_validator_internal.h"
#include "src/ui/ui_theme.h"
#include "src/core/sampling_factory.h"
#include "src/core/vector_reader.h"
#include "src/core/raster_reader.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QFileInfo>
#include <QtWidgets/QApplication>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QWidget>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtGui/QIntValidator>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>

using remote_sampling_validator_internal::ValidateGeneratedSamples;

void RemoteSamplingValidator::
CreateSamplingDesignPage() {
	auto* page = new QWidget(task_tab_widget_);
	page->setObjectName("sampling_design_page");

	auto* outer_layout = new QVBoxLayout(page);
	outer_layout->setContentsMargins(0, 0, 0, 0);
	outer_layout->setSpacing(0);

	auto* scroll_area = new QScrollArea(page);
	scroll_area->setWidgetResizable(true);
	scroll_area->setHorizontalScrollBarPolicy(
		Qt::ScrollBarAsNeeded);
	scroll_area->setVerticalScrollBarPolicy(
		Qt::ScrollBarAsNeeded);

	auto* content_widget =
		new QWidget(scroll_area);

	auto* page_layout =
		new QVBoxLayout(content_widget);

	page_layout->setContentsMargins(16, 16, 16, 16);
	page_layout->setSpacing(12);

	scroll_area->setWidget(content_widget);
	outer_layout->addWidget(scroll_area);

	auto* method_group_box =
		new QGroupBox(tr("抽样方法"), content_widget);

	auto* method_layout =
		new QFormLayout(method_group_box);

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

	method_layout->addRow(
		tr("抽样方法："),
		sampling_method_combo_box_);

	auto* parameters_group_box =
		new QGroupBox(tr("方法参数"), content_widget);

	auto* parameters_layout =
		new QVBoxLayout(parameters_group_box);

	sampling_parameter_stack_ =
		new QStackedWidget(parameters_group_box);

	sampling_parameter_stack_->setObjectName(
		"sampling_parameter_stack");

	sampling_parameter_stack_->setMinimumHeight(380);
	sampling_parameter_stack_->setSizePolicy(
		QSizePolicy::Preferred,
		QSizePolicy::MinimumExpanding);

	auto* simple_random_page =
		new QWidget(sampling_parameter_stack_);

	auto* simple_random_layout =
		new QFormLayout(simple_random_page);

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

	simple_random_layout->addRow(
		tr("样本数量（个）："),
		sample_count_line_edit_);

	simple_random_layout->addRow(
		tr("随机种子（无单位）："),
		simple_random_seed_line_edit_);

	sampling_parameter_stack_->addWidget(
		simple_random_page);

	auto* systematic_page =
		new QWidget(sampling_parameter_stack_);

	auto* systematic_layout =
		new QFormLayout(systematic_page);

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
		tr("选中后，由 B 根据随机种子分别生成 X/Y 起点偏移；"
			"A 不计算偏移。"));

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

	systematic_layout->addRow(
		tr("X 间距（坐标单位）："),
		x_spacing_line_edit_);

	systematic_layout->addRow(
		tr("Y 间距（坐标单位）："),
		y_spacing_line_edit_);

	systematic_layout->addRow(
		tr("起点偏移："),
		random_start_offset_check_box_);

	systematic_layout->addRow(
		tr("随机种子（无单位）："),
		systematic_seed_line_edit_);

	sampling_parameter_stack_->addWidget(
		systematic_page);

	sampling_parameter_stack_->addWidget(
		CreateStratifiedSamplingPage());

	sampling_parameter_stack_->addWidget(
		CreateClusterSamplingPage());

	parameters_layout->addWidget(
		sampling_parameter_stack_);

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
		new QProgressBar(content_widget);

	sampling_progress_bar_->setObjectName(
		"sampling_progress_bar");

	sampling_progress_bar_->setRange(0, 0);
	sampling_progress_bar_->setTextVisible(true);
	sampling_progress_bar_->setFormat(
		tr("正在等待抽样接口返回……"));
	sampling_progress_bar_->setVisible(false);

	generate_samples_button_ =
		new QPushButton(tr("生成样本"), content_widget);

	generate_samples_button_->setObjectName(
		"generate_samples_button");
	generate_samples_button_->setObjectName(
		"generate_samples_button");

	UiTheme::SetControlRole(
		generate_samples_button_,
		UiTheme::ControlRole::kPrimary);

	page_layout->addWidget(method_group_box);
	page_layout->addWidget(parameters_group_box);
	page_layout->addWidget(summary_group_box);
	page_layout->addWidget(sampling_progress_bar_);
	page_layout->addWidget(
		generate_samples_button_,
		0,
		Qt::AlignRight);
	page_layout->addStretch(1);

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

	RestoreSamplingDesignControls(
		task_state_.sampling_design);
}

QWidget* RemoteSamplingValidator::
CreateStratifiedSamplingPage() {
	auto* page =
		new QWidget(sampling_parameter_stack_);

	page->setObjectName(
		"stratified_sampling_page");

	page->setMinimumHeight(350);

	auto* page_layout =
		new QVBoxLayout(page);

	auto* form_layout =
		new QFormLayout();

	stratification_source_combo_box_ =
		new QComboBox(page);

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

	form_layout->addRow(
		tr("分层来源："),
		stratification_source_combo_box_);

	external_stratification_widget_ =
		new QWidget(page);

	auto* external_layout =
		new QFormLayout(
			external_stratification_widget_);

	external_layout->setContentsMargins(0, 0, 0, 0);

	auto* path_widget =
		new QWidget(
			external_stratification_widget_);

	auto* path_layout =
		new QHBoxLayout(path_widget);

	path_layout->setContentsMargins(0, 0, 0, 0);

	stratification_layer_path_line_edit_ =
		new QLineEdit(path_widget);

	stratification_layer_path_line_edit_->setObjectName(
		"stratification_layer_path_line_edit");

	stratification_layer_path_line_edit_->
		setReadOnly(true);

	stratification_layer_path_line_edit_->
		setPlaceholderText(
			tr("请选择外部分层矢量图层"));

	browse_stratification_layer_button_ =
		new QPushButton(tr("浏览……"), path_widget);

	browse_stratification_layer_button_->
		setObjectName(
			"browse_stratification_layer_button");

	path_layout->addWidget(
		stratification_layer_path_line_edit_,
		1);

	path_layout->addWidget(
		browse_stratification_layer_button_);

	stratification_field_combo_box_ =
		new QComboBox(
			external_stratification_widget_);

	stratification_field_combo_box_->setObjectName(
		"stratification_field_combo_box");

	stratification_field_combo_box_->setToolTip(
		tr("字段列表必须由 B 的矢量元数据接口返回。"));

	external_layout->addRow(
		tr("外部分层图层："),
		path_widget);

	external_layout->addRow(
		tr("分层字段："),
		stratification_field_combo_box_);

	form_layout->addRow(
		external_stratification_widget_);

	stratified_sample_count_line_edit_ =
		new QLineEdit(page);

	stratified_sample_count_line_edit_->setObjectName(
		"stratified_sample_count_line_edit");

	stratified_sample_count_line_edit_->setText(
		QStringLiteral("100"));

	stratified_sample_count_line_edit_->
		setPlaceholderText(tr("例如：100"));

	allocation_method_combo_box_ =
		new QComboBox(page);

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

	form_layout->addRow(
		tr("总样本数量（个）："),
		stratified_sample_count_line_edit_);

	form_layout->addRow(
		tr("分配方式："),
		allocation_method_combo_box_);

	refresh_stratum_plan_button_ =
		new QPushButton(
			tr("读取分层统计和计划"),
			page);

	refresh_stratum_plan_button_->setObjectName(
		"refresh_stratum_plan_button");

	stratum_plan_status_label_ =
		new QLabel(tr("尚未读取分层统计。"), page);

	stratum_plan_status_label_->setWordWrap(true);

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
		horizontalHeader()->
		setSectionResizeMode(
			QHeaderView::Stretch);

	page_layout->addLayout(form_layout);
	page_layout->addWidget(
		refresh_stratum_plan_button_);
	page_layout->addWidget(
		stratum_plan_status_label_);
	page_layout->addWidget(
		stratum_plan_table_widget_,
		1);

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

	connect(
		refresh_stratum_plan_button_,
		&QPushButton::clicked,
		this,
		&RemoteSamplingValidator::
		HandleRefreshStratumPlan);

	return page;
}

QWidget* RemoteSamplingValidator::
CreateClusterSamplingPage() {
	auto* page =
		new QWidget(sampling_parameter_stack_);

	page->setObjectName(
		"cluster_sampling_page");

	page->setMinimumHeight(230);

	auto* page_layout =
		new QVBoxLayout(page);

	auto* form_layout =
		new QFormLayout();

	auto* path_widget =
		new QWidget(page);

	auto* path_layout =
		new QHBoxLayout(path_widget);

	path_layout->setContentsMargins(0, 0, 0, 0);

	cluster_layer_path_line_edit_ =
		new QLineEdit(path_widget);

	cluster_layer_path_line_edit_->setObjectName(
		"cluster_layer_path_line_edit");

	cluster_layer_path_line_edit_->setReadOnly(true);

	cluster_layer_path_line_edit_->
		setPlaceholderText(
			tr("请选择群单元矢量图层"));

	browse_cluster_layer_button_ =
		new QPushButton(tr("浏览……"), path_widget);

	browse_cluster_layer_button_->setObjectName(
		"browse_cluster_layer_button");

	path_layout->addWidget(
		cluster_layer_path_line_edit_,
		1);

	path_layout->addWidget(
		browse_cluster_layer_button_);

	cluster_id_field_combo_box_ =
		new QComboBox(page);

	cluster_id_field_combo_box_->setObjectName(
		"cluster_id_field_combo_box");

	cluster_count_line_edit_ =
		new QLineEdit(page);

	cluster_count_line_edit_->setObjectName(
		"cluster_count_line_edit");

	cluster_count_line_edit_->setText(
		QStringLiteral("1"));

	cluster_count_line_edit_->setPlaceholderText(
		tr("例如：5"));

	samples_per_cluster_line_edit_ =
		new QLineEdit(page);

	samples_per_cluster_line_edit_->setObjectName(
		"samples_per_cluster_line_edit");

	samples_per_cluster_line_edit_->setText(
		QStringLiteral("10"));

	samples_per_cluster_line_edit_->
		setPlaceholderText(
			tr("例如：10"));

	form_layout->addRow(
		tr("群单元图层："),
		path_widget);

	form_layout->addRow(
		tr("群编号字段："),
		cluster_id_field_combo_box_);

	form_layout->addRow(
		tr("抽取群数量（个）："),
		cluster_count_line_edit_);

	form_layout->addRow(
		tr("每群样本数（个）："),
		samples_per_cluster_line_edit_);

	refresh_cluster_info_button_ =
		new QPushButton(
			tr("读取可用群数量"),
			page);

	refresh_cluster_info_button_->setObjectName(
		"refresh_cluster_info_button");

	available_cluster_count_label_ =
		new QLabel(
			tr("可用群数量：尚未读取"),
			page);

	available_cluster_count_label_->setObjectName(
		"available_cluster_count_label");

	page_layout->addLayout(form_layout);
	page_layout->addWidget(
		refresh_cluster_info_button_);
	page_layout->addWidget(
		available_cluster_count_label_);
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
		stratum_plan_table_widget_->
			setRowCount(0);
	}

	if (stratum_plan_status_label_ != nullptr) {
		stratum_plan_status_label_->setText(
			tr("参数已变化，请重新读取分层统计。"));
	}
}

void RemoteSamplingValidator::
InvalidateClusterInfo() {
	cluster_info_valid_ = false;
	available_cluster_count_ = -1;

	if (available_cluster_count_label_ != nullptr) {
		available_cluster_count_label_->setText(
			tr("可用群数量：尚未读取"));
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

		QMessageBox::critical(
			this,
			tr("无法读取分层字段"),
			tr("无法读取外部分层图层字段：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		AppendLog(
			tr("[分层统计][错误] 读取字段失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		HandleSamplingControlsChanged();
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

		QMessageBox::critical(
			this,
			tr("无法读取群编号字段"),
			tr("无法读取群单元图层字段：\n%1\n\n原因：%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		AppendLog(
			tr("[整群统计][错误] 读取字段失败；"
				"路径=%1；原因=%2")
			.arg(
				QDir::toNativeSeparators(
					absolute_path),
				result.message));

		HandleSamplingControlsChanged();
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
	sampling::SamplingParameters parameters;
	QStringList errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false)) {
		QMessageBox::warning(
			this,
			tr("无法读取分层统计"),
			errors.join(QStringLiteral("\n")));
		return;
	}

	// 新一次读取开始前，旧计划立即失效。
	// 如果 B 失败，不能继续使用旧计划生成。
	InvalidateStratumPlan();

	QVector<sampling::StratumPlanRow>
		next_plan;

	SetSamplingBusy(true);

	const sampling::OperationResult result =
		RequestStratumPlanFromStudentB(
			parameters,
			&next_plan);

	SetSamplingBusy(false);

	if (!result.ok) {
		QMessageBox::critical(
			this,
			tr("读取分层统计失败"),
			result.message);

		AppendLog(
			tr("[分层统计][错误] %1")
			.arg(result.message));

		return;
	}

	// 不重新计算或修改 B 返回的计划。
	stratum_plan_ = std::move(next_plan);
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

		stratum_plan_table_widget_->setItem(
			row,
			1,
			new QTableWidgetItem(
				plan_row.statistic));

		stratum_plan_table_widget_->setItem(
			row,
			2,
			new QTableWidgetItem(
				QString::number(
					plan_row
					.planned_sample_count)));
	}

	stratum_plan_status_label_->setText(
		tr("已读取 %1 个分层；表中数值完全来自 B。")
		.arg(stratum_plan_.size()));

	RefreshSamplingDesign();
}

void RemoteSamplingValidator::
HandleRefreshClusterInfo() {
	sampling::SamplingParameters parameters;
	QStringList errors;

	if (!ValidateSamplingParameters(
		&parameters,
		&errors,
		false)) {
		QMessageBox::warning(
			this,
			tr("无法读取可用群数量"),
			errors.join(QStringLiteral("\n")));
		return;
	}

	// 新一次读取开始前，旧群数量立即失效。
	InvalidateClusterInfo();

	int next_available_count = -1;

	SetSamplingBusy(true);

	const sampling::OperationResult result =
		RequestAvailableClusterCountFromStudentB(
			parameters.cluster_layer_path,
			parameters.cluster_id_field,
			&next_available_count);

	SetSamplingBusy(false);

	if (!result.ok) {
		QMessageBox::critical(
			this,
			tr("读取可用群数量失败"),
			result.message);

		AppendLog(
			tr("[整群统计][错误] %1")
			.arg(result.message));

		return;
	}

	if (next_available_count < 0) {
		QMessageBox::critical(
			this,
			tr("读取可用群数量失败"),
			tr("B 返回了负数群数量。"));
		return;
	}

	available_cluster_count_ =
		next_available_count;

	cluster_info_valid_ = true;

	available_cluster_count_label_->setText(
		tr("可用群数量：%1")
		.arg(available_cluster_count_));

	RefreshSamplingDesign();
}
bool RemoteSamplingValidator::
ValidateSamplingParameters(
	sampling::SamplingParameters* parameters,
	QStringList* errors,
	bool require_preview,
	bool require_current_study_area) const {
	if (parameters == nullptr ||
		errors == nullptr) {
		return false;
	}

	*parameters = sampling::SamplingParameters();
	errors->clear();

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
		[this, errors](
			const QString& label,
			const QString& input,
			int* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					errors->append(
						tr("%1不能为空。").arg(label));
					return;
				}

				bool ok = false;

				const qlonglong value =
					text.toLongLong(&ok, 10);

				if (!ok) {
					errors->append(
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
					errors->append(
						tr("%1必须大于 0。")
						.arg(label));
					return;
				}

				if (value >
					std::numeric_limits<int>::max()) {
					errors->append(
						tr("%1发生整数溢出，"
							"最大值为 2147483647。")
						.arg(label));
					return;
				}

				*output = static_cast<int>(value);
		};

	const auto parse_seed =
		[this, errors](
			const QString& label,
			const QString& input,
			quint32* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					errors->append(
						tr("%1不能为空。").arg(label));
					return;
				}

				if (!kUnsignedIntegerExpression
					.match(text).hasMatch()) {
					errors->append(
						tr("%1必须是 0～4294967295 "
							"之间的整数。").arg(label));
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
					errors->append(
						tr("%1发生无符号整数溢出，"
							"最大值为 4294967295。")
						.arg(label));
					return;
				}

				*output = static_cast<quint32>(value);
		};

	const auto parse_spacing =
		[this, errors](
			const QString& label,
			const QString& input,
			double* output) {
				const QString text = input.trimmed();

				if (text.isEmpty()) {
					errors->append(
						tr("%1不能为空。").arg(label));
					return;
				}

				if (!kRealNumberExpression
					.match(text).hasMatch()) {
					errors->append(
						tr("%1必须是数字。").arg(label));
					return;
				}

				bool ok = false;
				const double value =
					text.toDouble(&ok);

				if (!ok || !std::isfinite(value)) {
					errors->append(
						tr("%1发生数值溢出。").arg(label));
					return;
				}

				if (value <= 0.0) {
					errors->append(
						tr("%1必须大于 0。").arg(label));
					return;
				}

				*output = value;
		};

	if (method ==
		sampling::SamplingMethod::kSimpleRandom) {
		parse_positive_integer(
			tr("样本数量"),
			sample_count_line_edit_->text(),
			&parameters->sample_count);

		parse_seed(
			tr("简单随机抽样的随机种子"),
			simple_random_seed_line_edit_->text(),
			&parameters->random_seed);
	}
	else if (
		method ==
		sampling::SamplingMethod::kSystematic) {
		parse_spacing(
			tr("X 间距"),
			x_spacing_line_edit_->text(),
			&parameters->x_spacing);

		parse_spacing(
			tr("Y 间距"),
			y_spacing_line_edit_->text(),
			&parameters->y_spacing);

		parameters->use_random_start_offset =
			random_start_offset_check_box_->
			isChecked();

		parse_seed(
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
			tr("分层抽样总样本数量"),
			stratified_sample_count_line_edit_->
			text(),
			&parameters->sample_count);

		if (parameters->stratification_source ==
			sampling::StratificationSource::
			kExternalLayer) {
			if (parameters->
				stratification_layer_path
				.isEmpty()) {
				errors->append(
					tr("尚未选择外部分层图层。"));
			}

			if (parameters->
				stratification_field
				.isEmpty()) {
				errors->append(
					tr("尚未选择分层字段。"));
			}
		}

		if (require_preview &&
			!stratum_plan_valid_) {
			errors->append(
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
			tr("抽取群数量"),
			cluster_count_line_edit_->text(),
			&parameters->cluster_count);

		parse_positive_integer(
			tr("每群样本数"),
			samples_per_cluster_line_edit_->text(),
			&parameters->samples_per_cluster);

		if (parameters->
			cluster_layer_path
			.isEmpty()) {
			errors->append(
				tr("尚未选择群单元图层。"));
		}

		if (parameters->
			cluster_id_field
			.isEmpty()) {
			errors->append(
				tr("尚未选择群编号字段，"
					"或所选字段不存在。"));
		}

		if (require_preview &&
			!cluster_info_valid_) {
			errors->append(
				tr("尚未读取当前群字段的"
					"可用群数量。"));
		}

		if (cluster_info_valid_ &&
			parameters->cluster_count >
			available_cluster_count_) {
			errors->append(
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
RefreshSamplingDesign() {
	if (sampling_method_combo_box_ == nullptr ||
		sampling_parameter_stack_ == nullptr ||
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

	sampling::SamplingParameters parameters;
	QStringList errors;

	const bool is_valid =
		ValidateSamplingParameters(
			&parameters,
			&errors);

	QString summary;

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
				: stratification_layer_path_line_edit_->
				text())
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
	}
	else {
		summary =
			tr("方法：整群抽样\n"
				"群单元图层：%1\n"
				"群编号字段：%2\n"
				"抽取群数量：%3\n"
				"每群样本数：%4\n"
				"可用群数量：%5")
			.arg(cluster_layer_path_line_edit_->
				text())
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
	}

	sampling_summary_label_->setText(summary);

	if (is_valid) {
		sampling_error_label_->setText(
			tr("参数有效，可以生成样本。"));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kSuccess);
	}
	else {
		sampling_error_label_->setText(
			tr("请修正：\n• %1")
			.arg(errors.join(
				QStringLiteral("\n• "))));

		UiTheme::SetFeedbackState(
			sampling_error_label_,
			UiTheme::FeedbackState::kError);
	}

	generate_samples_button_->setEnabled(
		is_valid &&
		!is_sampling_busy_ &&
		!is_batch_running_);
}

void RemoteSamplingValidator::
SetSamplingBusy(bool busy) {
	if (is_sampling_busy_ == busy) {
		return;
	}

	is_sampling_busy_ = busy;

	sampling_method_combo_box_->setEnabled(!busy);
	sampling_parameter_stack_->setEnabled(!busy);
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

	if (!ValidateSamplingParameters(
		&parameters,
		&errors)) {
		RefreshSamplingDesign();

		QMessageBox::warning(
			this,
			tr("无法生成样本"),
			errors.join(QStringLiteral("\n")));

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
					"只有 B 成功返回新样本后，旧样本和确认记录"
					"才会被清除；取消或生成失败不会改变现有结果。"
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

	// 只能向临时容器写入。B 失败时绝不能动 task_state_。
	QVector<sampling::Sample> next_samples;

	SetSamplingBusy(true);

	statusBar()->showMessage(
		tr("正在生成样本……"));

	QCoreApplication::processEvents(
		QEventLoop::ExcludeUserInputEvents);

	const sampling::OperationResult result =
		RequestSamplesFromStudentB(
			method,
			parameters,
			&next_samples);

	SetSamplingBusy(false);

	if (!result.ok) {
		// 对话框正文直接显示 B 的原始错误信息。
		QMessageBox::critical(
			this,
			tr("样本生成失败"),
			result.message);

		AppendLog(
			tr("[抽样][错误] %1")
			.arg(result.message));

		statusBar()->showMessage(
			tr("样本生成失败"),
			5000);

		return;
	}

	QString sample_validation_error;

	if (!ValidateGeneratedSamples(
		method,
		next_samples,
		&sample_validation_error)) {
		const QString message =
			tr("同学 B 返回的样本数据无效：\n%1")
			.arg(sample_validation_error);

		QMessageBox::critical(
			this,
			tr("样本数据无效"),
			message);

		AppendLog(
			tr("[抽样][接口校验失败] %1")
			.arg(sample_validation_error));

		statusBar()->showMessage(
			tr("样本生成失败：返回数据无效"),
			5000);

		return;
	}

	// 明确记录本次实际成功生成样本的方法。
	task_state_.sampling_design.method =
		method;

	// 从这里开始才提交新状态。
	task_state_.sample_path.clear();
	task_state_.samples =
		std::move(next_samples);

	// 新样本与旧确认记录没有对应关系。
	task_state_.review_records.clear();

	ClearAccuracyReport(
		tr("样本已重新生成，"
			"请完成确认后重新生成精度报告。"));

	selected_sample_index_ = 0;
	review_form_dirty_ = false;

	// 该函数一次完成地图、图层节点、表格和统计刷新。
	RefreshSampleViews();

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