// DATV-TX for OBS - the control dock
// SPDX-License-Identifier: GPL-3.0-or-later
#include "dock.hpp"
#include "engine.hpp"
#include "guidevars.hpp"
#include "qo100.hpp"
#include "spectrum.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <QCheckBox>
#include <QDesktopServices>
#include <QUrl>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <ctime>

#include <algorithm>
#include <cmath>

namespace datvtx {

static QPointer<Dock> g_dock;

static const char *kStartStyle = "QPushButton{background:#2e7d32;color:white;font-weight:bold;padding:6px}";
static const char *kStopStyle = "QPushButton{background:#c62828;color:white;font-weight:bold;padding:6px}";
static const char *kPttOff = "QPushButton{font-weight:bold;padding:6px}";
static const char *kPttOn = "QPushButton{background:#d50000;color:white;font-weight:bold;padding:6px}";

struct Size {
	const char *label;
	int w, h;
};
static const Size kSizes[] = {{"1920 x 1080", 1920, 1080}, {"1280 x 720", 1280, 720}, {"1024 x 576", 1024, 576},
			      {"960 x 540", 960, 540},     {"768 x 432", 768, 432},   {"640 x 360", 640, 360},
			      {"480 x 270", 480, 270},     {"320 x 180", 320, 180},   {"160 x 90", 160, 90}};

Dock::Dock(QWidget *parent) : QWidget(parent)
{
	g_dock = this;
	build();
	load_settings();
	to_form();
	update_rates();

	auto &e = Engine::get();
	e.post_ui = [](std::function<void()> f) {
		if (g_dock)
			QMetaObject::invokeMethod(g_dock.data(), [f] { f(); }, Qt::QueuedConnection);
		else
			f();
	};
	e.on_log = [](const std::string &s) {
		QString q = QString::fromStdString(s);
		if (g_dock)
			QMetaObject::invokeMethod(g_dock.data(), [q] {
				if (g_dock)
					g_dock->add_log(q);
			}, Qt::QueuedConnection);
	};
	e.on_state = [] {
		if (g_dock)
			QMetaObject::invokeMethod(g_dock.data(), "refresh_state", Qt::QueuedConnection);
	};

	timer_ = new QTimer(this);
	connect(timer_, &QTimer::timeout, this, &Dock::on_tick);
	timer_->start(1000);
	refresh_state();
}

Dock::~Dock()
{
	auto &e = Engine::get();
	e.on_log = nullptr;
	e.on_state = nullptr;
}

void Dock::build()
{
	auto outer = new QVBoxLayout(this);
	outer->setContentsMargins(4, 4, 4, 4);

	// the buttons stay at the top, the settings scroll
	auto top = new QHBoxLayout();
	start_ = new QPushButton("START");
	ptt_ = new QPushButton("PTT");
	start_->setMinimumHeight(34);
	ptt_->setMinimumHeight(34);
	ptt_->setCheckable(true);
	level_ = new QPushButton("LEVEL");
	level_->setCheckable(true);
	level_->setMinimumHeight(34);
	level_->setToolTip("While on air: bring the signal to the level target against the QO-100 beacon (needs the spectrum)");
	top->addWidget(start_, 2);
	top->addWidget(ptt_, 2);
	top->addWidget(level_, 1);
	auto help = new QPushButton("HELP");
	help->setMinimumHeight(34);
	help->setToolTip("Open the DATV-TX for OBS help");
	connect(help, &QPushButton::clicked, this, [] {
		char *f = obs_module_file("HELP.html");
		if (f) {
			QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromUtf8(f)));
			bfree(f);
		}
	});
	top->addWidget(help, 1);
	outer->addLayout(top);

	auto glay = new QHBoxLayout();
	glay->addWidget(new QLabel("Power"));
	gain_slider_ = new QSlider(Qt::Horizontal);
	gain_slider_->setRange(-890, 0);   // tenths of a dB
	glay->addWidget(gain_slider_, 1);
	gain_ = new QDoubleSpinBox();
	gain_->setRange(-89, 0);
	gain_->setDecimals(1);
	gain_->setSingleStep(0.5);
	gain_->setSuffix(" dB");
	glay->addWidget(gain_);
	outer->addLayout(glay);

	status_ = new QLabel("Stopped");
	status_->setWordWrap(true);
	outer->addWidget(status_);
	pcr_ = new QLabel();
	pcr_->setWordWrap(true);
	pcr_->setStyleSheet("color:#8fa3b8");
	outer->addWidget(pcr_);

	// QO-100 spectrum: click a channel
	spec_on_ = new QCheckBox("QO-100 spectrum (BATC) - click a channel");
	outer->addWidget(spec_on_);
	spectrum_ = new Spectrum();
	outer->addWidget(spectrum_, 0);

	auto scroll = new QScrollArea();
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto inner = new QWidget();
	auto v = new QVBoxLayout(inner);
	v->setContentsMargins(0, 0, 0, 0);
	scroll->setWidget(inner);
	outer->addWidget(scroll, 1);

	// --- radio
	auto gRadio = new QGroupBox("Radio");
	auto fr = new QFormLayout(gRadio);
	radio_ = new QComboBox();
	radio_->addItem("Pluto, F5OEO firmware", (int)RadioType::PlutoF5oeo);
	radio_->addItem("LimeSDR Mini", (int)RadioType::LimeSdr);
	radio_->addItem("HackRF One", (int)RadioType::HackRf);
	radio_->addItem("BATC Muntjac", (int)RadioType::Muntjac);
	radio_->addItem("Pluto, standard firmware", (int)RadioType::PlutoStd);
	radio_->addItem("UDP stream only", (int)RadioType::UdpOnly);
	device_ = new QLineEdit();
	device_->setPlaceholderText("blank = find it");
	amp_ = new QCheckBox("HackRF amplifier (+14 dB)");
	cal_ = new QCheckBox("Calibrate the LimeSDR at START");
	radio_help_ = new QLabel();
	radio_help_->setWordWrap(true);
	radio_help_->setStyleSheet("color:#8fa3b8");
	host_ = new QLineEdit();
	freq_ = new QDoubleSpinBox();
	freq_->setRange(30, 6000);
	freq_->setDecimals(3);
	freq_->setSuffix(" MHz");
	limit_ = new QDoubleSpinBox();
	limit_->setRange(-89, 0);
	limit_->setDecimals(1);
	limit_->setSuffix(" dB");
	limit_->setToolTip("The power control never goes above this (protects your PA).");
	fr->addRow("Radio", radio_);
	radio_form_ = fr;
	fr->addRow("Address", host_);
	fr->addRow("Device", device_);
	fr->addRow("", amp_);
	fr->addRow("", cal_);
	fr->addRow("", radio_help_);
	fr->addRow("Frequency", freq_);
	fr->addRow("Power limit", limit_);
	v->addWidget(gRadio);

	// --- signal
	auto gSig = new QGroupBox("Signal");
	auto fs = new QFormLayout(gSig);
	standard_ = new QComboBox();
	standard_->addItems({"DVB-S2", "DVB-S"});
	constel_ = new QComboBox();
	constel_->addItems({"qpsk", "8psk", "16apsk", "32apsk"});
	sr_ = new QComboBox();
	for (int s : symbol_rates())
		sr_->addItem(QString("%1 KS").arg(s), s);
	sr_->setEditable(true);
	fec_ = new QComboBox();
	pilots_ = new QCheckBox("Pilots");
	frames_ = new QComboBox();
	frames_->addItems({"Long frames", "Short frames"});
	rolloff_ = new QComboBox();
	rolloff_->addItem("0.20", 0.20);
	rolloff_->addItem("0.15", 0.15);
	rolloff_->addItem("0.25", 0.25);
	rolloff_->addItem("0.35", 0.35);
	rolloff_->setToolTip("Pluto F5OEO: 0.20 or 0.15. LimeSDR, HackRF, standard Pluto: 0.20, 0.25 or 0.35. Muntjac: any of these.");
	fs->addRow("Standard", standard_);
	fs->addRow("Modulation", constel_);
	fs->addRow("Symbol rate", sr_);
	fs->addRow("FEC", fec_);
	fs->addRow("", pilots_);
	fs->addRow("Frames", frames_);
	fs->addRow("Roll-off", rolloff_);
	v->addWidget(gSig);

	// --- picture and sound
	auto gEnc = new QGroupBox("Picture and sound");
	auto fe = new QFormLayout(gEnc);
	encoder_ = new QComboBox();
	for (auto &enc : Engine::video_encoders())
		encoder_->addItem(QString::fromStdString(enc.second), QString::fromStdString(enc.first));
	size_ = new QComboBox();
	for (auto &s : kSizes)
		size_->addItem(s.label);
	fps_ = new QComboBox();
	fps_->addItem("OBS frame rate", 1);
	fps_->addItem("Half", 2);
	fps_->addItem("Third", 3);
	fps_->addItem("Quarter", 4);
	keyint_ = new QSpinBox();
	keyint_->setRange(1, 20);
	keyint_->setSuffix(" s");
	audio_ = new QSpinBox();
	audio_->setRange(16, 192);
	audio_->setSingleStep(8);
	audio_->setSuffix(" kbit/s");
	lips_ = new QSpinBox();
	lips_->setRange(-500, 500);
	lips_->setSingleStep(10);
	lips_->setSuffix(" ms");
	lips_->setToolTip("Lip sync: plus delays the sound, minus brings it forward. Works while on air.");
	fe->addRow("Encoder", encoder_);
	fe->addRow("Size", size_);
	fe->addRow("Frame rate", fps_);
	fe->addRow("Keyframe every", keyint_);
	fe->addRow("Sound", audio_);
	fe->addRow("Lip sync", lips_);
	v->addWidget(gEnc);

	// --- guide
	auto gGd = new QGroupBox("Guide (EIT)");
	auto fg = new QFormLayout(gGd);
	guide_title_ = new QLineEdit();
	guide_title_->setMaxLength(80);
	guide_text_ = new QPlainTextEdit();
	guide_text_->setMaximumHeight(70);
	guide_text_->setPlaceholderText("e.g. %CALL% on %DOWN% MHz, %PROFILE%, %CODEC% - %TIME%");
	fg->addRow("Title", guide_title_);
	fg->addRow("Text", guide_text_);
	{
		QString vars;
		for (auto &v : guide_variables(GuideContext{}, 0))
			vars += QString("%%1% %2\n").arg(QString::fromStdString(v.first)).arg(QString::fromStdString(v.second.first));
		auto help = new QLabel("Variables: %CALL% %TIME% %DOWN% %PROFILE% %DBB% ... (hover for all)");
		help->setToolTip(vars.trimmed());
		help->setStyleSheet("color:#8fa3b8");
		help->setWordWrap(true);
		fg->addRow("", help);
	}
	v->addWidget(gGd);

	// --- QO-100
	auto gQo = new QGroupBox("QO-100 level");
	auto fq = new QFormLayout(gQo);
	targets_ = new QLineEdit();
	targets_->setToolTip("LEVEL's target in dB against the beacon, by symbol rate: KS=dBb; ... (the first entry at or above the symbol rate)");
	backoff_ = new QCheckBox("Turn the power down while over the beacon");
	backoff_->setToolTip("On air, -0.5 dBb or more for 5 s: 0.5 dB less every 5 s until it's back in the amber");
	fq->addRow("Targets", targets_);
	fq->addRow("", backoff_);
	v->addWidget(gQo);

	// --- station
	auto gSt = new QGroupBox("Station");
	auto ft = new QFormLayout(gSt);
	call_ = new QLineEdit();
	provider_ = new QLineEdit();
	ft->addRow("Callsign", call_);
	ft->addRow("Provider", provider_);
	v->addWidget(gSt);

	rates_ = new QLabel();
	rates_->setWordWrap(true);
	v->addWidget(rates_);

	log_ = new QPlainTextEdit();
	log_->setReadOnly(true);
	log_->setMaximumBlockCount(300);
	log_->setMinimumHeight(110);
	v->addWidget(log_);
	v->addStretch(1);

	// --- wiring
	connect(start_, &QPushButton::clicked, this, &Dock::on_start);
	connect(radio_, &QComboBox::currentIndexChanged, this, [this] { radio_rows(); });
	connect(device_, &QLineEdit::editingFinished, this, [this] {
		cfg_.device = device_->text().trimmed().toStdString();
		save_settings();
	});
	connect(amp_, &QCheckBox::toggled, this, [this](bool on) {
		if (loading_)
			return;
		cfg_.hackrf_amp = on;
		save_settings();
	});
	connect(cal_, &QCheckBox::toggled, this, [this](bool on) {
		if (loading_)
			return;
		cfg_.lime_calibrate = on;
		save_settings();
	});
	connect(spectrum_, &Spectrum::channel_picked, this, &Dock::on_channel);
	connect(spectrum_, &Spectrum::level_updated, this, &Dock::on_level);
	connect(spec_on_, &QCheckBox::toggled, this, [this](bool on) {
		spectrum_->setVisible(on);
		spectrum_->set_feed(on);
		if (!loading_) {
			cfg_.spectrum = on;
			save_settings();
		}
	});
	connect(level_, &QPushButton::toggled, this, [this](bool on) {
		level_next_ms_ = 0;
		level_said_ = false;
		if (on)
			add_log(QString("LEVEL: bringing the signal to %1 dBb against the beacon (%2 KS).").arg(level_target(), 0, 'f', 1).arg(cfg_.sr_ks));
		else
			add_log("LEVEL: off.");
	});
	connect(guide_title_, &QLineEdit::editingFinished, this, [this] {
		cfg_.guide_title = guide_title_->text().toStdString();
		save_settings();
		push_guide();
	});
	connect(guide_text_, &QPlainTextEdit::textChanged, this, [this] {
		if (loading_)
			return;
		cfg_.guide_text = guide_text_->toPlainText().toStdString();
		save_settings();
		push_guide();
	});
	connect(targets_, &QLineEdit::editingFinished, this, [this] {
		cfg_.level_targets = targets_->text().toStdString();
		save_settings();
	});
	connect(backoff_, &QCheckBox::toggled, this, [this](bool on) {
		if (loading_)
			return;
		cfg_.auto_backoff = on;
		save_settings();
	});
	connect(ptt_, &QPushButton::clicked, this, &Dock::on_ptt);
	auto changed = [this] {
		if (loading_)
			return;
		from_form();
		update_rates();
		save_settings();
	};
	for (QComboBox *c : {radio_, constel_, frames_, rolloff_, encoder_, size_, fps_})
		connect(c, &QComboBox::currentIndexChanged, this, changed);
	connect(standard_, &QComboBox::currentIndexChanged, this, [this, changed] {
		constel_->setEnabled(standard_->currentIndex() == 0);
		if (!loading_)
			refill_fec();
		changed();
	});
	connect(constel_, &QComboBox::currentIndexChanged, this, [this] {
		if (!loading_)
			refill_fec();
	});
	connect(fec_, &QComboBox::currentIndexChanged, this, changed);
	connect(sr_, &QComboBox::currentTextChanged, this, changed);
	connect(pilots_, &QCheckBox::toggled, this, changed);
	for (QLineEdit *l : {host_, call_, provider_})
		connect(l, &QLineEdit::editingFinished, this, changed);
	for (QSpinBox *s : {audio_, keyint_})
		connect(s, &QSpinBox::valueChanged, this, changed);
	connect(lips_, &QSpinBox::valueChanged, this, [this, changed](int ms) {
		Engine::get().set_lip_sync_ms(ms);
		changed();
	});
	connect(limit_, &QDoubleSpinBox::valueChanged, this, [this, changed](double lim) {
		if (gain_->value() > lim)
			gain_->setValue(lim);
		changed();
	});
	connect(freq_, &QDoubleSpinBox::editingFinished, this, [this, changed] {
		changed();
		Engine::get().set_frequency(cfg_.freq_mhz);
	});
	connect(gain_slider_, &QSlider::valueChanged, this, [this](int t) {
		if (!loading_)
			gain_->setValue(t / 10.0);
	});
	connect(gain_, &QDoubleSpinBox::valueChanged, this, [this, changed](double db) {
		if (db > limit_->value()) {
			gain_->setValue(limit_->value());
			return;
		}
		bool was = gain_slider_->blockSignals(true);
		gain_slider_->setValue((int)std::lround(db * 10));
		gain_slider_->blockSignals(was);
		changed();
		Engine::get().set_gain(db);
	});
}

static std::string settings_path()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	char *p = obs_module_config_path("settings.json");
	std::string s = p ? p : "";
	bfree(p);
	return s;
}

void Dock::load_settings()
{
	obs_data_t *d = obs_data_create_from_json_file_safe(settings_path().c_str(), "bak");
	if (d) {
		cfg_.load(d);
		obs_data_release(d);
	}
}

void Dock::save_settings()
{
	obs_data_t *d = obs_data_create();
	cfg_.save(d);
	obs_data_save_json_safe(d, settings_path().c_str(), "tmp", "bak");
	obs_data_release(d);
}

void Dock::refill_fec()
{
	bool was = loading_;
	loading_ = true;
	QString keep = fec_->currentText();
	if (keep.isEmpty())
		keep = QString::fromStdString(cfg_.fec);
	fec_->clear();
	bool s2 = standard_->currentIndex() == 0;
	for (auto &f : fec_list(s2, s2 ? constel_->currentText().toStdString() : "qpsk"))
		fec_->addItem(QString::fromStdString(f));
	int i = fec_->findText(keep);
	fec_->setCurrentIndex(i >= 0 ? i : 0);
	loading_ = was;
	if (!loading_) {
		from_form();
		update_rates();
		save_settings();
	}
}

void Dock::to_form()
{
	loading_ = true;
	radio_->setCurrentIndex(radio_->findData((int)cfg_.radio));
	host_->setText(QString::fromStdString(cfg_.host));
	device_->setText(QString::fromStdString(cfg_.device));
	amp_->setChecked(cfg_.hackrf_amp);
	cal_->setChecked(cfg_.lime_calibrate);
	freq_->setValue(cfg_.freq_mhz);
	limit_->setValue(cfg_.gain_limit_db);
	gain_->setValue(std::min(cfg_.gain_db, cfg_.gain_limit_db));
	gain_slider_->setValue((int)std::lround(gain_->value() * 10));
	standard_->setCurrentIndex(cfg_.dvbs2 ? 0 : 1);
	constel_->setEnabled(cfg_.dvbs2);
	int ci = constel_->findText(QString::fromStdString(cfg_.constel));
	constel_->setCurrentIndex(ci >= 0 ? ci : 0);
	int si = sr_->findData(cfg_.sr_ks);
	if (si >= 0)
		sr_->setCurrentIndex(si);
	else
		sr_->setEditText(QString("%1 KS").arg(cfg_.sr_ks));
	fec_->clear();
	for (auto &f : fec_list(cfg_.dvbs2, cfg_.dvbs2 ? cfg_.constel : "qpsk"))
		fec_->addItem(QString::fromStdString(f));
	int fi = fec_->findText(QString::fromStdString(cfg_.fec));
	fec_->setCurrentIndex(fi >= 0 ? fi : 0);
	pilots_->setChecked(cfg_.pilots);
	frames_->setCurrentIndex(cfg_.short_frames ? 1 : 0);
	{
		int ri = 0;
		for (int i = 0; i < rolloff_->count(); i++)
			if (std::fabs(rolloff_->itemData(i).toDouble() - cfg_.rolloff) < 0.01)
				ri = i;
		rolloff_->setCurrentIndex(ri);
	}
	int ei = encoder_->findData(QString::fromStdString(cfg_.video_encoder));
	if (ei < 0)
		ei = encoder_->findData(QString("obs_x264"));
	encoder_->setCurrentIndex(ei >= 0 ? ei : 0);
	int zi = 3;
	for (int i = 0; i < (int)(sizeof(kSizes) / sizeof(kSizes[0])); i++)
		if (kSizes[i].w == cfg_.width && kSizes[i].h == cfg_.height)
			zi = i;
	size_->setCurrentIndex(zi);
	int pi = fps_->findData(cfg_.fps_divisor);
	fps_->setCurrentIndex(pi >= 0 ? pi : 0);
	keyint_->setValue(cfg_.keyint_s);
	audio_->setValue(cfg_.audio_kbps);
	call_->setText(QString::fromStdString(cfg_.callsign));
	provider_->setText(QString::fromStdString(cfg_.provider));
	guide_title_->setText(QString::fromStdString(cfg_.guide_title));
	guide_text_->setPlainText(QString::fromStdString(cfg_.guide_text));
	targets_->setText(QString::fromStdString(cfg_.level_targets));
	backoff_->setChecked(cfg_.auto_backoff);
	spec_on_->setChecked(cfg_.spectrum);
	spectrum_->setVisible(cfg_.spectrum);
	loading_ = false;
	spectrum_->set_feed(cfg_.spectrum);
	radio_rows();
}

void Dock::from_form()
{
	cfg_.radio = (RadioType)radio_->currentData().toInt();
	cfg_.host = host_->text().trimmed().toStdString();
	cfg_.freq_mhz = freq_->value();
	cfg_.gain_limit_db = limit_->value();
	cfg_.gain_db = gain_->value();
	cfg_.dvbs2 = standard_->currentIndex() == 0;
	cfg_.constel = cfg_.dvbs2 ? constel_->currentText().toStdString() : "qpsk";
	QString srt = sr_->currentText();
	srt.remove("KS", Qt::CaseInsensitive);
	int sr = srt.trimmed().toInt();
	if (sr >= 25 && sr <= 8000)
		cfg_.sr_ks = sr;
	if (!fec_->currentText().isEmpty())
		cfg_.fec = fec_->currentText().toStdString();
	cfg_.pilots = pilots_->isChecked();
	cfg_.short_frames = frames_->currentIndex() == 1;
	cfg_.rolloff = rolloff_->currentData().toDouble();
	cfg_.video_encoder = encoder_->currentData().toString().toStdString();
	int zi = size_->currentIndex();
	if (zi >= 0) {
		cfg_.width = kSizes[zi].w;
		cfg_.height = kSizes[zi].h;
	}
	cfg_.fps_divisor = fps_->currentData().toInt();
	cfg_.keyint_s = keyint_->value();
	cfg_.audio_kbps = audio_->value();
	cfg_.callsign = call_->text().trimmed().toUpper().toStdString();
	cfg_.provider = provider_->text().trimmed().toStdString();
}

void Dock::update_rates()
{
	double ts = ts_bitrate_k(cfg_);
	double fps = 30;
	{
		struct obs_video_info ovi;
		if (obs_get_video_info(&ovi) && ovi.fps_den)
			fps = (double)ovi.fps_num / ovi.fps_den / std::max(1, cfg_.fps_divisor);
	}
	double vid = video_budget_k(cfg_, ts, fps);
	spectrum_->set_transmit(cfg_.freq_mhz, cfg_.sr_ks, Engine::get().ptt());
	rates_->setText(QString("Channel %1 kbit/s, video %2 kbit/s, sound %3 kbit/s")
				.arg(ts, 0, 'f', 1)
				.arg((int)vid)
				.arg(cfg_.audio_kbps));
}

void Dock::add_log(const QString &s)
{
	log_->appendPlainText(QDateTime::currentDateTime().toString("HH:mm:ss  ") + s);
}

void Dock::on_start()
{
	auto &e = Engine::get();
	if (e.state() == Engine::State::Stopped) {
		from_form();
		save_settings();
		if (cfg_.callsign.empty()) {
			add_log("Enter your callsign first.");
			return;
		}
		e.set_lip_sync_ms(lips_->value());
		push_guide();
		e.start(cfg_);
	} else {
		e.stop();
	}
}

void Dock::on_ptt()
{
	auto &e = Engine::get();
	e.set_ptt(!e.ptt());
	refresh_state();
}

void Dock::refresh_state()
{
	auto &e = Engine::get();
	auto st = e.state();
	bool running = st == Engine::State::Running;
	bool stopped = st == Engine::State::Stopped;
	start_->setText(stopped ? "START" : st == Engine::State::Starting ? "STARTING..." : running ? "STOP" : "STOPPING...");
	start_->setStyleSheet(stopped ? kStartStyle : kStopStyle);
	start_->setEnabled(stopped || running);
	ptt_->setEnabled(running && e.supports_ptt());
	ptt_->setChecked(e.ptt());
	ptt_->setText(e.ptt() ? "ON AIR" : "PTT");
	ptt_->setStyleSheet(e.ptt() ? kPttOn : kPttOff);
	// what can't change while running
	for (QWidget *w : std::initializer_list<QWidget *>{radio_, host_, device_, amp_, cal_, standard_, constel_, sr_, fec_, pilots_, frames_, rolloff_,
							   encoder_, size_, fps_, keyint_, audio_, call_, provider_})
		w->setEnabled(stopped);
	if (stopped)
		constel_->setEnabled(standard_->currentIndex() == 0);
	if (stopped) {
		status_->setText("Stopped");
		pcr_->clear();
	}
	spectrum_->set_transmit(cfg_.freq_mhz, cfg_.sr_ks, e.ptt());
}

void Dock::on_tick()
{
	auto &e = Engine::get();
	push_guide();   // %TIME% and the like change
	level_tick();
	if (e.state() != Engine::State::Running)
		return;
	auto s = e.stats();
	double pad = s.packets ? 100.0 * s.nulls / s.packets : 0;
	if (s.drop_events > drop_events_seen_) {
		drop_events_seen_ = s.drop_events;
		add_log("Channel overfull: pictures dropped until the next keyframe, so the stream doesn't run late. "
			"Try a smaller picture, a lower frame rate or less sound.");
	}
	if (s.drop_events < drop_events_seen_)
		drop_events_seen_ = s.drop_events;   // a new START
	status_->setText(QString("%1  |  video %2 + sound %3 kbit/s of %4  |  padding %5 %  |  buffer %6 ms%7")
				 .arg(e.ptt() ? "ON AIR" : "Muted")
				 .arg((int)s.video_kbps)
				 .arg((int)s.audio_kbps)
				 .arg(e.ts_k(), 0, 'f', 0)
				 .arg(pad, 0, 'f', 0)
				 .arg((int)s.queue_ms)
				 .arg(s.late ? QString("  |  late %1").arg(s.late) : QString())
				 + (s.dropped ? QString("  |  dropped %1 pictures (channel overfull)").arg(s.dropped) : QString()));
	double pcr_avg = s.pcrs > 1 && s.seconds > 0 ? s.seconds * 1000.0 / s.pcrs : e.pcr_ms();
	QString over;
	if (e.ptt() && qo100::level_state(dbb_) == qo100::LevelState::Over)
		over = QString("  |  OVER POWER %1%2 dBb - reduce power").arg(dbb_ >= 0 ? "+" : "").arg(dbb_, 0, 'f', 1);
	pcr_->setText(QString("PCR every %1 ms (set %2 ms), exact from the channel clock  |  guide %3%4")
			      .arg(pcr_avg, 0, 'f', 1)
			      .arg(e.pcr_ms())
			      .arg(s.guide ? QString("on, %1 packets").arg(s.guide) : QString("off"))
			      .arg(over));
	pcr_->setStyleSheet(over.isEmpty() ? "color:#8fa3b8" : "color:#ff5050;font-weight:bold");
}

void Dock::radio_rows()
{
	auto t = (RadioType)radio_->currentData().toInt();
	bool host = t == RadioType::PlutoF5oeo || t == RadioType::UdpOnly || t == RadioType::PlutoStd;
	bool device = t == RadioType::Muntjac;
	radio_form_->setRowVisible(host_, host);
	radio_form_->setRowVisible(device_, device);
	radio_form_->setRowVisible(amp_, t == RadioType::HackRf);
	radio_form_->setRowVisible(cal_, t == RadioType::LimeSdr);
	QString help;
	switch (t) {
	case RadioType::LimeSdr:
		help = "LimeSDR Mini by USB: the modulator runs on this PC. Power 0 dB = full TX gain.";
		break;
	case RadioType::HackRf:
		help = "HackRF One by USB (Windows: WinUSB driver via Zadig). Power 0 dB = TX VGA 47 dB.";
		break;
	case RadioType::Muntjac:
		help = "BATC Muntjac by USB: DVB-S2 QPSK/8PSK, 125-1000 KS, 389.5-510 / 770-1030 / 2390-2490 MHz. "
		       "Power 0 dB = 0.20. Its LO calibration file (<serial>.mjo, from the Portsdown) goes in the plugin's settings folder.";
		break;
	case RadioType::PlutoStd:
		help = "Pluto with the standard ADI firmware: this PC makes the signal and streams it to the Pluto. Address \"usb\" for USB.";
		break;
	case RadioType::UdpOnly:
		help = "Any receiver of a UDP transport stream: no radio control, no PTT.";
		break;
	default:
		help = "Pluto with F5OEO firmware: set up over MQTT, the stream on UDP 8282.";
	}
	radio_help_->setText(help);
	if (!loading_) {
		cfg_.radio = t;
		save_settings();
	}
}

void Dock::push_guide()
{
	auto &e = Engine::get();
	GuideContext c;
	c.cfg = cfg_;
	c.codec = e.state() == Engine::State::Running ? e.codec_label()
		  : QString::fromStdString(cfg_.video_encoder).contains("av1") ? "AV1"
		  : encoder_->currentText().startsWith("H.265")                ? "H.265"
									       : "H.264";
	c.fps = e.fps();
	c.gain_db = gain_->value();
	c.dbb = dbb_;
	c.started = e.started();
	c.ptt_on = e.ptt_since();
	time_t now = time(nullptr);
	e.set_guide(expand_guide(cfg_.guide_title, c, now), expand_guide(cfg_.guide_text, c, now));
}

double Dock::level_target() const
{
	return qo100::level_target_for(cfg_.level_targets, cfg_.sr_ks, cfg_.level_default_dbb);
}

void Dock::on_level(double dbb)
{
	dbb_ = dbb;
}

void Dock::level_tick()
{
	auto &e = Engine::get();
	bool on_air = e.state() == Engine::State::Running && e.ptt();
	qint64 now = QDateTime::currentMSecsSinceEpoch();
	// automatic power back-off while over the beacon
	if (on_air && cfg_.auto_backoff && qo100::level_state(dbb_) == qo100::LevelState::Over) {
		if (!over_since_ms_)
			over_since_ms_ = now;
		if (now - over_since_ms_ >= 5000 && now - last_backoff_ms_ >= 5000) {
			last_backoff_ms_ = now;
			double before = gain_->value();
			gain_->setValue(before - 0.5);
			if (gain_->value() < before - 0.01)
				add_log(QString("Power back-off: %1 dB (signal %2%3 dBb).").arg(gain_->value(), 0, 'f', 2).arg(dbb_ >= 0 ? "+" : "").arg(dbb_, 0, 'f', 1));
		}
	} else {
		over_since_ms_ = 0;
	}
	// LEVEL: a step every 4 s (the BATC spectrum needs a moment to show the change)
	if (!level_->isChecked() || !on_air || std::isnan(dbb_) || now < level_next_ms_)
		return;
	level_next_ms_ = now + 4000;
	double target = level_target();
	double step = qo100::level_step_db(dbb_, target);
	if (step == 0) {
		if (!level_said_)
			add_log(QString("LEVEL: %1 dBb at %2 dB - holding.").arg(dbb_, 0, 'f', 1).arg(gain_->value(), 0, 'f', 2));
		level_said_ = true;
		return;
	}
	double before = gain_->value();
	gain_->setValue(before + step);
	if (std::fabs(gain_->value() - before) < 0.01) {
		if (step > 0 && !level_said_)
			add_log(QString("LEVEL: power limit reached (%1 dB, %2 dBb).").arg(gain_->value(), 0, 'f', 2).arg(dbb_, 0, 'f', 1));
		level_said_ = true;
		return;
	}
	level_said_ = false;
}

void Dock::on_channel(double down, int sr)
{
	double up = down - qo100::kUplinkOffsetMHz;
	auto &e = Engine::get();
	bool stopped = e.state() == Engine::State::Stopped;
	freq_->setValue(up);
	cfg_.freq_mhz = freq_->value();
	if (!stopped)
		e.set_frequency(cfg_.freq_mhz);
	QString what = QString("Channel %1 MHz down, %2 MHz up").arg(down, 0, 'f', 2).arg(up, 0, 'f', 2);
	if (sr > 0 && sr != cfg_.sr_ks) {
		if (stopped) {
			int si = sr_->findData(sr);
			if (si >= 0)
				sr_->setCurrentIndex(si);
			else
				sr_->setEditText(QString("%1 KS").arg(sr));
			from_form();
			what += QString(", %1 KS").arg(sr);
		} else {
			what += QString(" (%1 KS: STOP and START to change the symbol rate)").arg(sr);
		}
	}
	add_log(what + ".");
	update_rates();
	save_settings();
}

} // namespace datvtx
